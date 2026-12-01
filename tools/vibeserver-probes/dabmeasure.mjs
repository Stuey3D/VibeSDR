// dabmeasure.mjs — b101: DAB reception figures per block, as the panel shows them, for a before/after (RSP low-IF DAB).
//   node tools/vibeserver-probes/dabmeasure.mjs HOST:PORT 10D,10C,11A [secondsPerBlock=30]
// Joins as a listener, puts the radio in DAB on each block in turn, waits half the time to settle and averages the
// second half: lock, null depth, MER, PRS, FIB rate, MSC BER, services, superframes/RS where reported, TII (strongest
// two). ★ It TAKES THE RADIO: check vibeserver.json "listeners" is 0 first. It leaves DAB at the end (dab off).
import net from 'node:net';
import crypto from 'node:crypto';

const [hostPort, blocksArg, secsArg] = process.argv.slice(2);
if (!hostPort || !blocksArg) { console.log('usage: dabmeasure.mjs HOST:PORT 10D,10C,11A [secs]'); process.exit(2); }
const [host, port] = hostPort.split(':');
const secs = Number(secsArg || 30), blocks = blocksArg.split(',');
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));

function ws(pathq) {
  const key = crypto.randomBytes(16).toString('base64');
  const s = net.connect(Number(port), host);
  const st = { msgs: [] };
  let hs = false, buf = Buffer.alloc(0);
  s.on('connect', () => s.write(`GET ${pathq} HTTP/1.1\r\nHost: ${host}\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Key: ${key}\r\nSec-WebSocket-Version: 13\r\n\r\n`));
  s.on('error', (e) => console.log('socket error', e.message));
  s.on('data', (d) => {
    buf = Buffer.concat([buf, d]);
    if (!hs) { const j = buf.indexOf('\r\n\r\n'); if (j < 0) return; hs = true; buf = buf.subarray(j + 4); }
    for (;;) {
      if (buf.length < 2) break;
      const op = buf[0] & 0x0f; let len = buf[1] & 0x7f, off = 2;
      if (len === 126) { if (buf.length < 4) break; len = buf.readUInt16BE(2); off = 4; }
      else if (len === 127) { if (buf.length < 10) break; len = Number(buf.readBigUInt64BE(2)); off = 10; }
      if (buf.length < off + len) break;
      const p = buf.subarray(off, off + len); buf = buf.subarray(off + len);
      if (op === 0x9) { const q = Buffer.alloc(6 + p.length); q[0] = 0x8a; q[1] = 0x80 | p.length; q.writeUInt32BE(0, 2); p.copy(q, 6); s.write(q); continue; }
      if (op === 0x1) { const t = p.toString(); if (t[0] !== '{') continue; try { const m = JSON.parse(t); if (m.type === 'dab' || m.type === 'hwinfo') { m._t = Date.now(); st.msgs.push(m); if (st.msgs.length > 3000) st.msgs.splice(0, 1000); } } catch {} }
    }
  });
  st.send = (o) => {
    const b = Buffer.from(JSON.stringify(o));
    const h = Buffer.alloc(b.length < 126 ? 6 : 8);
    h[0] = 0x81;
    if (b.length < 126) { h[1] = 0x80 | b.length; h.writeUInt32BE(0, 2); } else { h[1] = 0x80 | 126; h.writeUInt16BE(b.length, 2); h.writeUInt32BE(0, 4); }
    s.write(Buffer.concat([h, b]));
  };
  st.close = () => { try { s.write(Buffer.from([0x88, 0x80, 0, 0, 0, 0])); } catch {} s.destroy(); };
  return st;
}
const avg = (a) => (a.length ? a.reduce((x, y) => x + y, 0) / a.length : NaN);
const num = (v) => (typeof v === 'number' && Number.isFinite(v) ? v : undefined);

const sid = 'dabmeasure' + Date.now();
const W = ws(`/ws/user-spectrum?client=${sid}&user_session_id=${sid}&bins=256`);
await sleep(1500);
const rows = [];
for (const b of blocks) {
  W.msgs.length = 0;
  W.send({ type: 'dab', on: 1, channel: b });
  const t0 = Date.now();
  await sleep(secs * 1000);
  const half = t0 + secs * 500;
  const d = W.msgs.filter((m) => m.type === 'dab' && m._t >= half && (m.channel === b || m.channel === undefined));
  const hw = W.msgs.filter((m) => m.type === 'hwinfo').at(-1) || {};
  const last = d.at(-1) || {};
  const pick = (k) => avg(d.map((m) => num(m[k])).filter((v) => v !== undefined));
  const tii = Array.isArray(last.tii) ? last.tii.slice(0, 2).map((t) => `${t.site || t.main + '/' + t.sub} ${num(t.db)?.toFixed(1)}`).join(', ') : '';
  const row = { block: b, reports: d.length, locked: d.length ? d.filter((m) => m.locked).length / d.length : 0,
    nullDb: pick('nullDepthDb'), mer: pick('mer'), prs: pick('prs'), fib: pick('fibRate'), mscBer: pick('mscBer'),
    nsvc: last.nsvc ?? (Array.isArray(last.services) ? last.services.length : undefined), label: last.label,
    sf: last.sfOk !== undefined ? `${last.sfOk}/${last.sfTotal}` : (last.aus !== undefined ? `aus ${last.aus} bad ${last.auBad}` : ''),
    rs: last.rsFixed !== undefined ? `${last.rsFixed}/${last.rsLost}` : '', tii,
    gain: `LNA ${hw.lnaState ?? hw.lna ?? '?'} IFGR ${hw.ifGr ?? hw.gRdB ?? '?'} gain ${hw.gainNow ?? '?'} ovl ${hw.ovlSteps ?? '?'}` };
  rows.push(row);
  console.log(JSON.stringify(row));
}
W.send({ type: 'dab', on: 0 });
await sleep(1500);
W.close();
console.log('\nblock  locked  null dB  MER dB   PRS    FIB    MSC BER   svc  audio units      TII');
for (const r of rows)
  console.log(`${r.block.padEnd(5)}  ${(r.locked * 100).toFixed(0).padStart(5)}%  ${r.nullDb.toFixed(1).padStart(7)}  ${r.mer.toFixed(1).padStart(6)}  ${String(r.prs?.toFixed?.(1)).padStart(5)}  ${(r.fib * 100).toFixed(0).padStart(4)}%  ${(r.mscBer * 100).toFixed(2).padStart(7)}%  ${String(r.nsvc).padStart(4)}  ${r.sf.padEnd(15)}  ${r.tii}`);
process.exit(0);
