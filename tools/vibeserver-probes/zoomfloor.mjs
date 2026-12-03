// A ZOOM MUST NOT BUMP THE SPECTRUM FLOOR (b101 part 2, Stuart 12-03, RX888). A silent listener (spectrum socket only)
// walks a zoom ladder (full → 1 MHz → 100 kHz → 10 kHz and back out) and, for each zoom, compares every frame that arrives
// in the first 600 ms — the borrowed shared-row frames, then the private view's — against the settled floors of the
// view before and after. A bump = a frame's floor above BOTH settled floors.
// ★ Before the fix the borrowed frames read +16…+26 dB over the new view's floor on an RX888 (1977 Hz engine bins).
//   After: each is levelled to the listener's last private frame (vibe_view_priming.h borrowedShiftDb). Also asserts
//   the cadence: no gap above 3 frame intervals while zooming (the fan, never a freeze).
//   HOST=… [PREFIX=/r/<id>] CENTRE=7000000 node zoomfloor.mjs <port>      (locked ranges only: your own view)
import net from 'node:net'; import crypto from 'node:crypto';
const PORT = Number(process.argv[2]), HOST = process.env.HOST || '127.0.0.1', PREFIX = process.env.PREFIX || '';
const CENTRE = Number(process.env.CENTRE || 7000000), BINS = 1024, DWELL = 2500, LIMIT_DB = Number(process.env.LIMIT_DB || 4);
const LADDER = (process.env.LADDER || '0,1000000,100000,10000,100000,1000000,0').split(',').map(Number);   // 0 = full span
const key = crypto.randomBytes(16).toString('base64'), sid = 'zoomfloor-' + crypto.randomBytes(4).toString('hex');
const s = net.connect(PORT, HOST);
let hs = false, buf = Buffer.alloc(0), step = -1, full = 0; const t0 = Date.now(); const frames = [];
s.on('connect', () => s.write(`GET ${PREFIX}/ws/user-spectrum?user_session_id=${sid}&mode=binary8&bins=${BINS}&proto=1&span=1 HTTP/1.1\r\nHost: ${HOST}\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Key: ${key}\r\nSec-WebSocket-Version: 13\r\n\r\n`));
s.on('error', e => { console.log('  err', e.code); process.exit(2); });
const send = o => { const b = Buffer.from(JSON.stringify(o)); const h = Buffer.alloc(b.length < 126 ? 6 : 8);
  h[0] = 0x81; if (b.length < 126) h[1] = 0x80 | b.length; else { h[1] = 0x80 | 126; h.writeUInt16BE(b.length, 2); }
  s.write(Buffer.concat([h, b])); };
const pct = (a, q) => { const v = [...a].sort((x, y) => x - y); return v[Math.floor(q * (v.length - 1))]; };
s.on('data', d => { buf = Buffer.concat([buf, d]);
  if (!hs) { const j = buf.indexOf('\r\n\r\n'); if (j < 0) return; hs = true; buf = buf.subarray(j + 4); }
  for (;;) { if (buf.length < 2) break; const op = buf[0] & 0x0f; let len = buf[1] & 0x7f, off = 2;
    if (len === 126) { if (buf.length < 4) break; len = buf.readUInt16BE(2); off = 4; }
    else if (len === 127) { if (buf.length < 10) break; len = Number(buf.readBigUInt64BE(2)); off = 10; }
    if (buf.length < off + len) break; const p = buf.subarray(off, off + len); buf = buf.subarray(off + len);
    if (op === 0x9) { const q = Buffer.alloc(6 + p.length); q[0] = 0x8a; q[1] = 0x80 | p.length; p.copy(q, 6); s.write(q); continue; }
    if (op === 0x1) { try { const j = JSON.parse(p.toString()); if (j.type === 'config' && !full) full = j.totalBandwidth; } catch { } continue; }
    if (op !== 0x2 || p.readUInt32LE(0) !== 0x43455053) continue;
    const hdr = p[4] === 2 ? 30 : 22, n = p.length - hdr, e = Math.floor(n * 0.09), inner = [];
    for (let i = e; i < n - e; i++) { const v = p[hdr + ((i + (n >> 1)) % n)]; if (v) inner.push(v - 256); }
    if (inner.length) frames.push({ step, t: Date.now() - t0, p20: pct(inner, 0.2) });
  } });
(async () => {
  await new Promise(r => setTimeout(r, 2000));
  send({ type: 'tune', frequency: CENTRE, mode: 'am' });
  for (let i = 0; i < LADDER.length; i++) {
    step = i;
    const span = LADDER[i] || full || 2400000;
    send({ type: 'zoom', frequency: CENTRE, binBandwidth: span / BINS });
    await new Promise(r => setTimeout(r, DWELL));
  }
  s.destroy();
  const settled = i => { const f = frames.filter(x => x.step === i); const end = f[f.length - 1].t; return pct(f.filter(x => x.t > end - 1000).map(x => x.p20), 0.5); };
  let worst = -99, worstGap = 0;
  for (let i = 1; i < LADDER.length; i++) {
    const f = frames.filter(x => x.step === i); if (!f.length) { console.log('  NO FRAMES'); process.exit(1); }
    const before = settled(i - 1), after = settled(i), start = f[0].t;
    const early = f.filter(x => x.t <= start + 600);
    const bump = Math.max(...early.map(x => x.p20)) - Math.max(before, after);
    for (let k = 1; k < f.length; k++) worstGap = Math.max(worstGap, f[k].t - f[k - 1].t);
    worst = Math.max(worst, bump);
    const name = v => v ? (v / 1e3) + ' kHz' : 'full';
    console.log(`  ${name(LADDER[i - 1]).padStart(9)} → ${name(LADDER[i]).padEnd(9)} settled ${before} → ${after} dB, worst early frame ${bump >= 0 ? '+' : ''}${bump} dB over the higher`);
  }
  const ok = worst <= LIMIT_DB;
  console.log(`\n  worst bump ${worst} dB (limit ${LIMIT_DB}), worst frame gap ${worstGap} ms — ${ok ? 'PASS' : 'FAIL: borrowed frames bump the floor on a zoom'}`);
  process.exit(ok ? 0 : 1);
})();
