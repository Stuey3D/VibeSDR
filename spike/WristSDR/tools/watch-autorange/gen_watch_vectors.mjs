// gen_watch_vectors.mjs — drive the REAL src/assets/signalProcessor.ts through the watch's scenarios and record every
// input and output, for harness.swift to replay through the two Swift copies of WfAutoLevel (VibeSDR Jr's
// SignalProcessor.swift and the locked-phone WatchSpectrumForwarder.swift).
//   node gen_watch_vectors.mjs <out-dir> [jr|fwd]     (Node ≥ 23 runs the .ts directly)
// ★ The scenarios are android/app/src/main/cpp/vibedsp/test/gen_spectrum_vectors.mjs's, minus what no watch path has:
//   FFT averaging (avgFrames), the interacting bypass, the Icom clip floor and DAB's 15 dB minimum window. Each scenario
//   runs on a FRESH processor on both sides, so one scenario's state cannot leak into the next's verdict.
// ★ `jr` mode models Jr's two deliberate differences IN THE REFERENCE, so the rest is compared exactly:
//   - reset() adopts the next range outright (here: reset() + lastMaxAt/lastMinAt = 0, the JS's own first-frame path);
//   - manual windows are always ≥ 30 dB here, where Jr's ≥10 dB crown window and the JS's 30 dB widening agree.
// ★ Deterministic: a seeded PRNG and an injected clock. Nothing touches a network or an audio device.
//
// Format (little-endian). in.bin: per event a tag byte —
//   1 frame:    i32 n, f64 centerHz, f64 bwHz, f64 nowMs, n × f32 bins
//   2 settings: f64 autoContrast, f64 brightDb, u8 spatialSmooth, u8 manual, f64 manMin, f64 manMax
//   4 reset
//   6 scenario: u8 len, utf8 name (a fresh processor on both sides)
// out.bin: per frame — i32 n, f64 dbMin, f64 dbMax, f64 wfDbMax, n × u8 row
import { writeFileSync } from 'node:fs';
import { join, dirname } from 'node:path';
import { fileURLToPath } from 'node:url';

const here = dirname(fileURLToPath(import.meta.url));
const { SignalProcessor } = await import(process.env.SP_TS ?? join(here, '../../../../src/assets/signalProcessor.ts'));
const outDir = process.argv[2] ?? here;
const mode = process.argv[3] ?? 'jr';

let seed = 12345;
const rnd = () => { seed = (seed * 1103515245 + 12345) >>> 0; return seed / 4294967296; };
const gauss = () => { let s = 0; for (let i = 0; i < 6; i++) s += rnd(); return s - 3; };

let clock = 1_700_000_000_000;
Date.now = () => clock;
performance.now = () => clock;

const inBuf = [], outBuf = [];
const push = (arr, b) => arr.push(Buffer.from(b));
const f64 = (v) => { const b = Buffer.alloc(8); b.writeDoubleLE(v); return b; };
const i32 = (v) => { const b = Buffer.alloc(4); b.writeInt32LE(v); return b; };
const u8 = (v) => Buffer.from([v ? 1 : 0]);

let p = null;
let cur = null;
let engaged = 0, frames = 0;
const stats = [];
function scenario(name) {
  if (stats.length) stats[stats.length - 1].engaged = engaged, stats[stats.length - 1].frames = frames;
  engaged = 0; frames = 0;
  stats.push({ name });
  p = new SignalProcessor();
  // The watch paths' defaults: autoContrast 5, brightness WF_BRIGHT_BASE (5), spatial smooth on, auto, 30 dB minimum.
  cur = { autoContrast: 5, brightDb: 5, spatialSmooth: true, manual: false, manMin: -110, manMax: -30 };
  p.applySettings({ autoContrast: 5, wfBrightness: 5, spatialSmooth: true, manualRange: null, minRangeDb: 30 });
  const b = Buffer.from(name, 'utf8'); push(inBuf, [6, b.length]); push(inBuf, b);
  writeSettings();
}
function writeSettings() {
  push(inBuf, [2]); push(inBuf, f64(cur.autoContrast)); push(inBuf, f64(cur.brightDb));
  push(inBuf, u8(cur.spatialSmooth)); push(inBuf, u8(cur.manual)); push(inBuf, f64(cur.manMin)); push(inBuf, f64(cur.manMax));
}
function settings(patch) {
  cur = { ...cur, ...patch };
  const ts = {};
  if ('autoContrast' in patch) ts.autoContrast = cur.autoContrast;
  if ('brightDb' in patch) ts.wfBrightness = cur.brightDb;
  if ('spatialSmooth' in patch) ts.spatialSmooth = cur.spatialSmooth;
  if ('manual' in patch || 'manMin' in patch || 'manMax' in patch)
    ts.manualRange = cur.manual ? { minDb: cur.manMin, maxDb: cur.manMax } : null;
  p.applySettings(ts);
  writeSettings();
}
function reset() {
  push(inBuf, [4]);
  p.reset();
  // ★ Jr's (and the forwarder's start()) reset adopts the next range outright: the JS's own first-frame path.
  p.lastMaxAt = 0; p.lastMinAt = 0;
}

function frame(n, centerHz, bwHz, { dtMs = 50, carriers = [], floor = -110, edgeNoData = 0,
                                    spike = false, nan = false, kiwi = false } = {}) {
  clock += dtMs;
  const bins = new Float32Array(n);
  for (let i = 0; i < n; i++) bins[i] = floor + gauss() * 3;
  for (const [pos, lvl, w] of carriers) {
    const c = Math.floor(pos * n);
    for (let k = -w; k <= w; k++) if (c + k >= 0 && c + k < n) bins[c + k] = Math.max(bins[c + k], lvl - Math.abs(k) * 2 + gauss());
  }
  if (kiwi) for (let i = 0; i < n; i++) bins[i] = Math.max(-255, Math.min(0, Math.round(bins[i])));   // u8 − 255
  for (let i = 0; i < edgeNoData; i++) { bins[i] = kiwi ? -255 : -256; bins[n - 1 - i] = kiwi ? -255 : -256; }
  if (spike) { bins[n >> 1] = -5; bins[(n >> 1) + 1] = -8; }
  if (nan) bins[7] = NaN;
  push(inBuf, [1]); push(inBuf, i32(n)); push(inBuf, f64(centerHz)); push(inBuf, f64(bwHz)); push(inBuf, f64(clock));
  push(inBuf, Buffer.from(bins.buffer));
  const r = p.process(bins, centerHz, bwHz, false);
  frames++; if (r.wfDbMax !== r.dbMax) engaged++;
  push(outBuf, i32(n)); push(outBuf, f64(r.dbMin)); push(outBuf, f64(r.dbMax)); push(outBuf, f64(r.wfDbMax));
  push(outBuf, Buffer.from(r.row.buffer, r.row.byteOffset, n));
}

const fm = [[0.2, -60, 20], [0.5, -45, 25], [0.8, -70, 15]];
scenario('vhf-fm-settle-tune');     // settle, a retune spike, small pans (view-change adopt), a big pan (band flush)
for (let i = 0; i < 120; i++) frame(1024, 98.5e6, 2.048e6, { dtMs: 40 + rnd() * 30, carriers: fm });
frame(1024, 98.7e6, 2.048e6, { carriers: fm, spike: true });
for (let i = 0; i < 20; i++) frame(1024, 98.7e6 + i * 20e3, 2.048e6, { carriers: fm });
for (let i = 0; i < 30; i++) frame(1024, 100.5e6, 2.048e6, { carriers: [[0.4, -50, 30]] });
scenario('vhf-zoom-freeze');        // bw change + bin-count change, then under the 25 kHz floor-freeze span
for (let i = 0; i < 30; i++) frame(1024, 100.5e6, 2.048e6, { carriers: [[0.4, -50, 30]] });
for (let i = 0; i < 30; i++) frame(2048, 100.5e6, 512e3, { carriers: [[0.4, -50, 60]] });
for (let i = 0; i < 40; i++) frame(2048, 100.5e6, 20e3, { carriers: [[0.5, -50, 400]], floor: -100 });
for (let i = 0; i < 20; i++) frame(2048, 100.5e6, 12e3, { carriers: [[0.5, -48, 900]], floor: -95 });
for (let i = 0; i < 30; i++) frame(1024, 100.5e6, 2.048e6, { carriers: fm });
scenario('vhf-edges-nan-gap');      // out-of-band markers, a NaN bin, a long gap
for (let i = 0; i < 30; i++) frame(1024, 100.5e6, 2.048e6, { edgeNoData: 60, carriers: fm });
frame(1024, 100.5e6, 2.048e6, { nan: true, carriers: fm });
frame(1024, 100.5e6, 2.048e6, { dtMs: 2500, carriers: fm });
for (let i = 0; i < 20; i++) frame(1024, 100.5e6, 2.048e6, { carriers: fm });
scenario('vhf-settings');           // contrast + brightness (flush), spatial smooth off/on, manual ≥30 dB and back
for (let i = 0; i < 20; i++) frame(1024, 100.5e6, 2.048e6, { carriers: fm });
settings({ autoContrast: 12, brightDb: 6 }); for (let i = 0; i < 20; i++) frame(1024, 100.5e6, 2.048e6, { carriers: fm });
if (mode === 'fwd') { settings({ spatialSmooth: false }); for (let i = 0; i < 15; i++) frame(1024, 100.5e6, 2.048e6, { carriers: fm }); settings({ spatialSmooth: true }); }
settings({ brightDb: 0 }); for (let i = 0; i < 15; i++) frame(1024, 100.5e6, 2.048e6, { carriers: fm });
settings({ manual: true, manMin: -100, manMax: -40 }); for (let i = 0; i < 10; i++) frame(1024, 98.5e6, 2.048e6, { carriers: fm });
settings({ manual: false, autoContrast: 5, brightDb: 5 }); for (let i = 0; i < 30; i++) frame(1024, 98.5e6, 2.048e6, { carriers: fm });
scenario('vhf-reset');
for (let i = 0; i < 20; i++) frame(1024, 98.5e6, 2.048e6, { carriers: fm });
reset(); for (let i = 0; i < 30; i++) frame(1024, 98.5e6, 2.048e6, { carriers: fm, dtMs: 30 + rnd() * 80 });
scenario('tiny-and-odd-sizes');
for (let i = 0; i < 10; i++) frame(17, 98.5e6, 2.048e6, { carriers: [[0.5, -50, 2]] });
for (let i = 0; i < 10; i++) frame(4, 98.5e6, 2.048e6);
for (let i = 0; i < 10; i++) frame(1000, 98.5e6, 2.048e6, { carriers: fm });
for (let i = 0; i < 10; i++) frame(5, 7.1e6, 10e3, { carriers: [[0.5, -40, 0]] });

// ── HF: the few-giants waterfall top (signalProcessor.ts WF_GIANT_*) ──
const ham = [[0.3, -96, 1], [0.35, -92, 1], [0.42, -99, 1], [0.47, -94, 1], [0.55, -97, 1]];
const giants = [[0.7, -42, 3], [0.78, -38, 3], [0.86, -46, 3]];
scenario('hf-quiet-10m');           // the span test fails — never engages
for (let i = 0; i < 60; i++) frame(2048, 28.5e6, 768e3, { dtMs: 40 + rnd() * 30, carriers: ham });
scenario('hf-busy-broadcast');      // a full broadcast band — the gap test fails
{ const busy = []; for (let k = 0; k < 30; k++) busy.push([0.1 + k * 0.027, -50 - (k % 5) * 4, 3]);
  for (let i = 0; i < 60; i++) frame(2048, 9.6e6, 768e3, { carriers: busy }); }
scenario('hf-giants-40m41m-then-gone');   // ENGAGES; then the giants leave and the 5 s history ages out
for (let i = 0; i < 120; i++) frame(2048, 7.1e6, 768e3, { dtMs: 40 + rnd() * 30, carriers: [...ham, ...giants] });
for (let i = 0; i < 160; i++) frame(2048, 7.1e6, 768e3, { carriers: ham });
scenario('hf-giants-intermittent');
for (let i = 0; i < 120; i++) frame(2048, 7.1e6, 768e3, { carriers: (i % 7) < 3 ? [...ham, ...giants] : ham });
scenario('hf-giants-edges-nan-gap');
for (let i = 0; i < 40; i++) frame(2048, 7.1e6, 768e3, { carriers: [...ham, ...giants], nan: i === 20,
                                                          edgeNoData: i > 30 ? 100 : 0, dtMs: i === 35 ? 2500 : 50 });
scenario('hf-giants-tune-zoom');    // a pan, a band flush + bin-count change, a zoom under the floor-freeze span
for (let i = 0; i < 20; i++) frame(2048, 7.1e6 + i * 30e3, 768e3, { carriers: [...ham, ...giants] });
for (let i = 0; i < 30; i++) frame(1024, 5.9e6, 768e3, { carriers: [...ham, ...giants] });
for (let i = 0; i < 30; i++) frame(2048, 5.9e6, 20e3, { carriers: [[0.5, -40, 20], [0.3, -95, 2]] });
scenario('hf-giants-settings');     // contrast change, manual (rule off), back to auto
settings({ autoContrast: 12 }); for (let i = 0; i < 30; i++) frame(2048, 7.1e6, 768e3, { carriers: [...ham, ...giants] });
settings({ manual: true, manMin: -110, manMax: -30 }); for (let i = 0; i < 10; i++) frame(2048, 7.1e6, 768e3, { carriers: [...ham, ...giants] });
settings({ manual: false, autoContrast: 5 }); for (let i = 0; i < 30; i++) frame(2048, 7.1e6, 768e3, { carriers: [...ham, ...giants] });
scenario('hf-giants-kiwi-u8');      // Kiwi-shaped: whole-dB bins (u8 − 255), −255 markers at the edges
for (let i = 0; i < 80; i++) frame(1024, 7.1e6, 300e3, { kiwi: true, carriers: [...ham, ...giants.map(([p, l]) => [p, l, 1])], edgeNoData: i > 40 ? 50 : 0 });
scenario('hf-giants-threshold-span');  // a giant swept through the SPAN threshold (peak − floor = 45 dB) in 0.1 dB steps
for (let i = 0; i < 200; i++) frame(2048, 7.1e6, 768e3, { carriers: [...ham, [0.7, -80 + i * 0.1, 3], [0.8, -80 + i * 0.1, 3]] });
scenario('hf-giants-threshold-gap');   // medium signals on ~4 % of bins, a giant swept through the GAP threshold (12 dB)
{ const med = []; for (let k = 0; k < 8; k++) med.push([0.2 + k * 0.07, -70, 5]);
  for (let i = 0; i < 200; i++) frame(2048, 7.1e6, 768e3, { carriers: [...med, [0.9, -64 + i * 0.05, 3]] }); }
scenario('vhf-giants-gate');        // the same giants above 30 MHz and AT 30 MHz: the HF gate is shut
for (let i = 0; i < 60; i++) frame(2048, 50.2e6, 768e3, { carriers: [...ham, ...giants] });
for (let i = 0; i < 40; i++) frame(2048, 30e6, 768e3, { carriers: [...ham, ...giants] });
scenario('hf-giants-reset');
for (let i = 0; i < 20; i++) frame(2048, 7.1e6, 768e3, { carriers: [...ham, ...giants] });
reset(); for (let i = 0; i < 30; i++) frame(2048, 7.1e6, 768e3, { carriers: [...ham, ...giants] });
stats[stats.length - 1].engaged = engaged; stats[stats.length - 1].frames = frames;

writeFileSync(join(outDir, 'in.bin'), Buffer.concat(inBuf));
writeFileSync(join(outDir, 'out.bin'), Buffer.concat(outBuf));
for (const s of stats) console.log(`  ts  ${s.name.padEnd(30)} frames ${String(s.frames).padStart(4)}  engaged ${s.engaged}`);
