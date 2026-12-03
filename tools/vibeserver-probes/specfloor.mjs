// THE SPECTRUM FLOOR MUST NOT JUMP WHEN A LISTENER TUNES (b101, Stuart 12-03, RX888 MkII locked range).
// A SILENT listener (spectrum socket only — no audio socket, nothing played) steps ITS OWN VFO and view down MW in
// 9 kHz steps, as Stuart did, and compares each step's first 600 ms of frames against that step's settled floor.
//
// ★★★ The bug it catches: every tune / pan PRIMED the listener's private view, so the server sent the SHARED wide row
//     for a frame or two — cut from the engine's 32768-point FFT, 1977 Hz a bin at 64.8 MS/s against the view's 117 Hz,
//     so its floor sat +15…+21 dB higher (measured). Only a NEW span, bin count or view channel may prime
//     (vibe_view_priming.h). Before the fix: +15…+21 dB on most steps; after: +2…+6 dB (whole-dB bins, frame noise).
// ★ Only meaningful where the view is narrower than the shared FFT's bins: a locked range at ≥ ~4 MS/s (RX888, RSP at
//   8 MS/s shows ~+3 dB). Locked range only: every listener has their own VFO, so this moves nobody else's dial.
//
//   HOST=192.168.86.11 PREFIX=/r/<radio id> node specfloor.mjs 48000
//   (a local synthetic run: vibeserver --tcp … --rate 16000000 --lock-freq 7000000 --users 4 --zoom-spectrum, and
//    STEPS=7090000,7081000,… )
import net from 'node:net'; import crypto from 'node:crypto';
const PORT = Number(process.argv[2]), HOST = process.env.HOST || '127.0.0.1', PREFIX = process.env.PREFIX || '';
const STEPS = (process.env.STEPS || '711000,702000,693000,675000,657000,648000,639000,612000,576000,558000').split(',').map(Number);
const SPAN = 120000, BINS = 1024, DWELL = 2500, LIMIT_DB = Number(process.env.LIMIT_DB || 8);
const key = crypto.randomBytes(16).toString('base64'), sid = 'specfloor-' + crypto.randomBytes(4).toString('hex');
const s = net.connect(PORT, HOST);
let hs = false, buf = Buffer.alloc(0), step = -1; const t0 = Date.now(); const frames = [];
s.on('connect', () => s.write(`GET ${PREFIX}/ws/user-spectrum?user_session_id=${sid}&mode=binary8&bins=${BINS}&proto=1&span=1 HTTP/1.1\r\nHost: ${HOST}\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Key: ${key}\r\nSec-WebSocket-Version: 13\r\n\r\n`));
s.on('error', e => { console.log('  err', e.code); process.exit(2); });
const send = o => { const b = Buffer.from(JSON.stringify(o)); const h = Buffer.alloc(b.length < 126 ? 6 : 8);
  h[0] = 0x81; if (b.length < 126) h[1] = 0x80 | b.length; else { h[1] = 0x80 | 126; h.writeUInt16BE(b.length, 2); }
  s.write(Buffer.concat([h, b])); };   // mask key 0: the payload goes as is
const median = a => { const v = [...a].sort((x, y) => x - y); return v[v.length >> 1]; };
s.on('data', d => { buf = Buffer.concat([buf, d]);
  if (!hs) { const j = buf.indexOf('\r\n\r\n'); if (j < 0) return; hs = true; buf = buf.subarray(j + 4); }
  for (;;) { if (buf.length < 2) break; const op = buf[0] & 0x0f; let len = buf[1] & 0x7f, off = 2;
    if (len === 126) { if (buf.length < 4) break; len = buf.readUInt16BE(2); off = 4; }
    else if (len === 127) { if (buf.length < 10) break; len = Number(buf.readBigUInt64BE(2)); off = 10; }
    if (buf.length < off + len) break; const p = buf.subarray(off, off + len); buf = buf.subarray(off + len);
    if (op === 0x9) { const q = Buffer.alloc(6 + p.length); q[0] = 0x8a; q[1] = 0x80 | p.length; p.copy(q, 6); s.write(q); continue; }
    if (op !== 0x2 || step < 0 || p.readUInt32LE(0) !== 0x43455053) continue;
    const hdr = p[4] === 2 ? 30 : 22, n = p.length - hdr, e = Math.floor(n * 0.09), inner = [];
    for (let i = e; i < n - e; i++) inner.push(p[hdr + ((i + (n >> 1)) % n)] - 256);
    frames.push({ step, t: Date.now() - t0, p50: median(inner) });
  } });
(async () => {
  await new Promise(r => setTimeout(r, 2500));
  // the first zoom from the full span is a REAL zoom (it primes, rightly) — so it is the warm-up, not a measured step
  send({ type: 'zoom', frequency: STEPS[0], binBandwidth: SPAN / BINS });
  await new Promise(r => setTimeout(r, DWELL));
  for (let i = 0; i < STEPS.length; i++) {
    step = i;
    send({ type: 'tune', frequency: STEPS[i], mode: 'sam' });
    send({ type: 'zoom', frequency: STEPS[i], binBandwidth: SPAN / BINS });
    await new Promise(r => setTimeout(r, DWELL));
  }
  s.destroy();
  let worst = 0;
  for (let i = 0; i < STEPS.length; i++) {
    const f = frames.filter(x => x.step === i); if (!f.length) { console.log(`  ${STEPS[i]}: NO FRAMES`); worst = 99; continue; }
    const end = f[f.length - 1].t, start = f[0].t;
    const steady = median(f.filter(x => x.t > end - 1000).map(x => x.p50));
    const lift = Math.max(...f.filter(x => x.t <= start + 600).map(x => x.p50)) - steady;
    worst = Math.max(worst, lift);
    console.log(`  ${String(STEPS[i]).padStart(9)} Hz: settled floor ${steady} dB, worst frame after the step ${lift >= 0 ? '+' : ''}${lift} dB`);
  }
  const ok = worst <= LIMIT_DB;
  console.log(`\n  worst ${worst} dB (limit ${LIMIT_DB}) — ${ok ? 'PASS: the floor holds while tuning' : 'FAIL: the floor jumps on a tune (shared-row priming?)'}`);
  process.exit(ok ? 0 : 1);
})();
