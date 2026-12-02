// probe-nr-auto.mjs — a SILENT listener (Node, no audio played) on its OWN VFO: SAM at --freq, NR --pct % + Adaptive,
// logging sig.snr / sig.nrLive (as the web slider %) once a second for --secs. Never takes a shared dial: own-VFO radios only.
//   node scripts/probe-nr-auto.mjs http://192.168.86.11:48000 --freq 648000 --pct 75 --secs 60
import WebSocket from 'ws';
const base = (process.argv[2] || '').replace(/\/+$/, '');
const arg = (n, d) => { const i = process.argv.indexOf(n); return i > 0 ? process.argv[i + 1] : d; };
const FREQ = Number(arg('--freq', 648000)), SECS = Number(arg('--secs', 60)), PCT = Number(arg('--pct', 75));
const AUTO = arg('--auto', '1') === '1';
const nrStrength = (p) => (p <= 80 ? p / 80 : 1 + ((p - 80) / 20));
const nrPercent = (s) => (s <= 1 ? s * 80 : 80 + (s - 1) * 20);
const SID = 'nrprobe-' + Date.now();
const wsBase = base.replace(/^http/, 'ws');
const ws = new WebSocket(`${wsBase}/ws/user-spectrum?user_session_id=${SID}&mode=binary8&bins=1024`);
const audio = new WebSocket(`${wsBase}/ws/audio?user_session_id=${SID}&codec=opus`);
let abytes = 0; audio.on('error', (e) => console.log('audio err', e.message)); audio.on('message', (d) => { abytes += d.length; });
let last = null, hw = null; const t0 = Date.now();
ws.on('open', () => {
  ws.send(JSON.stringify({ type: 'tune', frequency: FREQ, mode: 'sam' }));
  setTimeout(() => ws.send(JSON.stringify({ type: 'nr', on: true, strength: nrStrength(PCT), auto: AUTO })), 1500);
  const iv = setInterval(() => {
    const t = ((Date.now() - t0) / 1000).toFixed(0);
    console.log(`t=${t}s snr=${last?.snr ?? 'NaN'} nrLive=${last?.nrLive ?? '-'} (${last?.nrLive !== undefined ? nrPercent(last.nrLive).toFixed(1) + '%' : '-'}) chan=${last?.chan} floor=${last?.floor} audioKB=${(abytes / 1024) | 0} srvNr=${hw ? `${hw.nr}/${hw.nrStrength}/${hw.nrAuto}` : '?'}`);
  }, 1000);
  setTimeout(() => { clearInterval(iv); ws.close(); audio.close(); process.exit(0); }, SECS * 1000 + 2000);
});
ws.on('message', (d) => {
  const b = Buffer.isBuffer(d) ? d : Buffer.from(d);
  if (b[0] === 0x53 && b[1] === 0x50) return;
  let j; try { j = JSON.parse(String(d)); } catch { return; }
  if (j.type === 'sig') last = j;
  if (j.type === 'hwinfo') { if (!hw) console.log('hwinfo', JSON.stringify({sr: j.sampleRate, c: j.centerFreq ?? j.center ?? j.centre, drv: j.driver, bins: j.bins, lock: j.locked ?? j.lockedRange})); hw = j; }
  if (j.type === 'config' && !globalThis.cf) { globalThis.cf = 1; console.log('config', JSON.stringify(j).slice(0, 300)); }
  if (j.type === 'error' || j.type === 'busy') console.log('server:', JSON.stringify(j).slice(0, 200));
});
ws.on('error', (e) => { console.log('ws err', e.message); process.exit(1); });
