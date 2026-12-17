/**
 * test_meter_ballistics.ts — the TS half of the native meters' parity test (android/app/src/main/cpp/spectrum/
 * meter_ballistics.h ↔ test_meter_ballistics.cpp). Runs the REAL src/constants/meters.ts + sigBar.ts over synthetic
 * sequences, the way LedVu.tsx / EdgeMeter.tsx / ControlsBar SignalCanvas drive them, and writes every input and every
 * output to a log; the C++ replays the inputs and must give the same outputs (to 1e-9).
 *
 * ★ Reanimated's withSpring cannot be imported under plain Node (its module pulls React Native), so its maths is
 *   transcribed below from react-native-reanimated 4.5.0 src/animation/spring/{spring,springUtils}.ts and
 *   src/valueSetter.ts — and the DRIFT GUARD at the top fails this test if those lines change in node_modules.
 *
 * Usage: node --no-warnings scripts/test_meter_ballistics.ts <out.log>
 */
import { readFileSync, writeFileSync } from 'node:fs';
import {
  eyeStep, makeWindow, meterPos, meterTick, needleSettleS, needleSpring, peakNeedleStep, pushSample, ringSegment,
  segmentTarget, sqlClosedOf, vuPos, VU_SEGMENTS, type MeterUnit, type PeakNeedle,
} from '../src/constants/meters.ts';
import { appBarStops, sigBarAdcOvlStops, SIG_BAR_COLOURS, type SigBarMap } from '../src/constants/sigBar.ts';
import { segReadingCells } from '../src/constants/segField.ts';
import { dotReadingCells } from '../src/constants/dotField.ts';
import { segReadingGeometry } from '../src/constants/modeBox.ts';
import { nrGlassTag } from '../src/constants/nrBadge.ts';
import { formatReading } from '../src/constants/meters.ts';

// ── drift guard: the Reanimated lines transcribed below ──────────────────────────────────────────────────────────────
const RE = 'node_modules/react-native-reanimated/src';
const guard: Array<[string, string]> = [
  [`${RE}/animation/spring/spring.ts`, 'const deltaTime = Math.min(Math.max(now - lastTimestamp, 0), 64);'],
  [`${RE}/animation/spring/spring.ts`, 'animation.lastTimestamp = previousAnimation?.lastTimestamp || now;'],
  [`${RE}/animation/spring/spring.ts`, '(toValueNum > value && animation.velocity < 0) ||'],
  [`${RE}/animation/spring/spring.ts`, 'energyThreshold: 6e-9,'],
  [`${RE}/animation/spring/springUtils.ts`, '(sin1 * ((v0 + zeta * omega0 * x0) / omega1) + x0 * cos1);'],
  [`${RE}/animation/spring/springUtils.ts`, 'toValue + criticallyDampedEnvelope * (x0 + (v0 + omega0 * x0) * t);'],
  [`${RE}/animation/spring/springUtils.ts`, 'currentEnergy / initialEnergy <= config.energyThreshold'],
  [`${RE}/valueSetter.ts`, 'mutable._value === animation.current &&'],
  [`${RE}/animation/timing.ts`, 'easing: Easing.inOut(Easing.quad),'],
];
let guardBad = 0;
for (const [f, line] of guard) {
  let src = '';
  try { src = readFileSync(f, 'utf8'); } catch { /* missing */ }
  if (!src.includes(line)) { console.log(`  DRIFT: ${f} no longer has: ${line}`); guardBad++; }
}
if (guardBad) { console.log('meter ballistics: Reanimated changed under the transcription — re-port meter_ballistics.h ReSpring/ReTiming — FAIL'); process.exit(1); }

// ── the transcription (Reanimated 4.5.0) ─────────────────────────────────────────────────────────────────────────────
interface Spring { value: number; attached: boolean; running: boolean; toValue: number; velocity: number; lastTs: number;
  zeta: number; omega0: number; omega1: number; initialEnergy: number; k: number; m: number }
const energy = (x: number, v: number, k: number, m: number) => 0.5 * k * x ** 2 + 0.5 * m * v ** 2;
function springFrame(s: Spring, now: number): boolean {
  if (!s.running) return false;
  const deltaTime = Math.min(Math.max(now - s.lastTs, 0), 64);
  s.lastTs = now;
  const t = deltaTime / 1000, v0 = s.velocity, x0 = s.value - s.toValue;
  const { zeta, omega0, omega1 } = s;
  let pos: number, vel: number;
  if (zeta < 1) {
    const sin1 = Math.sin(omega1 * t), cos1 = Math.cos(omega1 * t);
    const env = Math.exp(-zeta * omega0 * t);
    const frag = env * (sin1 * ((v0 + zeta * omega0 * x0) / omega1) + x0 * cos1);
    pos = s.toValue + frag;
    vel = -zeta * omega0 * frag + env * (cos1 * (v0 + zeta * omega0 * x0) - omega1 * x0 * sin1);
  } else {
    const env = Math.exp(-omega0 * t);
    pos = s.toValue + env * (x0 + (v0 + omega0 * x0) * t);
    vel = env * -omega0 * (x0 + (v0 + omega0 * x0) * t) + env * (v0 + omega0 * x0);
  }
  s.value = pos; s.velocity = vel;
  const e = energy(s.toValue - s.value, s.velocity, s.k, s.m);
  if (s.initialEnergy === 0 || e / s.initialEnergy <= 6e-9) { s.velocity = 0; s.value = s.toValue; s.lastTs = 0; s.running = false; return false; }
  return true;
}
function springStart(s: Spring, to: number, c: { mass: number; stiffness: number; damping: number }, now: number) {
  const hadPrev = s.attached, prevVel = s.velocity, prevLast = s.lastTs;
  if (s.value === to) { s.running = false; s.attached = false; s.velocity = 0; s.lastTs = 0; return; }
  const cur = s.value;
  s.k = c.stiffness; s.m = c.mass;
  const x0 = cur - to;
  s.toValue = to;
  let v = hadPrev ? (prevVel + 0) || 0 : 0;
  if ((to > cur && v < 0) || (to < cur && v > 0)) v = 0;
  s.velocity = v;
  s.zeta = c.damping / (2 * Math.sqrt(c.stiffness * c.mass));
  s.omega0 = Math.sqrt(c.stiffness / c.mass);
  s.omega1 = s.zeta < 1 ? s.omega0 * Math.sqrt(1 - s.zeta ** 2) : 0;
  s.initialEnergy = energy(x0, 0, c.stiffness, c.mass);
  s.lastTs = (hadPrev && prevLast) || now;
  s.running = true; s.attached = true;
  springFrame(s, now);
}
const inOutQuad = (t: number) => (t < 0.5 ? (t * 2) ** 2 / 2 : 1 - ((1 - t) * 2) ** 2 / 2);

// ── deterministic noise ──────────────────────────────────────────────────────────────────────────────────────────────
function rng(seed: number) {
  let a = seed >>> 0;
  return () => { a = (a + 0x6d2b79f5) >>> 0; let t = a; t = Math.imul(t ^ (t >>> 15), t | 1); t ^= t + Math.imul(t ^ (t >>> 7), t | 61); return ((t ^ (t >>> 14)) >>> 0) / 4294967296; };
}
const out: string[] = [];
const f = (x: number) => (Number.isFinite(x) ? x.toPrecision(17) : 'nan');

// ── 1. LedVu: take() per sample + the frame callback per display frame (meterTick, sleep) ───────────────────────────
for (const [seed, steadyRun, cap, panel] of [[1, false, 0, 120], [2, false, 30, 60], [3, true, 0, 60], [4, false, 60, 120], [5, false, 0, 60]] as const) {
  const R = rng(seed);
  const win = makeWindow();
  let muPos = 0, sigma = 0, muting = 0, lastMu = NaN, lastSg = NaN, lastRing = NaN, lastMute = NaN;
  let bright = new Array(VU_SEGMENTS).fill(0), litState = new Array(VU_SEGMENTS).fill(0);
  let cadAcc = 0, asleep = false, fresh = true, steady = false;
  let t = 1_700_000_000_000, nextSample = t, lvl = 0.4, sql = -1, gate = -1;
  for (let fr = 0; fr < 6000; fr++) {
    const gap = (1000 / panel) * (0.9 + 0.2 * R());
    t += gap;
    if (fr % 1500 === 700) { steady = steadyRun ? !steady : steady; if (asleep) { asleep = false; fresh = true; } out.push(`VSTEADY ${steady ? 1 : 0}`); }
    if (t >= nextSample) {
      // a fading signal: random walk + occasional jumps; the squelch comes and goes
      lvl = Math.max(0, Math.min(1, lvl + (R() - 0.5) * 0.12 + (R() < 0.03 ? (R() - 0.5) * 0.6 : 0)));
      const raw = Math.max(0, Math.min(1, lvl + (R() - 0.5) * 0.1));
      if (R() < 0.01) sql = sql < 0 ? R() * 0.8 : -1;
      if (R() < 0.02) gate = Math.floor(R() * 3) - 1;
      const hold = R() < 0.2;   // a sample that repeats the last values (the bus also carries link / kbps)
      const L = hold && Number.isFinite(lastMu) ? lastMu / 10 : lvl;
      out.push(`VS ${f(t)} ${f(L)} ${f(raw)} ${f(sql)} ${gate}`);
      const mu = vuPos(L), sg = pushSample(win, t, vuPos(raw)), rg = ringSegment(sql), mt = sqlClosedOf(sql, gate < 0 ? undefined : gate === 1, L) ? 1 : 0;
      if (!(mu === lastMu && sg === lastSg && rg === lastRing && mt === lastMute)) {
        lastMu = mu; lastSg = sg; lastRing = rg; lastMute = mt;
        muPos = mu; sigma = sg; muting = mt;
        if (asleep) { asleep = false; fresh = true; }
      }
      nextSample = t + (R() < 0.5 ? 25 + R() * 30 : 100 + R() * 700);
    }
    out.push(`VF ${f(gap)} ${cap}`);
    if (!asleep) {
      const g = fresh ? 16 : gap; fresh = false;
      const cad = { acc: cadAcc };
      const dt = meterTick(cad, g, cap > 0 ? 0.75 * (1000 / cap) : undefined);
      cadAcc = cad.acc;
      if (dt > 0) {
        const buf = new Array(VU_SEGMENTS); let litChanged = false;
        for (let i = 0; i < VU_SEGMENTS; i++) {
          const tg = segmentTarget(i, muPos, sigma, steady, muting === 1, litState[i] === 1);
          buf[i] = tg; if ((tg >= 0.5 ? 1 : 0) !== litState[i]) litChanged = true;
        }
        if (litChanged) litState = buf.map(b => (b >= 0.5 ? 1 : 0));
        let changed = false;
        for (let i = 0; i < VU_SEGMENTS; i++) {
          const tg = buf[i];
          let b = steady ? tg : eyeStep(bright[i], tg, dt);
          if (Math.abs(b - tg) < 0.002) b = tg;
          buf[i] = b;
          if (Math.abs(b - bright[i]) > 0.0005) changed = true;
        }
        if (changed) bright = buf; else if (!litChanged) asleep = true;
      }
    }
    out.push(`VE ${bright.map(f).join(' ')} ${litState.join('')} ${lastRing} ${muting}`);
  }
  out.push('VEND');
}

// ── 2. EdgeMeter: take() → gap EMA → withSpring; the spring per frame; the peak frame (cadenceGap, sleep); the dim ──
for (const [seed, reduce, cap, panel] of [[11, false, 0, 120], [12, true, 0, 60], [13, false, 30, 120], [14, false, 0, 60]] as const) {
  const R = rng(seed);
  const needle: Spring = { value: 0, attached: false, running: false, toValue: 0, velocity: 0, lastTs: 0, zeta: 0, omega0: 0, omega1: 0, initialEnergy: 0, k: 0, m: 1 };
  const peak: PeakNeedle = { pos: 0, heldMs: 0 };
  const dim = { value: 0, from: 0, to: 0, start: 0, running: false };
  let lastTarget = NaN, lastClosed: number = -1, lastAt = 0, gapMs = NaN, peakLast = 0, lastNeedle = -1, asleep = false;
  let ts = 5000, wall = 1_700_000_000_000, nextSample = wall, lvl = 0.5, sql = -1, gate = -1;
  for (let fr = 0; fr < 6000; fr++) {
    const g = (1000 / panel) * (0.9 + 0.2 * R());
    ts += g; wall += g;
    if (wall >= nextSample) {
      lvl = Math.max(0, Math.min(1, lvl + (R() - 0.5) * 0.15 + (R() < 0.04 ? (R() - 0.5) * 0.7 : 0)));
      if (R() < 0.01) sql = sql < 0 ? R() * 0.8 : -1;
      if (R() < 0.02) gate = Math.floor(R() * 3) - 1;
      const raw = R() < 0.15 && Number.isFinite(lastTarget) ? lastTarget / 10 : lvl;   // repeats: no new spring
      out.push(`ES ${f(wall)} ${f(ts)} ${f(lvl)} ${f(raw)} ${f(sql)} ${gate} ${reduce ? 1 : 0}`);
      const closed = sqlClosedOf(sql, gate < 0 ? undefined : gate === 1, lvl);
      const target = vuPos(raw);
      if (target !== lastTarget) {
        lastTarget = target;
        if (lastAt > 0) { const gg = Math.min(2000, wall - lastAt); gapMs = Number.isFinite(gapMs) ? gapMs + (gg - gapMs) * 0.3 : gg; }
        lastAt = wall;
        springStart(needle, target, needleSpring(reduce, needleSettleS(gapMs)), ts);
        asleep = false;
      }
      if ((closed ? 1 : 0) !== lastClosed) {
        lastClosed = closed ? 1 : 0;
        const to = closed ? 0.5 : 0;
        if (reduce) { dim.value = to; dim.running = false; }
        else if (!(dim.running && dim.to === to)) { dim.from = dim.value; dim.to = to; dim.start = ts; dim.running = dim.value !== to; }
      }
      nextSample = wall + (R() < 0.6 ? 20 + R() * 40 : 300 + R() * 900);
    }
    out.push(`EF ${f(ts)} ${cap}`);
    springFrame(needle, ts);
    if (dim.running) { const rt = ts - dim.start; if (rt >= 180) { dim.value = dim.to; dim.running = false; } else dim.value = dim.from + (dim.to - dim.from) * inOutQuad(rt / 180); }
    if (!asleep) {
      const prev = peakLast;
      let gap = -1;
      if (!(cap > 0 && prev > 0 && ts - prev < 0.75 * (1000 / cap))) { peakLast = ts; gap = prev > 0 ? ts - prev : 16; }
      if (gap >= 0) {
        const n = needle.value;
        const p = peakNeedleStep(peak, n, gap);
        const still = n === lastNeedle; lastNeedle = n;
        if (still && p === n) asleep = true;
      }
    }
    out.push(`EE ${f(needle.value)} ${f(peak.pos)} ${f(dim.value)}`);
  }
  out.push('EEND');
}

// ── 3. The bar's fixed-zone gradient (appBarStops) and the printed scales (meterPos) ────────────────────────────────
const hex = (c: string) => { const m = /^#([0-9a-f]{6})$/i.exec(c)!; const n = parseInt(m[1], 16); return `${n >> 16} ${(n >> 8) & 255} ${n & 255}`; };
const tints: Array<readonly [string, string, string, string, string]> = [SIG_BAR_COLOURS, ['#880000', '#ff2200', '#ffcc11', '#22ee66', '#ff0000']];
for (const cols of tints) {
  for (const map of ['level', 'snr', 'snrpk', 'dbf'] as SigBarMap[]) {
    for (const edge of [undefined, -150, -100, -80, -60, -40, -20, 0, 5, 12, 18, 30, 45, 70]) {
      const s = appBarStops(map, cols, edge);
      out.push(`B ${cols.map(hex).join(' ')} ${['level', 'snr', 'snrpk', 'dbf'].indexOf(map)} ${f(edge ?? NaN)} ${s.colors.length} ${s.colors.map(hex).join(' ')} ${s.positions.map(f).join(' ')}`);
    }
  }
  const o = sigBarAdcOvlStops(cols);
  out.push(`BO ${cols.map(hex).join(' ')} ${o.colors.length} ${o.colors.map(hex).join(' ')} ${o.positions.map(f).join(' ')}`);
}
for (const unit of ['snr', 'smeter', 'dbfs', 'dbf'] as MeterUnit[]) {
  for (let v = -160; v <= 130; v += 0.37) out.push(`P ${['snr', 'smeter', 'dbfs', 'dbf'].indexOf(unit)} ${f(v)} ${f(meterPos(unit, v))}`);
}
// needleSettleS / needleSpring (the reduce-motion and the VU ballistics) over the gap range
for (let g = -10; g < 2200; g += 7.3) {
  const s = needleSettleS(g), a = needleSpring(false, s), b = needleSpring(true, s);
  out.push(`N ${f(g)} ${f(s)} ${f(a.stiffness)} ${f(a.damping)} ${f(b.stiffness)} ${f(b.damping)}`);
}


// ── 4. The mode box's reading as cells (segField / dotField), its geometry, the NR glass tag ─────────────────────────
const texts = new Set<string>(['', 'S', 'S1', 'S9', 's7', 'S9+', 'S9+1', 'S9+10', 'S9+99', 'S9+150', 'S10', '-73dB', '-120dB', '-5dB',
  '0dB', '24db', '7db', '120 dBf', '28 dBf', '28 dbf', '28 DBF', '-1000dB', '12345', 'Weak', 'OVER', ' 24db ', '-', '9 dB', '-07']);
for (let v = -140; v <= 130; v += 1.7) for (const u of ['snr', 'smeter', 'dbfs', 'dbf'] as MeterUnit[]) texts.add(formatReading(u, v));
const esc = (t: string) => (t === '' ? '<>' : t.replace(/ /g, '_'));
for (const t of texts) for (const u of ['snr', 'smeter', 'dbfs', 'dbf'] as const) {
  const sr = segReadingCells(t, u), dr = dotReadingCells(t, u);
  out.push(`TS ${['snr', 'smeter', 'dbfs', 'dbf'].indexOf(u)} ${esc(t)} ${sr.cells.join('|')} ${sr.dB ? 1 : 0}${sr.F ? 1 : 0}${sr.S ? 1 : 0}`);
  out.push(`TD ${['snr', 'smeter', 'dbfs', 'dbf'].indexOf(u)} ${esc(t)} ${dr.cells.join('|')}`);
}
for (const rf of [7, 9, 11, 12.5, 15, 16]) { const g = segReadingGeometry(rf); out.push(`G ${f(rf)} ${[g.fs, g.cellsW, g.lh, g.dB.x, g.dB.w, g.F.x, g.S.x, g.width].map(f).join(' ')}`); }
for (const t of ['', 'NR', 'NR5', 'NR72', 'NR100', 'NR1000', 'S:NR', 'NRx']) out.push(`NRG ${esc(t)} ${nrGlassTag(t).replace(/ /g, '_')}`);

writeFileSync(process.argv[2] ?? '/dev/stdout', out.join('\n') + '\n');
console.log(`meter ballistics (TS): ${out.length} lines → ${process.argv[2]}`);
