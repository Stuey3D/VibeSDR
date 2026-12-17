/**
 * PARITY DUMP — the JS AUTO SQUELCH and BINAURAL TUNING trackers, frame by frame, for their native ports
 * (android/app/src/main/cpp/spectrum/auto_squelch.* and binaural_tracker.*). Stuart 12-17: squelch and binaural tuning
 * are "the main things to keep an eye on" in the move to native — so the native code must make the SAME calls with the
 * SAME values in the SAME order, and open / shut the gate at the same moments. This drives the REAL TS over generated
 * spectra and writes every input and every output; test_auto_squelch.cpp / test_binaural_tracker.cpp replay the inputs
 * and demand identical doubles.
 *
 *  · BINAURAL: the real BinauralTracker (src/services/binauralOffset.ts) with a RECORDING sink, and the real OnSignalGate +
 *    sigFamily + binauralStereoHint (binauralModes.ts) exactly as SDRScreen's onSpectrum block (12-17 L10741–10754) uses
 *    them; plus spectrumOffset (peak + centroid) per frame, stateless. Scenarios: SSB voices drifting off tune and
 *    swept, two voices in the passband (hint2), AM carriers with fades and sidebands, CW keying (pitch both sides), NFM /
 *    WFM centroids, DAB and noise only, mode switches, zoom changes (fine → coarse bins), resets, stereo hints, the
 *    server's binaural pair (gate) on and off, radiod's ±1 Hz dial jitter.
 *  · AUTO SQUELCH: SDRScreen's AUTO SQUELCH block (12-17 L10949–11059) REPRODUCED LINE FOR LINE below (it lives inside the
 *    screen's frame handler and cannot be imported) on the REAL constants and channelExcessDb; the constants are checked
 *    against SDRScreen's own source text. Scenarios: the four backends' gate quantities (VibeServer dBFS with/without the
 *    SNR witness, Kiwi dBm, UberSDR SNR, OWRX = unavailable), voices with syllable gaps (the hang), carriers keyed on and
 *    off, retunes / mode / passband changes (reseed), VFO A/B's A-while-B path, AGC steps, margin changes, auto toggled.
 *
 * Run: node --no-warnings scripts/parity_trackers_dump.ts <outDir>   (writes binaural.bin + squelch.bin; silent)
 *  then the C++ halves: test_binaural_tracker <outDir>/binaural.bin · test_auto_squelch <outDir>/squelch.bin
 * Format: little-endian records (see Writer); the C++ readers mirror it.
 */
import { mkdirSync, openSync, readFileSync, writeSync, closeSync } from 'node:fs';
import { join } from 'node:path';
import { BinauralTracker, binauralStereoHint, spectrumOffset } from '../src/services/binauralOffset.ts';
import { OnSignalGate, sigFamily } from '../src/services/binauralModes.ts';
import { channelExcessDb, SQL_NEAR_CEIL_DB, SQL_NEAR_FLOOR_DB, SQL_NEAR_SMOOTH, SQL_AUTO_SEED_RISE } from '../src/services/squelchNeighbours.ts';
import {
  SQL_AUTO_SNR_OPEN, SQL_AUTO_SNR_SIGNAL,
  SQL_AUTO_HYST_DB, SQL_AUTO_HANG_MS, SQL_AUTO_FALL, SQL_AUTO_RISE, SQL_AUTO_MARGIN_DEFAULT, SqlAutoTrack,
} from '../src/utils/sqlAutoTrack.ts';

// ── ONE Math.pow for both halves ──────────────────────────────────────────────────────────────────────────────────────
// ★★ V8's Math.pow differs from the platform libm in the last bit on ~0.2 % of arguments (12-17: 410 of 200,000 of
//    pow(10, dB/10) against Apple's). On the phone the TS runs on HERMES, whose Math.pow IS the platform's std::pow — what the
//    native port calls there. So for the parity proof both halves use fdlibm's __ieee754_pow, built from IEEE basic operations
//    only (correctly rounded in both languages): here installed as Math.pow while the TS runs, in C++
//    android/app/src/main/cpp/spectrum/test_fdlibm_pow.h — line for line the same. The trackers' LOGIC is then compared bit
//    for bit. (Set PARITY_NATIVE_POW=1 to keep V8's own pow and see the last-bit differences it alone causes.)
const f64v = new Float64Array(1), u32v = new Uint32Array(f64v.buffer);   // little-endian: [lo, hi]
const HI = (x: number) => { f64v[0] = x; return u32v[1] | 0; };
const LO = (x: number) => { f64v[0] = x; return u32v[0] >>> 0; };
const withHi = (x: number, h: number) => { f64v[0] = x; u32v[1] = h >>> 0; return f64v[0]; };
const withLo = (x: number, l: number) => { f64v[0] = x; u32v[0] = l >>> 0; return f64v[0]; };
function fdlibmPow(x: number, y: number): number {
  const bp = [1.0, 1.5], dp_h = [0.0, 5.84962487220764160156e-01], dp_l = [0.0, 1.35003920212974897128e-08];
  const zero = 0.0, one = 1.0, two = 2.0, two53 = 9007199254740992.0, huge = 1.0e300, tiny = 1.0e-300;
  const L1 = 5.99999999999994648725e-01, L2 = 4.28571428578550184252e-01, L3 = 3.33333329818377432918e-01,
    L4 = 2.72728123808534006489e-01, L5 = 2.30660745775561754067e-01, L6 = 2.06975017800338417784e-01,
    P1 = 1.66666666666666019037e-01, P2 = -2.77777777770155933842e-03, P3 = 6.61375632143793436117e-05,
    P4 = -1.65339022054652515390e-06, P5 = 4.13813679705723846039e-08, lg2 = 6.93147180559945286227e-01,
    lg2_h = 6.93147182464599609375e-01, lg2_l = -1.90465429995776804525e-09, ovt = 8.0085662595372944372e-17,
    cp = 9.61796693925975554329e-01, cp_h = 9.61796700954437255859e-01, cp_l = -7.02846165095275826516e-09,
    ivln2 = 1.44269504088896338700e+00, ivln2_h = 1.44269502162933349609e+00, ivln2_l = 1.92596299112661746887e-08;
  if (Number.isNaN(y)) return NaN;
  if (!Number.isFinite(y) && (x === 1 || x === -1)) return NaN;
  let z: number, ax: number, z_h: number, z_l: number, p_h: number, p_l: number, y1: number, t1: number, t2: number,
    r: number, s: number, t: number, u: number, v: number, w: number;
  let i: number, j: number, k: number, yisint: number, n: number;
  const hx = HI(x), lx = LO(x), hy = HI(y), ly = LO(y);
  let ix = hx & 0x7fffffff; const iy = hy & 0x7fffffff;
  if ((iy | ly) === 0) return one;
  if (ix > 0x7ff00000 || ((ix === 0x7ff00000) && (lx !== 0)) || iy > 0x7ff00000 || ((iy === 0x7ff00000) && (ly !== 0))) return x + y;
  yisint = 0;
  if (hx < 0) {
    if (iy >= 0x43400000) yisint = 2;
    else if (iy >= 0x3ff00000) {
      k = (iy >> 20) - 0x3ff;
      if (k > 20) { const jj = ly >>> (52 - k); if (((jj << (52 - k)) >>> 0) === ly) yisint = 2 - (jj & 1); }
      else if (ly === 0) { j = iy >> (20 - k); if ((j << (20 - k)) === iy) yisint = 2 - (j & 1); }
    }
  }
  if (ly === 0) {
    if (iy === 0x7ff00000) {
      if (((ix - 0x3ff00000) | lx) === 0) return y - y;
      else if (ix >= 0x3ff00000) return (hy >= 0) ? y : zero;
      else return (hy < 0) ? -y : zero;
    }
    if (iy === 0x3ff00000) { if (hy < 0) return one / x; else return x; }
    if (hy === 0x40000000) return x * x;
    if (hy === 0x3fe00000) { if (hx >= 0) return Math.sqrt(x); }
  }
  ax = Math.abs(x);
  if (lx === 0) {
    if (ix === 0x7ff00000 || ix === 0 || ix === 0x3ff00000) {
      z = ax;
      if (hy < 0) z = one / z;
      if (hx < 0) {
        if (((ix - 0x3ff00000) | yisint) === 0) z = (z - z) / (z - z);
        else if (yisint === 1) z = -z;
      }
      return z;
    }
  }
  n = hx < 0 ? 0 : 1;
  if ((n | yisint) === 0) return (x - x) / (x - x);
  s = one;
  if ((n | (yisint - 1)) === 0) s = -one;
  if (iy > 0x41e00000) {
    if (iy > 0x43f00000) {
      if (ix <= 0x3fefffff) return (hy < 0) ? huge * huge : tiny * tiny;
      if (ix >= 0x3ff00000) return (hy > 0) ? huge * huge : tiny * tiny;
    }
    if (ix < 0x3fefffff) return (hy < 0) ? s * huge * huge : s * tiny * tiny;
    if (ix > 0x3ff00000) return (hy > 0) ? s * huge * huge : s * tiny * tiny;
    t = ax - one;
    w = (t * t) * (0.5 - t * (0.3333333333333333333333 - t * 0.25));
    u = ivln2_h * t;
    v = t * ivln2_l - w * ivln2;
    t1 = u + v;
    t1 = withLo(t1, 0);
    t2 = v - (t1 - u);
  } else {
    let ss: number, s2: number, s_h: number, s_l: number, t_h: number, t_l: number;
    n = 0;
    if (ix < 0x00100000) { ax *= two53; n -= 53; ix = HI(ax); }
    n += (ix >> 20) - 0x3ff;
    j = ix & 0x000fffff;
    ix = j | 0x3ff00000;
    if (j <= 0x3988E) k = 0;
    else if (j < 0xBB67A) k = 1;
    else { k = 0; n += 1; ix -= 0x00100000; }
    ax = withHi(ax, ix);
    u = ax - bp[k];
    v = one / (ax + bp[k]);
    ss = u * v;
    s_h = ss;
    s_h = withLo(s_h, 0);
    t_h = zero;
    t_h = withHi(t_h, ((ix >> 1) | 0x20000000) + 0x00080000 + (k << 18));
    t_l = ax - (t_h - bp[k]);
    s_l = v * ((u - s_h * t_h) - s_h * t_l);
    s2 = ss * ss;
    r = s2 * s2 * (L1 + s2 * (L2 + s2 * (L3 + s2 * (L4 + s2 * (L5 + s2 * L6)))));
    r += s_l * (s_h + ss);
    s2 = s_h * s_h;
    t_h = 3.0 + s2 + r;
    t_h = withLo(t_h, 0);
    t_l = r - ((t_h - 3.0) - s2);
    u = s_h * t_h;
    v = s_l * t_h + t_l * ss;
    p_h = u + v;
    p_h = withLo(p_h, 0);
    p_l = v - (p_h - u);
    z_h = cp_h * p_h;
    z_l = cp_l * p_h + p_l * cp + dp_l[k];
    t = n;
    t1 = (((z_h + z_l) + dp_h[k]) + t);
    t1 = withLo(t1, 0);
    t2 = z_l - (((t1 - t) - dp_h[k]) - z_h);
  }
  y1 = withLo(y, 0);
  p_l = (y - y1) * t1 + y * t2;
  p_h = y1 * t1;
  z = p_l + p_h;
  j = HI(z);
  i = LO(z) | 0;
  if (j >= 0x40900000) {
    if (((j - 0x40900000) | i) !== 0) return s * huge * huge;
    else if (p_l + ovt > z - p_h) return s * huge * huge;
  } else if ((j & 0x7fffffff) >= 0x4090cc00) {
    if (((j - (0xc090cc00 | 0)) | i) !== 0) return s * tiny * tiny;
    else if (p_l <= z - p_h) return s * tiny * tiny;
  }
  i = j & 0x7fffffff;
  k = (i >> 20) - 0x3ff;
  n = 0;
  if (i > 0x3fe00000) {
    n = j + (0x00100000 >> (k + 1));
    k = ((n & 0x7fffffff) >> 20) - 0x3ff;
    t = withHi(zero, n & ~(0x000fffff >> k));
    n = ((n & 0x000fffff) | 0x00100000) >> (20 - k);
    if (j < 0) n = -n;
    p_h -= t;
  }
  t = withLo(p_l + p_h, 0);
  u = t * lg2_h;
  v = (p_l - (t - p_h)) * lg2 + t * lg2_l;
  z = u + v;
  w = v - (z - u);
  t = z * z;
  t1 = z - t * (P1 + t * (P2 + t * (P3 + t * (P4 + t * P5))));
  r = (z * t1) / (t1 - two) - (w + z * w);
  z = one - (r - z);
  j = (HI(z) + (n << 20)) | 0;
  if ((j >> 20) <= 0) z = z * v8Pow(2, n);   // scalbn (subnormal results only — never in this harness's range)
  else z = withHi(z, (HI(z) + (n << 20)) | 0);
  return s * z;
}
const v8Pow = Math.pow;
if (!process.env.PARITY_NATIVE_POW) Math.pow = fdlibmPow;

const outDir = process.argv[2];
if (!outDir) { console.log('usage: node --no-warnings scripts/parity_trackers_dump.ts <outDir>'); process.exit(2); }
mkdirSync(outDir, { recursive: true });

// ── SDRScreen keeps its OWN copies of five constants (L501–519): they must be the ones imported here ──
{
  const src = readFileSync(new URL('../src/screens/SDRScreen.tsx', import.meta.url), 'utf8');
  const want: Record<string, number> = { SQL_AUTO_MARGIN_DEFAULT, SQL_AUTO_HYST_DB, SQL_AUTO_HANG_MS, SQL_AUTO_FALL, SQL_AUTO_RISE };
  for (const [k, v] of Object.entries(want)) {
    const m = src.match(new RegExp(`^const ${k} = ([0-9.]+);`, 'm'));
    if (!m || Number(m[1]) !== v) { console.log(`✗ SDRScreen's ${k} is ${m?.[1]} — the harness has ${v}: update the port`); process.exit(1); }
  }
  // and the block still reads the way the harness reproduces it (a cheap tripwire, not a proof)
  for (const line of [
    'const a = autoChan < trk.base ? SQL_AUTO_FALL : sqlSnr >= SQL_AUTO_SNR_SIGNAL ? 0',
    'if (gateOpen ? !trk.sentOpen : (trk.sentOpen || wantDb !== trk.sentDb)) {',
    'const decide = trk.base + sqlAutoMarginRef.current - (openish ? SQL_AUTO_HYST_DB : 0);',
    'if (autoChan >= decide || sqlSnr >= SQL_AUTO_SNR_OPEN) trk.openAt = nowMs;',
    "t.base = NaN; t.key = ''; t.openAt = 0; t.shown = NaN; t.sentOpen = false; t.sentDb = NaN; t.near = NaN; t.everShut = false;",
    'const r = bt.onFrame(newBins, {',
    'bt.setStereo(binauralStereoHint(bs.iq, on));',
    'const want = sqlBTrack.current.tick(chB, bKey, bEx, sqlAutoMarginRef.current, Date.now(), S_BAR_TOP_DB - vg);',
    "if (want !== null && want !== abNow.squelchB) {",
    'if (on) { sqlBTrack.current.reset();',   // ★ 12-17 + the native tracker's reset beside it
  ]) if (!src.includes(line)) { console.log(`✗ SDRScreen no longer has: ${line}\n  — re-read the block and update this harness + the C++ port`); process.exit(1); }
}

// ── binary writer ──
class Writer {
  private fd: number; private buf = Buffer.alloc(1 << 22); private off = 0;
  constructor(path: string) { this.fd = openSync(path, 'w'); }
  private room(n: number) { if (this.off + n > this.buf.length) { writeSync(this.fd, this.buf, 0, this.off); this.off = 0; if (n > this.buf.length) this.buf = Buffer.alloc(n * 2); } }
  u8(v: number) { this.room(1); this.buf.writeUInt8(v, this.off); this.off += 1; }
  u32(v: number) { this.room(4); this.buf.writeUInt32LE(v, this.off); this.off += 4; }
  f64(v: number) { this.room(8); this.buf.writeDoubleLE(v, this.off); this.off += 8; }
  b(v: boolean) { this.u8(v ? 1 : 0); }
  str(s: string) { const e = Buffer.from(s, 'utf8'); this.u32(e.length); this.room(e.length); e.copy(this.buf, this.off); this.off += e.length; }
  f32s(a: Float32Array) { this.u32(a.length); const n = a.length * 4; this.room(n); Buffer.from(a.buffer, a.byteOffset, n).copy(this.buf, this.off); this.off += n; }
  close() { writeSync(this.fd, this.buf, 0, this.off); closeSync(this.fd); }
}

// ── deterministic randomness ──
let seedState = 0x9e3779b9;
function rnd(): number {   // mulberry32
  seedState = (seedState + 0x6d2b79f5) | 0;
  let t = seedState;
  t = Math.imul(t ^ (t >>> 15), t | 1);
  t ^= t + Math.imul(t ^ (t >>> 7), t | 61);
  return ((t ^ (t >>> 14)) >>> 0) / 4294967296;
}
const gauss = () => (rnd() + rnd() + rnd() - 1.5) * 2;

// ── a spectrum frame: noise + signals, in absolute Hz ──
type Sig =
  | { k: 'ssb'; c: number; lsb: boolean; db: number; on: boolean }          // a voice; `on` = talking this frame
  | { k: 'car'; c: number; db: number; side: number }                         // AM carrier (+ sidebands `side` dB down, 0 = none)
  | { k: 'cw'; c: number; db: number }
  | { k: 'fm'; c: number; dev: number; db: number };
function frame(n: number, centre: number, span: number, floorDb: number, sigs: Sig[]): Float32Array {
  const lin = new Float64Array(n);
  const binHz = span / n;
  for (let k = 0; k < n; k++) lin[k] = Math.pow(10, (floorDb + 2.5 * gauss()) / 10);
  const add = (hz: number, db: number) => {
    const k = Math.round((hz - centre) / binHz + n / 2);
    if (k >= 0 && k < n) lin[k] += Math.pow(10, db / 10);
  };
  const band = (lo: number, hi: number, db: number, ragged: number) => {
    const a = Math.max(0, Math.ceil((lo - centre) / binHz + n / 2)), b = Math.min(n - 1, Math.floor((hi - centre) / binHz + n / 2));
    for (let k = a; k <= b; k++) lin[k] += Math.pow(10, (db + ragged * gauss()) / 10);
  };
  for (const s of sigs) {
    if (s.k === 'ssb') {
      if (!s.on) continue;
      // low audio strongest (against the transmitter's filter edge), falling toward the top, ragged formants
      const f0 = s.lsb ? -1 : 1;
      for (let a = 180; a < 2700; a += Math.max(binHz, 20)) {
        const tilt = -6 * (a - 180) / 2520;
        if (rnd() < 0.15) continue;
        band(s.c + f0 * a - binHz / 2, s.c + f0 * a + binHz / 2, s.db + tilt, 4);
      }
    } else if (s.k === 'car') {
      add(s.c, s.db);
      if (s.side) { band(s.c - 4500, s.c - 100, s.db - s.side, 5); band(s.c + 100, s.c + 4500, s.db - s.side, 5); }
    } else if (s.k === 'cw') add(s.c, s.db);
    else band(s.c - s.dev, s.c + s.dev, s.db, 3);
  }
  const out = new Float32Array(n);
  for (let k = 0; k < n; k++) out[k] = 10 * Math.log10(lin[k]);
  return out;
}

const PASS: Record<string, [number, number]> = {
  usb: [50, 2700], lsb: [-2700, -50], am: [-5000, 5000], sam: [-4500, 4500], cw: [-200, 200], cwu: [300, 700], cwl: [-700, -300],
  nfm: [-6000, 6000], fm: [-6000, 6000], wfm: [-90000, 90000], dab: [-768000, 768000], amn: [-2500, 2500], dsb: [-4000, 4000],
  sau: [-4500, 4500], ecssl: [-4500, -50],
};

// ═════════════════════════════════════════ BINAURAL ═════════════════════════════════════════
const SINK_IDS: Record<string, number> = {
  setBinauralSource: 0, setBinauralOffset: 1, setBinauralStereo: 2, setBinauralDial: 3,
  setBinauralSsbHint: 4, setBinauralSsbHint2: 5, setBinauralSpread: 6,
};
let calls: Array<[number, number[]]> = [];
const sink = new Proxy({}, {
  get: (_t, k) => (...a: unknown[]) => { calls.push([SINK_IDS[String(k)], a.map((x) => (typeof x === 'boolean' ? (x ? 1 : 0) : Number(x)))]); },
});

const BW = new Writer(join(outDir, 'binaural.bin'));
let bFrames = 0, bCalls = 0, bFirst = 0, bSecond = 0, bOk = 0, bGateOn = 0;
const callCount: number[] = [0, 0, 0, 0, 0, 0, 0];
function flushCalls(w: Writer) {
  w.u32(calls.length);
  for (const [id, args] of calls) { w.u8(id); w.u8(args.length); for (const a of args) w.f64(a); callCount[id]++; }
  bCalls += calls.length; calls = [];
}

type BinScenario = {
  name: string; frames: number; n: number; span: number; mode: string; dt: number;
  serverLive?: boolean; serverIq?: boolean;
  step: (f: number, st: BinState) => void;   // moves dial / signals / mode / view
};
type BinState = { dial: number; centre: number; mode: string; n: number; span: number; sigs: Sig[]; floor: number; dab: boolean; lo?: number; hi?: number; jitter: boolean; centreOnDial: boolean };

function runBinaural(sc: BinScenario) {
  const bt = new BinauralTracker(sink as never);
  const gate = new OnSignalGate();
  const st: BinState = { dial: 7_100_000, centre: 7_100_000, mode: sc.mode, n: sc.n, span: sc.span, sigs: [], floor: -110, dab: false, jitter: false, centreOnDial: false };
  let now = 1.7e12 + Math.floor(rnd() * 1e6);
  // the screen's effects: reset on going live, then the stereo hint effect
  bt.reset(); gate.reset();
  BW.u8(0x52 /* R */); flushCalls(BW);
  const hint0 = sc.serverLive ? binauralStereoHint(!!sc.serverIq, gate.on) : 0;
  bt.setStereo(hint0); BW.u8(0x53 /* S */); BW.f64(hint0); flushCalls(BW);
  for (let f = 0; f < sc.frames; f++) {
    sc.step(f, st);
    now += sc.dt + (sc.dt > 0 ? Math.floor((rnd() - 0.5) * 30) : 0);
    if (st.centreOnDial) st.centre = st.dial;
    const [plo, phi] = PASS[st.mode] ?? [-3000, 3000];
    const lo = st.lo ?? plo, hi = st.hi ?? phi;
    const tune = st.dial + (st.jitter ? Math.round(rnd() * 2 - 1) : 0);
    const bins = frame(st.n, st.centre, st.span, st.floor, st.sigs);
    // ── SDRScreen L10741–10754, with Date.now() → `now` ──
    const g = { centerHz: st.centre, bwHz: st.span, tuneHz: tune, lo, hi };
    const trackerMode = st.dab ? 'dab' : st.mode;
    const r = bt.onFrame(bins, g, trackerMode, now);
    let gateRan = false;
    if (sc.serverLive) {
      gateRan = true;
      const on = gate.step(sigFamily(st.mode), Number(tune), r, bt.present, now,
        { binHz: bins.length > 0 ? st.span / bins.length : 0, passHz: Math.abs(hi - lo) });
      bt.setStereo(binauralStereoHint(!!sc.serverIq, on));
    }
    // stateless readings, for coverage of spectrumOffset on its own
    const pk = spectrumOffset(bins, g, 'peak', 0), ce = spectrumOffset(bins, g, 'centroid', 0);
    BW.u8(0x46 /* F */);
    BW.f32s(bins);
    BW.f64(g.centerHz); BW.f64(g.bwHz); BW.f64(g.tuneHz); BW.f64(g.lo); BW.f64(g.hi);
    BW.str(trackerMode); BW.str(st.mode); BW.f64(Number(tune));
    BW.b(!!sc.serverLive); BW.b(!!sc.serverIq); BW.f64(now);
    BW.b(r.ok); BW.f64(r.hz); BW.b(bt.present); BW.f64(bt.firstHz); BW.f64(bt.secondHz); BW.b(gateRan); BW.b(gate.on);
    BW.b(pk.ok); BW.f64(pk.hz); BW.b(ce.ok); BW.f64(ce.hz);
    flushCalls(BW);
    bFrames++; if (Number.isFinite(bt.firstHz)) bFirst++; if (Number.isFinite(bt.secondHz)) bSecond++; if (r.ok) bOk++; if (gate.on) bGateOn++;
    // occasional screen events: an FM stereo-hint effect, binaural toggled (reset)
    if (!sc.serverLive && rnd() < 0.01) {
      const h = Math.floor(rnd() * 3); bt.setStereo(h); BW.u8(0x53); BW.f64(h); flushCalls(BW);
    }
    if (rnd() < 0.002) { bt.reset(); gate.reset(); BW.u8(0x52); flushCalls(BW); }
  }
}

const talk = (f: number, period = 14, gap = 4) => (f % period) < period - gap;   // syllables and gaps
const scen: BinScenario[] = [];
for (const [n, span] of [[1024, 24000], [1024, 48000], [2048, 96000], [1024, 96000], [1024, 200000], [1024, 250000], [1024, 300000], [512, 12000]] as const) {
  for (const lsb of [false, true]) {
    // a voice drifting off tune in steps, then swept through
    scen.push({ name: `ssb drift ${lsb ? 'L' : 'U'} ${n}/${span}`, frames: 420, n, span, mode: lsb ? 'lsb' : 'usb', dt: 100,
      serverLive: span <= 48000, serverIq: true,
      step: (f, st) => {
        if (f === 0) { st.sigs = [{ k: 'ssb', c: st.dial + (lsb ? 0 : 0), lsb, db: -80, on: true }]; st.jitter = span >= 96000; }
        (st.sigs[0] as { on: boolean }).on = talk(f + Math.floor(rnd() * 2));
        if (f > 60 && f < 200 && f % 20 === 0) st.dial += (rnd() < 0.5 ? 100 : -100) * (1 + Math.floor(rnd() * 5));
        if (f >= 200 && f < 320) st.dial += lsb ? -50 : 50;   // a sweep through the band
        if (f === 330) st.dial = (st.sigs[0] as { c: number }).c + (rnd() - 0.5) * 120;   // back on tune
      } });
    // two voices either side of the dial (a QSO taking turns), and two in the passband at once
    scen.push({ name: `ssb two ${lsb ? 'L' : 'U'} ${n}/${span}`, frames: 360, n, span, mode: lsb ? 'lsb' : 'usb', dt: 100,
      step: (f, st) => {
        const s = lsb ? -1 : 1;
        if (f === 0) st.sigs = [{ k: 'ssb', c: st.dial - s * 600, lsb, db: -82, on: true }, { k: 'ssb', c: st.dial + s * 900, lsb, db: -86, on: false }];
        const turn = Math.floor(f / 40) % 3;
        (st.sigs[0] as { on: boolean }).on = turn !== 1 && talk(f, 11, 3);
        (st.sigs[1] as { on: boolean }).on = turn !== 0 && talk(f + 5, 13, 3);
        if (f === 180) st.sigs.push({ k: 'ssb', c: st.dial + s * 3200, lsb, db: -78, on: true });
        if (f > 240 && f % 30 === 0) st.dial += s * 150;
      } });
  }
  // a voice whose transmitter drifts (an old rig warming up): the cue moves every few frames, so the hint is restated
  for (const lsb of [false, true]) scen.push({ name: `ssb warm-up drift ${lsb ? 'L' : 'U'} ${n}/${span}`, frames: 300, n, span, mode: lsb ? 'lsb' : 'usb', dt: 100,
    serverLive: true, serverIq: false,
    step: (f, st) => {
      if (f === 0) st.sigs = [{ k: 'ssb', c: st.dial + (lsb ? 300 : -300), lsb, db: -79, on: true }, { k: 'ssb', c: st.dial + (lsb ? -1500 : 1500), lsb, db: -83, on: true }];
      (st.sigs[0] as { c: number }).c += 4 + 2 * gauss();
      (st.sigs[1] as { on: boolean }).on = talk(f, 10, 3);
      if (f === 150) st.dial += lsb ? 400 : -400;
    } });
  // AM: a carrier with sidebands, a selective fade, a retune, a neighbour taking over
  for (const mode of ['am', 'sam', 'amn', 'dsb', 'sau']) {
    scen.push({ name: `${mode} ${n}/${span}`, frames: 300, n, span, mode, dt: 100, serverLive: mode !== 'dsb', serverIq: mode === 'sau',
      step: (f, st) => {
        if (f === 0) { st.dial = 6_105_000; st.centre = 6_100_000; st.sigs = [{ k: 'car', c: 6_105_000 + 37, db: -60, side: 18 }, { k: 'car', c: 6_110_000, db: -55, side: 15 }]; }
        const car = st.sigs[0] as { db: number; c: number };
        car.db = (f % 50) > 40 ? -95 : -60 + 3 * gauss();            // fades
        if (f === 100) st.dial += 220;                                 // off tune
        if (f === 150) st.dial -= 250;
        if (f > 180 && f < 200) st.dial += 7;
        if (f === 230) st.dial = 6_110_000 + 15;                       // onto the neighbour
        if (f === 270) st.lo = -2000, st.hi = 2000;                    // a narrower passband
      } });
  }
  // CW: keying, pitch either side, a CWL passband below the dial (Kiwi style)
  for (const mode of ['cw', 'cwu', 'cwl']) {
    scen.push({ name: `${mode} ${n}/${span}`, frames: 260, n, span, mode, dt: 100, serverLive: span <= 96000, serverIq: false,
      step: (f, st) => {
        const [lo, hi] = PASS[mode];
        if (f === 0) { st.dial = 14_025_000; st.centre = 14_020_000; st.sigs = [{ k: 'cw', c: 14_025_000 + (lo + hi) / 2 + 40, db: -70 }]; }
        (st.sigs[0] as { db: number }).db = (f % 9) < 5 ? -70 : -200;   // marks and spaces
        if (f % 60 === 30) st.dial += (rnd() - 0.5) * 300;
        if (f > 200) st.dial += 3;
      } });
  }
  // FM family: a centroid wobbling with the modulation
  for (const mode of ['nfm', 'fm', 'wfm']) {
    const wide = mode === 'wfm';
    scen.push({ name: `${mode} ${n}/${span}`, frames: 200, n, span: wide ? Math.max(span, 400000) : span, mode, dt: 100,
      step: (f, st) => {
        if (f === 0) { st.dial = wide ? 98_800_000 : 145_500_000; st.centre = st.dial + 3000; st.sigs = [{ k: 'fm', c: st.dial + 900, dev: wide ? 70000 : 3500, db: -70 }]; }
        if (st.sigs.length) (st.sigs[0] as { c: number }).c += (rnd() - 0.5) * (wide ? 3000 : 300);
        if (f === 120) st.dial += wide ? 25000 : 2500;
        if (f > 160) st.sigs = [];
      } });
  }
}
// noise only, DAB, mode switches mid-stream, zoom changes, VFO-centred views, fast frames
// ★ a QSO with LONG overs at modest levels: while one talks, the other's held average decays (COARSE_HOLD_DECAY) toward
//   the separate() threshold — the level sweep puts some of them right on it, so the hold's rate decides
for (const db of [-101, -99, -97, -95, -93]) for (const lsb of [false, true]) {
  scen.push({ name: `qso long overs ${db} ${lsb ? 'L' : 'U'}`, frames: 700, n: 1024, span: 48000, mode: lsb ? 'lsb' : 'usb', dt: 100,
    step: (f, st) => {
      const s = lsb ? -1 : 1;
      if (f === 0) st.sigs = [{ k: 'ssb', c: st.dial - s * 700, lsb, db, on: true }, { k: 'ssb', c: st.dial + s * 800, lsb, db: db + 2, on: false }];
      const turn = Math.floor(f / (60 + (f % 3))) % 2;
      (st.sigs[0] as { on: boolean }).on = turn === 0 && talk(f, 10, 2);
      (st.sigs[1] as { on: boolean }).on = turn === 1 && talk(f + 3, 12, 3);
    } });
}
scen.push({ name: 'noise usb', frames: 300, n: 1024, span: 48000, mode: 'usb', dt: 100, step: () => {} });
scen.push({ name: 'noise am', frames: 300, n: 1024, span: 48000, mode: 'am', dt: 100, step: () => {} });
scen.push({ name: 'dab', frames: 200, n: 2048, span: 2_048_000, mode: 'dab', dt: 100,
  step: (f, st) => { if (f === 0) { st.dab = true; st.dial = 225_648_000; st.centre = st.dial; } if (f === 100) st.dab = false; } });
const MODES = ['usb', 'lsb', 'am', 'cw', 'nfm', 'wfm', 'sam', 'cwl', 'usb', 'dab', 'ecssl'];
scen.push({ name: 'mode switches', frames: 1600, n: 1024, span: 48000, mode: 'usb', dt: 100, serverLive: true, serverIq: false,
  step: (f, st) => {
    if (f === 0) st.sigs = [{ k: 'ssb', c: st.dial + 120, lsb: false, db: -78, on: true }, { k: 'car', c: st.dial - 8000, db: -62, side: 20 }, { k: 'cw', c: st.dial + 600, db: -72 }];
    (st.sigs[0] as { on: boolean }).on = talk(f);
    if (f % 80 === 0) { st.mode = MODES[(f / 80) % MODES.length]; st.lo = undefined; st.hi = undefined; st.dab = st.mode === 'dab'; if (st.dab) st.mode = 'usb'; }
    if (f % 80 === 40) st.dial += (rnd() - 0.5) * 2000;
    if (f % 200 === 100) st.dial = st.centre - 8000 + 30;   // onto the AM carrier
  } });
scen.push({ name: 'zooms', frames: 1200, n: 1024, span: 24000, mode: 'usb', dt: 100, serverLive: true, serverIq: true,
  step: (f, st) => {
    if (f === 0) st.sigs = [{ k: 'ssb', c: st.dial - 400, lsb: false, db: -80, on: true }, { k: 'ssb', c: st.dial + 1600, lsb: false, db: -84, on: true }];
    (st.sigs[0] as { on: boolean }).on = talk(f, 12, 3);
    (st.sigs[1] as { on: boolean }).on = talk(f + 6, 15, 5);
    if (f % 100 === 0) { const spans = [24000, 48000, 96000, 102400, 120000, 200000, 256000, 300000, 48000, 12000, 24000, 64000]; st.span = spans[(f / 100) % spans.length]; }
    if (f % 150 === 75) { st.n = [1024, 2048, 512, 1024][(f / 150 | 0) % 4]; }
    if (f % 70 === 35) st.dial += (rnd() - 0.5) * 600;
    st.centreOnDial = f % 400 > 200;
  } });
scen.push({ name: 'fast frames', frames: 800, n: 1024, span: 48000, mode: 'am', dt: 33, serverLive: true,
  step: (f, st) => {
    if (f === 0) { st.sigs = [{ k: 'car', c: st.dial + 12, db: -58, side: 20 }]; st.jitter = true; }
    if (f % 100 === 50) st.dial += (rnd() - 0.5) * 400;
    if (f % 100 === 75) st.dial = (st.sigs[0] as { c: number }).c + Math.round((rnd() - 0.5) * 20);
  } });
scen.push({ name: 'slow frames usb', frames: 500, n: 1024, span: 48000, mode: 'usb', dt: 250, serverLive: true,
  step: (f, st) => {
    if (f === 0) st.sigs = [{ k: 'ssb', c: st.dial + 700, lsb: false, db: -79, on: true }];
    (st.sigs[0] as { on: boolean }).on = talk(f, 8, 2) && (f % 200) < 150;
    if (f % 50 === 25) st.dial += (rnd() < 0.5 ? -1 : 1) * 250;
  } });

for (const sc of scen) runBinaural(sc);
BW.close();

// ═════════════════════════════════════════ AUTO SQUELCH ═════════════════════════════════════════
type Slot = { frequency: number; mode: string; bandwidthLow: number; bandwidthHigh: number };
const SW = new Writer(join(outDir, 'squelch.bin'));
let sFrames = 0, sSends = 0, sOpenSends = 0, sRan = 0, sGateFlips = 0, bTicks = 0, bWants = 0, bSends = 0, bOff = 0;

// SDRScreen's tracker ref (L5405) — and its reset (setSquelchAuto(true), L13144)
const sqlAutoTrk = { current: { base: NaN, key: '', openAt: 0, shown: NaN, sentOpen: false, sentDb: NaN, near: NaN, everShut: false } };
function setSquelchAutoOn() {
  const t = sqlAutoTrk.current;
  t.base = NaN; t.key = ''; t.openAt = 0; t.shown = NaN; t.sentOpen = false; t.sentDb = NaN; t.near = NaN; t.everShut = false;
}

/** THE BLOCK — SDRScreen.tsx onSpectrum, 12-17 L10964–11059, line for line (React / bar drawing left out: sqlPos, setSqlAutoOk). */
function autoSquelchBlock(io: {
  meterBk: string; rawLevelDbm: number; chA: number; snrDb: number; enabled: boolean;
  s: Slot & { bwHz: number; centerHz: number; trueCenterHz?: number; trueBwHz?: number }; abOther: Slot | null;
  newBins: Float32Array; sqlSnrIn: number; margin: number; nowMs: number;
}) {
  const { meterBk, rawLevelDbm, chA, snrDb, s, newBins } = io;
  const out = { autoChan: NaN, autoOk: false, ran: false, decide: NaN, gateOpen: false, send: 0, sendDb: NaN };
  const autoChan = meterBk === 'kiwi' ? rawLevelDbm                                   // L10964
    : meterBk === 'vibe'            ? chA
    : meterBk === 'ubersdr'         ? snrDb
    : NaN;
  out.autoChan = autoChan;
  const autoOk = Number.isFinite(autoChan);                                             // L10967
  out.autoOk = autoOk;
  if (io.enabled && autoOk) {                                                           // L10969
    out.ran = true;
    const trk = sqlAutoTrk.current;
    const aSl = io.abOther;                                                             // L10981 (abRows && active B && abNow.other)
    const key = aSl ? `${Math.round(aSl.frequency)}|${aSl.mode}|${aSl.bandwidthLow}|${aSl.bandwidthHigh}`
      : `${Math.round(s.frequency)}|${s.mode}|${s.bandwidthLow}|${s.bandwidthHigh}`;
    if (key !== trk.key) { trk.key = key; trk.base = NaN; trk.near = NaN; trk.everShut = false; }
    const excess = aSl
      ? channelExcessDb(newBins, s.trueCenterHz ?? s.centerHz, s.trueBwHz ?? s.bwHz, aSl.frequency, aSl.bandwidthLow, aSl.bandwidthHigh)
      : channelExcessDb(newBins, s.frequency, s.bwHz, s.frequency, s.bandwidthLow, s.bandwidthHigh);
    const nearInst = Number.isFinite(excess) ? autoChan - excess : NaN;
    if (Number.isFinite(nearInst)) {
      trk.near = Number.isFinite(trk.near) ? trk.near + (nearInst - trk.near) * SQL_NEAR_SMOOTH : nearInst;
      if (!Number.isFinite(trk.base)) trk.base = nearInst;
    }
    const nowMs = io.nowMs;                                                             // L10998 Date.now()
    const openish = (nowMs - trk.openAt) < SQL_AUTO_HANG_MS;
    const sqlSnr = io.sqlSnrIn;                                                         // L11009 (isLocal ? channelSnrDb() : NaN)
    const a = autoChan < trk.base ? SQL_AUTO_FALL : sqlSnr >= SQL_AUTO_SNR_SIGNAL ? 0
      : (openish ? (trk.everShut ? 0 : SQL_AUTO_SEED_RISE) : SQL_AUTO_RISE);
    trk.base = Number.isFinite(trk.base) ? trk.base + (autoChan - trk.base) * a : autoChan;
    if (Number.isFinite(trk.near) && trk.base > trk.near + SQL_NEAR_CEIL_DB) trk.base = trk.near + SQL_NEAR_CEIL_DB;
    if (Number.isFinite(trk.near) && trk.base < trk.near - SQL_NEAR_FLOOR_DB) trk.base = trk.near - SQL_NEAR_FLOOR_DB;
    const decide = trk.base + io.margin - (openish ? SQL_AUTO_HYST_DB : 0);            // sqlAutoMarginRef.current
    if (autoChan >= decide || sqlSnr >= SQL_AUTO_SNR_OPEN) trk.openAt = nowMs;
    const gateOpen = (nowMs - trk.openAt) < SQL_AUTO_HANG_MS;
    if (!gateOpen) trk.everShut = true;
    trk.shown = decide;
    out.decide = decide; out.gateOpen = gateOpen;
    const wantDb = Math.round(decide);
    if (gateOpen ? !trk.sentOpen : (trk.sentOpen || wantDb !== trk.sentDb)) {
      trk.sentOpen = gateOpen;
      if (!gateOpen) trk.sentDb = wantDb;
      // sqlApplyRef.current?.(meterBk, gateOpen ? null : decide)
      out.send = gateOpen ? 1 : 2; out.sendDb = gateOpen ? NaN : decide;
    }
  }
  return out;
}

type SqScenario = {
  name: string; frames: number; backend: 'vibe' | 'kiwi' | 'ubersdr' | 'owrx'; witness: boolean; ab: boolean; dt: number; mode: string;
  step: (f: number, st: SqState) => void;
};
type SqState = { dial: number; mode: string; lo: number; hi: number; span: number; n: number; centre: number; floor: number; sigs: Sig[];
  enabled: boolean; margin: number; trueCentre: number | undefined; bDial: number; bMode: string; agc: number };

function passLevel(bins: Float32Array, centre: number, span: number, f: number, lo: number, hi: number): number {
  const n = bins.length, binHz = span / n;
  const a = Math.max(0, Math.ceil((f + lo - centre) / binHz + n / 2)), b = Math.min(n - 1, Math.floor((f + hi - centre) / binHz + n / 2));
  let p = 0; for (let k = a; k <= b; k++) p += Math.pow(10, bins[k] / 10);
  return b >= a ? 10 * Math.log10(p) : -150;
}

function runSquelch(sc: SqScenario) {
  const st: SqState = { dial: 7_150_000, mode: sc.mode, lo: PASS[sc.mode][0], hi: PASS[sc.mode][1], span: 48000, n: 1024, centre: 7_150_000,
    floor: -112, sigs: [], enabled: true, margin: SQL_AUTO_MARGIN_DEFAULT, trueCentre: undefined, bDial: 7_158_000, bMode: 'usb', agc: 0 };
  let now = 1.7e12 + Math.floor(rnd() * 1e6);
  setSquelchAutoOn(); SW.u8(0x52);
  let wasOpen = false;
  // ★ VFO B (VibeServer only): SDRScreen L4735 sqlBTrack, L4744 reset on B-auto-on, L11119–11125 the tick and send rule.
  const hasB = sc.backend === 'vibe';
  const sqlBTrack = { current: new SqlAutoTrack() };
  let bAuto = hasB, squelchB = NaN, echo = NaN;   // abNow.squelchB (NaN = undefined until the server says), the server's echo
  if (hasB) { sqlBTrack.current.reset(); SW.u8(0x62 /* b */); }
  for (let f = 0; f < sc.frames; f++) {
    const prevEnabled = st.enabled;
    sc.step(f, st);
    if (st.enabled && !prevEnabled) { setSquelchAutoOn(); SW.u8(0x52); }   // auto switched back on: reseed
    now += sc.dt + Math.floor((rnd() - 0.5) * 40);
    const trueC = st.trueCentre ?? st.centre;
    const bSig: Sig = { k: 'ssb', c: st.bDial + 20, lsb: false, db: -84, on: talk(f + 2, 11, 4) && (f % 200) < 120 && (f % 40) < 26 };
    const bins = frame(st.n, trueC, st.span, st.floor + st.agc, [...st.sigs, ...(hasB ? [bSig] : [])].map((s) => ({ ...s, db: s.db + st.agc })) as Sig[]);
    // The backends' figures, from the frame (the A channel — VFO A's slot when B is active)
    const aF = sc.ab ? st.dial : st.dial, aLo = st.lo, aHi = st.hi;
    const lvl = passLevel(bins, trueC, st.span, aF, aLo, aHi) - 6 + 0.5 * gauss();
    const floorPass = st.floor + st.agc + 10 * Math.log10(Math.max(1, (aHi - aLo) / (st.span / st.n)));
    const snr = lvl - floorPass;
    const chA = lvl, rawLevelDbm = lvl - 23, snrDb = Math.max(0, snr);
    const sqlSnr = sc.backend === 'vibe' && sc.witness ? snr + gauss() : NaN;
    // The status this frame carries. With VFO A/B, B is the active VFO (s = B's), A waits in `other`.
    const sB: Slot = { frequency: st.bDial, mode: st.bMode, bandwidthLow: PASS[st.bMode][0], bandwidthHigh: PASS[st.bMode][1] };
    const sA: Slot = { frequency: st.dial, mode: st.mode, bandwidthLow: st.lo, bandwidthHigh: st.hi };
    const sSlot = sc.ab ? sB : sA;
    const s = { ...sSlot, bwHz: st.span, centerHz: st.centre, trueCenterHz: st.trueCentre, trueBwHz: undefined as number | undefined };
    const o = autoSquelchBlock({ meterBk: sc.backend, rawLevelDbm, chA, snrDb, enabled: st.enabled, s, abOther: sc.ab ? sA : null,
      newBins: bins, sqlSnrIn: sqlSnr, margin: st.margin, nowMs: now });
    const t = sqlAutoTrk.current;
    SW.u8(0x46);
    SW.b(st.enabled); SW.f64(o.autoChan);
    SW.f32s(bins);
    SW.f64(s.frequency); SW.str(s.mode); SW.f64(s.bandwidthLow); SW.f64(s.bandwidthHigh);
    SW.f64(s.bwHz); SW.f64(s.trueCenterHz ?? s.centerHz); SW.f64(s.trueBwHz ?? s.bwHz);
    SW.b(sc.ab); SW.f64(sA.frequency); SW.str(sA.mode); SW.f64(sA.bandwidthLow); SW.f64(sA.bandwidthHigh);
    SW.f64(sqlSnr); SW.f64(st.margin); SW.f64(now);
    // expected
    SW.b(o.autoOk); SW.b(o.ran); SW.f64(o.decide); SW.b(o.gateOpen); SW.u8(o.send); SW.f64(o.sendDb);
    SW.f64(t.base); SW.f64(t.near); SW.f64(t.openAt); SW.b(t.everShut); SW.b(t.sentOpen); SW.f64(t.sentDb); SW.f64(t.shown);
    // and the excess on both geometries, stateless
    SW.f64(channelExcessDb(bins, s.frequency, s.bwHz, s.frequency, s.bandwidthLow, s.bandwidthHigh));
    SW.f64(channelExcessDb(bins, s.trueCenterHz ?? s.centerHz, s.trueBwHz ?? s.bwHz, sA.frequency, sA.bandwidthLow, sA.bandwidthHigh));
    // ── VFO B: `if (sqlBAutoRef.current && Number.isFinite(chB) && bSl)` — bSl = s when B is active, else abNow.other ──
    if (hasB) {
      const wasB = bAuto;
      bAuto = !(f >= 350 && f < 380);
      if (bAuto && !wasB) { sqlBTrack.current.reset(); SW.u8(0x62); }                 // B's auto on again (L4744)
      if (Number.isFinite(echo)) { squelchB = echo; echo = NaN; }                      // the server's watch echo, a frame later
      if (f % 150 === 75) squelchB = -60 - Math.floor(rnd() * 10);                     // a hand on B's slider meanwhile
      if (f % 50 === 20 && Number.isFinite(sqlBTrack.current.shown)) squelchB = Math.round(sqlBTrack.current.shown);   // …already where auto would put it
      const chB = f % 97 === 13 ? NaN : passLevel(bins, trueC, st.span, sB.frequency, sB.bandwidthLow, sB.bandwidthHigh) - 6 + 0.5 * gauss();
      if (bAuto && Number.isFinite(chB)) {
        const bSl = sB;
        const topRaw = (f % 300) < 40 ? -100 - st.agc : -27 - (f % 5);                 // S_BAR_TOP_DB − vg (low: the clamp)
        const binsC = s.trueCenterHz ?? s.centerHz, binsBw = s.trueBwHz ?? s.bwHz;
        // ── SDRScreen L11120–11124 ──
        const bKey = `${Math.round(bSl.frequency)}|${bSl.mode}|${bSl.bandwidthLow}|${bSl.bandwidthHigh}`;
        const bEx = channelExcessDb(bins, binsC, binsBw, bSl.frequency, bSl.bandwidthLow, bSl.bandwidthHigh);
        const want = sqlBTrack.current.tick(chB, bKey, bEx, st.margin, now, topRaw);
        let sent = false;
        if (want !== null && want !== squelchB) { sent = true; echo = want; }            // client.setSquelchVfo('B', want)
        const T = sqlBTrack.current;
        SW.u8(0x42 /* B */);
        SW.f64(chB); SW.f64(bSl.frequency); SW.str(bSl.mode); SW.f64(bSl.bandwidthLow); SW.f64(bSl.bandwidthHigh);
        SW.f64(binsC); SW.f64(binsBw); SW.f64(st.margin); SW.f64(now); SW.f64(topRaw); SW.f64(squelchB);
        SW.b(want !== null); SW.f64(want ?? NaN); SW.b(sent); SW.f64(T.shown);
        SW.f64(T.base); SW.f64(T.near); SW.f64(T.openAt); SW.b(T.everShut); SW.b(T.sent !== null); SW.f64(T.sent ?? NaN);
        bTicks++; if (want !== null) bWants++; if (sent) bSends++; if (want === -999) bOff++;
      }
    }
    sFrames++; if (o.ran) sRan++;
    if (o.send) { sSends++; if (o.send === 1) sOpenSends++; }
    if (o.ran && o.gateOpen !== wasOpen) { sGateFlips++; wasOpen = o.gateOpen; }
  }
}

const sq: SqScenario[] = [];
for (const backend of ['vibe', 'kiwi', 'ubersdr', 'owrx'] as const) for (const witness of [false, true]) for (const ab of [false, true]) {
  if (witness && backend !== 'vibe') continue;
  for (const mode of ['usb', 'lsb', 'nfm', 'am']) {
    sq.push({ name: `${backend} ${witness ? 'snr' : ''} ${ab ? 'AB' : ''} ${mode}`, frames: 700, backend, witness, ab, dt: 70 + Math.floor(rnd() * 60), mode,
      step: (f, st) => {
        const lsb = st.mode === 'lsb';
        if (f === 0) {
          st.sigs = st.mode === 'nfm' ? [{ k: 'fm', c: st.dial, dev: 3000, db: -75 }]
            : st.mode === 'am' ? [{ k: 'car', c: st.dial, db: -62, side: 18 }]
            : [{ k: 'ssb', c: st.dial, lsb, db: -88, on: true }];
          if (rnd() < 0.5) st.sigs.push({ k: 'ssb', c: st.dial + 9000, lsb: false, db: -80, on: true });   // a busy neighbour
        }
        const s0 = st.sigs[0] as { on?: boolean; db: number };
        // overs with syllable gaps, then silence (the hang, then shut)
        const over = (f % 160) < 100;
        if (s0.on !== undefined) s0.on = over && talk(f, 9 + (f % 3), 2 + (f % 2));
        else s0.db = over && talk(f, 10, 3) ? (st.mode === 'am' ? -62 : -75) : -200;
        if (f === 200) st.dial += 5000;                                     // retune (reseed)
        if (f === 260) { st.sigs[0] = { ...(st.sigs[0] as object), c: st.dial } as Sig; }
        if (f === 300) { st.lo += 100; }                                     // a passband change (reseed)
        if (f === 330) st.agc = 12;                                          // an AGC step (the floor drags the baseline)
        if (f === 380) st.agc = -6;
        if (f === 420) st.margin = 4 + Math.floor(rnd() * 17);              // the margin slider
        if (f === 450) st.enabled = false;                                   // auto off …
        if (f === 470) st.enabled = true;                                    // … and on again (reset)
        if (f === 500) st.trueCentre = st.centre + 1200;                     // the bins' real centre differs from the display's
        if (f === 520) st.span = 200000;                                     // zoom out: the excess can go NaN (coarse bins)
        if (f === 560) st.span = 24000;
        if (f === 600 && st.mode === 'usb') st.mode = 'lsb', st.lo = -2700, st.hi = -50;   // mode change (reseed)
        if (f === 640) st.bDial += 1000;                                     // B moves: A's key must not care
        if (f > 650) st.dial += 0.4;                                         // sub-Hz drift: Math.round keeps the key
      } });
  }
}
// a station on the channel at switch-on (the seed must come from the neighbours), and a long over
sq.push({ name: 'seed on a voice', frames: 600, backend: 'vibe', witness: true, ab: false, dt: 100, mode: 'nfm',
  step: (f, st) => { if (f === 0) st.sigs = [{ k: 'fm', c: st.dial, dev: 3000, db: -70 }]; if (f === 400) st.sigs = []; } });
sq.push({ name: 'seed on a voice, no witness', frames: 600, backend: 'vibe', witness: false, ab: false, dt: 100, mode: 'nfm',
  step: (f, st) => { if (f === 0) st.sigs = [{ k: 'fm', c: st.dial, dev: 3000, db: -70 }]; if (f === 400) st.sigs = []; } });
sq.push({ name: 'coarse view only', frames: 400, backend: 'ubersdr', witness: false, ab: false, dt: 100, mode: 'usb',
  step: (f, st) => { if (f === 0) { st.span = 2_000_000; st.sigs = [{ k: 'ssb', c: st.dial, lsb: false, db: -85, on: true }]; } (st.sigs[0] as { on: boolean }).on = talk(f, 30, 12); } });
sq.push({ name: 'fast frames kiwi', frames: 1500, backend: 'kiwi', witness: false, ab: false, dt: 50, mode: 'usb',
  step: (f, st) => {
    if (f === 0) st.sigs = [{ k: 'ssb', c: st.dial + 50, lsb: false, db: -86, on: true }];
    (st.sigs[0] as { on: boolean }).on = (f % 300) < 200 && talk(f, 7, 2);
    if (f % 250 === 125) st.dial += (rnd() - 0.5) * 3000;
  } });

for (const sc of sq) runSquelch(sc);
SW.close();

console.log(`binaural: ${scen.length} scenarios, ${bFrames} frames, ${bCalls} sink calls (source ${callCount[0]}, offset ${callCount[1]}, stereo ${callCount[2]}, dial ${callCount[3]}, ssbHint ${callCount[4]}, ssbHint2 ${callCount[5]}, spread ${callCount[6]}); frames with a reading ${bOk}, an SSB first voice ${bFirst}, a second ${bSecond}, the gate on ${bGateOn}`);
console.log(`squelch : ${sq.length} scenarios, ${sFrames} frames (${sRan} ran), ${sSends} sends (${sOpenSends} open), ${sGateFlips} gate changes; VFO B ${bTicks} ticks, ${bWants} wants (${bOff} held open), ${bSends} sends`);
