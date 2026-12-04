// SILENT read-only spectrum capture: user-spectrum only, no audio socket, no tune. Optional view zoom
// (inside the RX888's 0–30 MHz capture, so it never moves the hardware centre).
//   node capture.mjs <base ws url> <out.bin> <seconds> [centreHz spanHz]
// Output: per frame  f64 tMs, f64 centreHz, f64 spanHz, u32 n, n × f32 dBFS
import { writeFileSync } from 'node:fs';
const [base, out, secs, cHz, spanHz] = process.argv.slice(2);
const SID = 'wfproto-' + Math.floor(Date.now() / 1000);
const ws = new WebSocket(`${base}/ws/user-spectrum?user_session_id=${SID}&mode=binary8&bins=1024`);
ws.binaryType = 'arraybuffer';
const chunks = [];
let span = Number(spanHz) || 0, frames = 0, t0 = Date.now(), log = [];
ws.onopen = () => {
  console.log('open');
  if (cHz && spanHz) setTimeout(() => ws.send(JSON.stringify({ type: 'zoom', frequency: Number(cHz), binBandwidth: Number(spanHz) / 1024 })), 800);
};
ws.onmessage = (ev) => {
  const d = ev.data;
  if (typeof d !== 'string') {
    const b = Buffer.from(d);
    if (b.length >= 22 && b.readUInt32LE(0) === 0x43455053 && b[5] === 0x03) {
      const centre = Number(b.readBigUInt64LE(14));
      const n = b.length - 22, half = n >> 1;
      const h = Buffer.alloc(28);
      h.writeDoubleLE(Date.now() - t0, 0); h.writeDoubleLE(centre, 8); h.writeDoubleLE(span, 16); h.writeUInt32LE(n, 24);
      const f = new Float32Array(n);
      for (let i = 0; i < n; i++) f[i] = b[22 + ((i + half) % n)] - 256;
      chunks.push(h, Buffer.from(f.buffer));
      frames++;
      return;
    }
    // try text in binary
    try { handle(JSON.parse(b.toString())); } catch {}
    return;
  }
  try { handle(JSON.parse(d)); } catch {}
};
function handle(j) {
  if (j.type === 'config') { const bb = Number(j.binBandwidth), bc = Number(j.binCount) || 1024; if (bb) span = bb * bc; log.push(`config bb=${bb} bc=${j.binCount} cf=${j.centerFreq}`); }
  if (j.type === 'hwinfo' && log.filter(l => l.startsWith('hw')).length < 1) log.push('hw ' + JSON.stringify({ listeners: j.listeners ?? j.users, driver: j.driver }));
}
setTimeout(() => {
  writeFileSync(out, Buffer.concat(chunks));
  console.log(log.slice(0, 6).join('\n'));
  console.log(`frames=${frames} span=${span}`);
  ws.close(); process.exit(0);
}, Number(secs) * 1000);
