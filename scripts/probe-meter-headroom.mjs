// probe-meter-headroom.mjs — what a radio's S-meter sees: the raw channel level (`sig.chan`, dBFS), the server's meter
// calibration (`sig.cal`, b101+; displayed = chan + cal), the gain figures (rspstat / rx888stat / hwinfo gainNow), the ADC
// peak and the strongest bins in the capture. Used to calibrate meterCalDb (local_sdr_shim.cpp), 12-02.
//   node scripts/probe-meter-headroom.mjs http://192.168.86.13:48000/r/59a1a7d0 [--freq 96.6M --mode wfm] [--secs 8]
// Without --freq it only LISTENS (safe on a shared dial). --freq takes the dial: only on a radio nobody is on.
import WebSocket from 'ws';
const base = (process.argv[2] || '').replace(/\/+$/, '');
const arg = (n, d) => { const i = process.argv.indexOf(n); return i > 0 ? process.argv[i + 1] : d; };
const hz = (s) => { const m = String(s).match(/^([\d.]+)([kM]?)$/i); return parseFloat(m[1]) * ({ '': 1, k: 1e3, m: 1e6 }[m[2].toLowerCase()]); };
const FREQ = arg('--freq', null), MODE = arg('--mode', null), SECS = Number(arg('--secs', 8));
const SID = 'meterprobe-' + Date.now();
const wsBase = base.replace(/^http/, 'ws');
const ws = new WebSocket(`${wsBase}/ws/user-spectrum?user_session_id=${SID}&mode=binary8&bins=4096`);
const audio = new WebSocket(`${wsBase}/ws/audio?user_session_id=${SID}&codec=opus`);
audio.on('error', () => {}); audio.on('message', () => {});
const sig = [], cals = [], adc = []; let hw = null, cfg = null, frames = [], centre = 0, binHz = 0, stat = null;
ws.on('open', () => {
  if (FREQ) ws.send(JSON.stringify({ type: 'tune', frequency: hz(FREQ), mode: MODE || 'am' }));
  const WARM = Number(process.env.WARM || 3000);
  setTimeout(() => { sig.length = 0; cals.length = 0; adc.length = 0; frames = []; }, WARM);
  setTimeout(report, WARM + SECS * 1000);
});
ws.on('message', (d) => {
  const b = Buffer.isBuffer(d) ? d : Buffer.from(d);
  if (b.length >= 22 && b[0] === 0x53 && b[1] === 0x50 && b[2] === 0x45 && b[3] === 0x43) {
    const dv = new DataView(b.buffer, b.byteOffset, b.length);
    if (dv.getUint8(5) !== 0x03) return;
    centre = Number(dv.getBigUint64(14, true));
    const n = b.length - 22, f = new Float32Array(n);
    for (let i = 0; i < n; i++) f[i] = b[22 + i] - 256;
    frames.push(f); return;
  }
  let j; try { j = JSON.parse(String(d)); } catch { return; }
  if (j.type === 'config') { cfg = j; binHz = Number(j.binBandwidth) || binHz; }
  if (j.type === 'hwinfo') hw = j;
  if (j.type === 'sig') { sig.push(j.chan); if (typeof j.cal === 'number') cals.push(j.chan + j.cal); }
  if (j.type === 'adc') adc.push(j.peak);
  if (j.type === 'rspstat' || j.type === 'rx888stat') stat = j;
});
const st = (a) => a.length ? `min ${Math.min(...a).toFixed(1)} med ${[...a].sort((x, y) => x - y)[a.length >> 1].toFixed(1)} max ${Math.max(...a).toFixed(1)}` : '—';
function report() {
  console.log(`radio ${base}  freq ${cfg?.frequency} mode ${cfg?.mode} listeners ${hw?.listeners ?? '?'}`);
  console.log(`hw: driver ${hw?.driver} gainNow ${hw?.gainNow} agc ${hw?.agc ?? hw?.agcOn} adcBits ${hw?.adcBits ?? '?'} sr ${hw?.sampleRate ?? cfg?.sampleRate}`);
  console.log(`sig.chan: ${st(sig)}   (n=${sig.length})`);
  console.log(`chan+cal: ${st(cals)}   (calibrated; — = no cal sent)`);
  console.log(`adc.peak: ${st(adc)}`);
  if (stat) console.log('stat:', JSON.stringify(stat)); if (process.env.HW) console.log('hwinfo:', JSON.stringify(hw));
  if (frames.length) {
    const n = frames[0].length, avg = new Float32Array(n);
    for (const f of frames) for (let i = 0; i < n; i++) avg[i] += f[i] / frames.length;
    const sorted = Array.from(avg).sort((a, b) => a - b);
    const top = Array.from(avg).map((v, i) => [v, i]).sort((a, b) => b[0] - a[0]).slice(0, 6);
    const bw = binHz || (cfg?.sampleRate ? cfg.sampleRate / n : 0);
    console.log(`spectrum: floor ${sorted[n >> 1].toFixed(1)}  strongest wire bins: ` + top.map(([v, i]) => `${((centre + (i - n / 2) * bw) / 1e6).toFixed(3)}M:${v.toFixed(0)}`).join('  '));
  }
  ws.close(); audio.close(); process.exit(0);
}
setTimeout(() => { console.log('timeout'); process.exit(2); }, 40000);
