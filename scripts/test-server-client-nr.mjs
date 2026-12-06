// test-server-client-nr.mjs — ★★★ NR AND THE AUTO NOTCH ON A SHARED DIAL ARE EACH LISTENER'S OWN, through the REAL server
// (b101, Stuart 12-02: "NR / NB / AN / squelch are per-listener choices even on a shared tuner — one listener must never
// impose NR on another"; vibe_nr_side.h, local_sdr_shim.cpp onAudioFxPerListener).
// A fake rtl_tcp (its synthetic tones + noise), a shared dial (users 4, unlocked), USB. Three listeners:
//   L1 a CURRENT client — audio opened with nrside=1 (format 6: the per-frame AGC gain / carrier / SNR in front);
//   L2 an OLDER client — no nrside, sends `nr` with no `at` (as every app before b101 does);
//   L3 an OLDER client that never touches NR.
// Rows:
//   A. hwinfo advertises clientNr {v:1}; L1 gets format 6 (inner Opus, MONO flag, version 1, finite AGC gain), L2/L3 format 3.
//   B. with nobody's NR on, all three hear the SAME encode (L1's inner packets = L3's packets = L2's).
//   C. L2 turns NR on (old message): L2's audio changes (its own server-side NR); L1 and L3 still hear the shared encode;
//      L2's hwinfo says nr:true, and nobody else is told anything.
//   D. L1 turns NR on "at":"client": the server runs nothing for it — L1 still gets the raw shared encode, bit2 clear.
//   E. L1 asks "at":"server" (its values went stale): L1 gets its OWN server NR, bit2 set; L3 untouched.
//   F. two listeners with DIFFERENT server NR settings get different audio; L2 turns NR off → L2 back on the shared encode.
//   G. L3 (old) turns the auto notch on: L3's audio changes; L1 unaffected.
// Silent: nothing is played; frames are compared as bytes.
//   VIBESERVER_BIN=…/vibeserver node scripts/test-server-client-nr.mjs
import net from 'node:net';
import crypto from 'node:crypto';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { spawn } from 'node:child_process';
import { fileURLToPath } from 'node:url';

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
const BIN = process.env.VIBESERVER_BIN || '';
if (!BIN || !fs.existsSync(BIN)) { console.log('   not run — set VIBESERVER_BIN'); process.exit(3); }
const RATE = 1200000, DIAL = 14200000;
let pass = 0, fail = 0;
const ok = (c, what) => { c ? pass++ : fail++; console.log(`   ${c ? 'ok  ' : 'FAIL'} ${what}`); };
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const freePort = () => new Promise((res) => { const s = net.createServer(); s.listen(0, '127.0.0.1', () => { const p = s.address().port; s.close(() => res(p)); }); });
const until = async (f, ms) => { for (let i = 0; i < ms / 200; i++) { if (await f()) return true; await sleep(200); } return !!(await f()); };

function ws(port, pathq) {
  const key = crypto.randomBytes(16).toString('base64');
  const s = net.connect(port, '127.0.0.1');
  const st = { txt: [], bin: [], open: false };
  let hs = false, buf = Buffer.alloc(0);
  s.on('connect', () => s.write(`GET ${pathq} HTTP/1.1\r\nHost: 127.0.0.1\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Key: ${key}\r\nSec-WebSocket-Version: 13\r\n\r\n`));
  s.on('error', () => {});
  s.on('close', () => { st.open = false; });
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
      if (op === 0x1 && st.txt.length < 20000) st.txt.push(p.toString());
      if (op === 0x2) { st.bin.push(Buffer.from(p)); if (st.bin.length > 4000) st.bin.splice(0, 1000); }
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
const jsons = (st, type) => st.txt.filter((t) => t.includes(`"type":"${type}"`)).map((t) => { try { return JSON.parse(t); } catch { return null; } }).filter(Boolean);
const lastHw = (sp) => { const l = jsons(sp, 'hwinfo'); return l.length ? l[l.length - 1] : null; };

/** A frame → { fmt, inner, side, payload } (format 6 unwrapped; vibe_nr_side.h). */
function parse(b) {
  const fmt = b[1];
  if (fmt !== 6) return { fmt, inner: fmt, side: null, payload: b.subarray(6) };
  const L = b[7];
  const s = b.subarray(8, 8 + L);
  const i16 = (o) => s.readInt16LE(o);
  const side = { gainDb: i16(0) / 100, carrierDb: i16(2) === -32768 ? NaN : i16(2) / 100, snrDb: i16(4) === -32768 ? NaN : i16(4) / 100,
                 flags: s[6], ver: s[7] };
  return { fmt, inner: b[6], side, payload: b.subarray(8 + L) };
}
const recent = (au, n) => au.bin.slice(-n).map(parse);
const hex = (p) => p.payload.toString('hex');
/** Do the last `n` packets of `a` all appear (as a run) among `b`'s recent packets? → same encode. */
function sameStream(a, b, n = 40) {
  const A = recent(a, n).map(hex), B = recent(b, n * 4).map(hex);
  if (A.length < n || B.length < n) return false;
  const set = new Set(B);
  return A.filter((x) => set.has(x)).length >= n - 2;   // the newest one or two may not have reached the other socket yet
}
const disjoint = (a, b, n = 40) => { const B = new Set(recent(b, n * 4).map(hex)); return recent(a, n).filter((p) => B.has(hex(p))).length <= 2; };
const settle = () => sleep(1500);

const tmp = fs.mkdtempSync(path.join(os.tmpdir(), 'vs-client-nr-'));
async function server({ users = 4, locked = false, impulses = 0, extras = true } = {}) {
  const dir = fs.mkdtempSync(path.join(tmp, 'srv-'));
  for (const d of ['data', 'run']) fs.mkdirSync(path.join(dir, d));
  fs.writeFileSync(path.join(dir, 'config.json'), JSON.stringify({
    configured: true, name: 'Client NR test', locator: 'IO92nh', adminPass: 'client-nr-test-admin',
    radios: [{ serial: 'cnr-test', label: 'Test radio', enabled: true, configured: true, users, ...(extras ? {} : { sharedExtras: false }) }],
  }));
  const rtlPort = await freePort(), port = await freePort();
  const rtl = spawn(process.execPath, [path.join(root, 'vibeserver/fake-rtl-tcp.mjs'), '--port', String(rtlPort), '--rate', String(RATE),
                                       ...(impulses ? ['--impulses', String(impulses)] : [])], { stdio: 'ignore' });
  await sleep(400);
  const env = { ...process.env, VIBESERVER_CONFIG: path.join(dir, 'config.json'), VIBESERVER_DATA_DIR: path.join(dir, 'data'),
                VIBESERVER_RUNTIME_DIR: path.join(dir, 'run') };
  const logPath = path.join(dir, 'server.log');
  const log = fs.openSync(logPath, 'w');
  const args = ['--tcp', `127.0.0.1:${rtlPort}`, '--port', String(port), '--rate', String(RATE), '--freq', String(DIAL), '--mode', 'usb', '--users', String(users)];
  if (locked) args.push('--lock-freq', String(DIAL));
  const srv = spawn(BIN, args, { env, stdio: ['ignore', log, log] });
  const status = async () => { try { const r = await fetch(`http://127.0.0.1:${port}/vibeserver.json`, { signal: AbortSignal.timeout(3000) }); return await r.json(); } catch { return null; } };
  await until(async () => !!(await status()), 15000);
  return { port, logText: () => fs.readFileSync(logPath, 'utf8'), alive: () => srv.exitCode === null, stop: () => { srv.kill('SIGTERM'); rtl.kill('SIGTERM'); } };
}
async function listener(S, sid, side) {
  const sp = ws(S.port, `/ws/user-spectrum?user_session_id=${sid}&mode=binary8&bins=256&proto=1`);
  await sleep(300);
  const au = ws(S.port, `/ws/audio?user_session_id=${sid}&proto=1&codec=opus${side ? '&nrside=1' : ''}`);
  await sleep(300);
  return { sp, au, close: () => { sp.close(); au.close(); } };
}

const S = await server();
try {
  const L1 = await listener(S, 'cnr00001', true);
  const L2 = await listener(S, 'cnr00002', false);
  const L3 = await listener(S, 'cnr00003', false);
  L1.sp.send({ type: 'tune', frequency: DIAL, mode: 'usb', bandwidthLow: 300, bandwidthHigh: 2700 });
  ok(await until(() => L1.au.bin.length > 60 && L2.au.bin.length > 60 && L3.au.bin.length > 60, 15000),
     `audio flows to all three (${L1.au.bin.length}/${L2.au.bin.length}/${L3.au.bin.length} frames)`);

  console.log('── A. the capability and the frames ──');
  ok(lastHw(L1.sp)?.clientNr?.v === 1 && lastHw(L2.sp)?.clientNr?.v === 1, `hwinfo advertises clientNr v1 (${JSON.stringify(lastHw(L1.sp)?.clientNr)})`);
  const f1 = recent(L1.au, 30);
  ok(f1.every((p) => p.fmt === 6 && p.inner === 3), 'the nrside listener gets format 6 around Opus, every frame');
  // ★ b102: the side info is version 2 since b101 12-04 (vibe_nr_side.h kVersion — +8 the AGC New shelf); this run needs a
  //   server binary, so the stale `=== 1` went unseen until the b102 release run
  ok(f1.every((p) => p.side.ver === 2 && (p.side.flags & 2) && !(p.side.flags & 4)), `…version 2, MONO, no server NR (ver ${f1[0]?.side.ver}, flags ${f1[0]?.side.flags})`);
  ok(f1.every((p) => Number.isFinite(p.side.gainDb)), `…with the AGC gain (${f1.slice(-3).map((p) => p.side.gainDb).join(', ')} dB)`);
  ok(Number.isNaN(f1[f1.length - 1].side.carrierDb), 'USB: the carrier is NaN (not AM)');
  ok(recent(L2.au, 30).every((p) => p.fmt === 3) && recent(L3.au, 30).every((p) => p.fmt === 3), 'the older listeners get plain format 3');

  console.log('── B. nobody has NR: one encode for everybody ──');
  await settle();
  ok(sameStream(L1.au, L3.au) && sameStream(L2.au, L3.au), 'L1 (inner), L2 and L3 hear the same packets');

  // ★ L4: a second CURRENT client that never touches NR — the raw shared stream's witness
  const L4 = await listener(S, 'cnr00004', true);
  await settle();

  console.log('── C. the OLDER apps share ONE master NR (Stuart 12-03), plain — no Adaptive ──');
  const hw1Before = jsons(L1.sp, 'hwinfo').length;
  L2.sp.send({ type: 'nr', on: true, strength: 2.0, auto: true });   // ★ an older app never sends auto — and if it did, it is ignored
  await settle();
  ok(sameStream(L2.au, L3.au), 'L2 turned it on: L2 AND L3 (both older apps) hear the one master stream');
  ok(disjoint(L2.au, L4.au) && sameStream(L1.au, L4.au), '…the current clients L1 and L4 do not — still the raw stream');
  ok(await until(() => lastHw(L3.sp)?.nr === true && Math.abs((lastHw(L3.sp)?.nrStrength ?? 0) - 2) < 1e-3, 3000), 'every older app is told nr:true at 2.0 (the old shared semantics)');
  ok(lastHw(L3.sp)?.nrAuto === false && lastHw(L2.sp)?.nrAuto === false, '★ an older app\'s auto:true is ignored: the master is never Adaptive');
  ok(lastHw(L1.sp)?.nr === false && lastHw(L4.sp)?.nr === false, 'the current clients are told THEIR state (off), not the master\'s');
  void hw1Before;

  console.log('── D. a current client on CLIENT NR: the master does not move, nor does it ──');
  L1.sp.send({ type: 'nr', on: true, strength: 1.4, auto: true, at: 'client' });
  await settle();
  ok(sameStream(L1.au, L4.au), 'L1 still gets the raw shared encode');
  ok(recent(L1.au, 20).every((p) => !(p.side.flags & 4)), '…flags say the server did NOT run NR');
  ok(sameStream(L2.au, L3.au) && disjoint(L2.au, L4.au), 'the older apps\' master is untouched by L1');
  ok(await until(() => lastHw(L1.sp)?.nr === true && lastHw(L1.sp)?.nrAt === 'client' && lastHw(L1.sp)?.nrAuto === true, 3000), 'L1 is told its own setting (nr, auto, nrAt client)');
  ok(lastHw(L3.sp)?.nrAuto === false && Math.abs((lastHw(L3.sp)?.nrStrength ?? 0) - 2) < 1e-3, '…and the older apps are still told the master (2.0, not Adaptive)');

  console.log('── E. its values went stale: its OWN server NR, never the master ──');
  L1.sp.send({ type: 'nr', on: true, strength: 1.4, auto: true, at: 'server' });
  await settle();
  ok(recent(L1.au, 20).every((p) => p.fmt === 6 && (p.side.flags & 4)), 'L1 gets frames flagged "server ran NR" (still with the values)');
  ok(disjoint(L1.au, L4.au) && disjoint(L1.au, L2.au), 'L1 hears its own server NR — neither raw nor the master');
  ok(sameStream(L2.au, L3.au), 'the master is untouched');

  console.log('── F. an older app turns it off: every older app back on the raw stream ──');
  L3.sp.send({ type: 'nr', on: false });
  L1.sp.send({ type: 'nr', on: true, strength: 1.4, auto: true, at: 'client' });
  await settle();
  ok(sameStream(L2.au, L4.au) && sameStream(L3.au, L4.au) && sameStream(L1.au, L4.au), 'everyone is back on the one encode');

  console.log('── G. the older apps\' auto notch is the master\'s too ──');
  L3.sp.send({ type: 'notch', on: true });
  await settle();
  ok(sameStream(L2.au, L3.au) && disjoint(L3.au, L4.au), 'L3 turned it on: both older apps hear it');
  ok(sameStream(L1.au, L4.au), 'the current clients do not');
  L1.sp.send({ type: 'notch', on: true, at: 'client' });
  await settle();
  ok(sameStream(L1.au, L4.au) && recent(L1.au, 10).every((p) => !(p.side.flags & 8)), 'L1 on client notch: the raw encode, bit3 clear');
  ok(sameStream(L2.au, L3.au) && disjoint(L2.au, L4.au), '…the master unchanged by it');
  L3.sp.send({ type: 'notch', on: false });

  ok(S.alive(), 'the server is still running');
  L1.close(); L2.close(); L3.close(); L4.close();
} finally { S.stop(); }
for (const [tag, opt] of [['H. a LOCKED-RANGE radio (per-listener DSP, unchanged)', { users: 4, locked: true }],
                          ['I. a ONE-LISTENER radio (its one stream is its listener\'s, unchanged)', { users: 1 }]]) {
  console.log(`── ${tag} ──`);
  const T = await server(opt);
  try {
    const L = await listener(T, 'cnr00009', true);
    L.sp.send({ type: 'tune', frequency: DIAL, mode: 'usb', bandwidthLow: 300, bandwidthHigh: 2700 });
    ok(await until(() => L.au.bin.length > 30, 15000), `audio flows (${L.au.bin.length} frames)`);
    ok(lastHw(L.sp) && lastHw(L.sp).clientNr === undefined, 'no clientNr advertised');
    ok(recent(L.au, 20).every((p) => p.fmt === 3), 'plain format 3 even though it asked nrside=1');
    L.close();
  } finally { T.stop(); }
}
{
  /* ★★★ THE NB TWIN (Stuart 12-03): a listener's channel blanker on a shared dial is their own. Clicks on the dongle
   *  (--impulses), USB, users 12. B1/B2 never touch NB; T1..T10 turn the audio-menu blanker (nbx) on as an older app does. */
  console.log('── J. the noise blanker on a shared dial: per listener, ONE twin ──');
  const T = await server({ users: 12, impulses: 40 });
  try {
    const B1 = await listener(T, 'nbbase01', false), B2 = await listener(T, 'nbbase02', true);
    B1.sp.send({ type: 'tune', frequency: DIAL, mode: 'usb', bandwidthLow: 300, bandwidthHigh: 2700 });
    const L = [];
    for (let i = 0; i < 10; i++) L.push(await listener(T, `nbtwin${String(i).padStart(2, '0')}`, i === 9));
    ok(await until(() => L.every((l) => l.au.bin.length > 30) && B1.au.bin.length > 30, 15000), 'audio flows to twelve');
    await settle();
    ok(sameStream(L[0].au, B1.au) && sameStream(B2.au, B1.au), 'nobody has NB: one encode');
    L[0].sp.send({ type: 'nbx', on: true });
    await settle(); await sleep(1000);
    ok(/NB twin: built/.test(T.logText()), 'one listener wants the blanker: the twin is built');
    ok(disjoint(L[0].au, B1.au), 'that listener hears the twin');
    ok(sameStream(B2.au, B1.au), 'the others still hear the shared stream');
    ok(await until(() => lastHw(L[0].sp)?.nbx === true && lastHw(B1.sp)?.nbx !== true, 3000), 'hwinfo: nbx on for that listener only');
    for (let i = 1; i < 10; i++) L[i].sp.send({ type: 'nbx', on: true });
    await settle(); await sleep(1000);
    ok((T.logText().match(/NB twin: built/g) || []).length === 1, `ten listeners with the blanker on: ONE twin (built ${(T.logText().match(/NB twin: built/g) || []).length}×)`);
    ok(L.slice(1, 9).every((l) => sameStream(l.au, L[0].au)), '…all ten hear the same twin packets');
    ok(L.every((l) => disjoint(l.au, B1.au)) && sameStream(B2.au, B1.au), '…and none of them is the shared stream, which B1 and B2 still share');
    const f9 = recent(L[9].au, 20);
    ok(f9.every((p) => p.fmt === 6 && Number.isFinite(p.side.gainDb) && (p.side.flags & 2)), `the twin's nrside listener gets format 6 with the TWIN's values (gain ${f9[f9.length - 1]?.side.gainDb} dB)`);
    ok(sameStream(L[9].au, L[0].au), '…the same twin packets inside');
    // ★ client NR on the twin: no server NR for it, the raw twin encode with bit2 clear
    L[9].sp.send({ type: 'nr', on: true, strength: 1.4, at: 'client' });
    await settle();
    ok(sameStream(L[9].au, L[0].au) && recent(L[9].au, 10).every((p) => !(p.side.flags & 4)), 'client NR on the twin: the twin\'s raw encode, its values, bit2 clear');
    for (const l of L) l.sp.send({ type: 'nbx', on: false });
    await settle();
    ok(L.every((l) => sameStream(l.au, B1.au)), 'everyone turns it off: back on the one shared encode');
    ok(await until(() => /NB twin: dropped/.test(T.logText()), 9000), 'the twin is dropped ~5 s after the last leaves');
    ok(T.alive(), 'the server is still running');
    for (const l of [B1, B2, ...L]) l.close();
  } finally { T.stop(); }
}
{
  /* ★★ K. the owner's shared-dial extras OFF (what the setup benchmark does on a box where they do not fit) */
  console.log('── K. the shared-dial extras switched OFF: no master stream, no twin ──');
  const T = await server({ users: 4, extras: false, impulses: 40 });
  try {
    const N1 = await listener(T, 'cnrext01', true), O1 = await listener(T, 'cnrext02', false);
    N1.sp.send({ type: 'tune', frequency: DIAL, mode: 'usb', bandwidthLow: 300, bandwidthHigh: 2700 });
    ok(await until(() => N1.au.bin.length > 30 && O1.au.bin.length > 30, 15000), 'audio flows');
    O1.sp.send({ type: 'nr', on: true, strength: 1.4 });
    await settle();
    ok(sameStream(O1.au, N1.au), 'an older app\'s NR makes no master stream: it hears the raw stream');
    ok(await until(() => lastHw(O1.sp)?.nr === false && lastHw(O1.sp)?.sharedExtras === false, 3000), '…and is told nr:false (sharedExtras:false)');
    N1.sp.send({ type: 'nbx', on: true });
    await settle();
    ok(!/NB twin: built/.test(T.logText()), 'a listener\'s NB builds no twin: the blanker is the dial\'s, as before');
    ok(await until(() => lastHw(O1.sp)?.nbx === true, 3000) && sameStream(O1.au, N1.au), '…switched for everyone on the one stream');
    ok(T.alive(), 'the server is still running');
    N1.close(); O1.close();
  } finally { T.stop(); }
}
console.log(`client NR (shared dial): ${pass} passed, ${fail} failed`);
process.exit(fail ? 1 : 0);
