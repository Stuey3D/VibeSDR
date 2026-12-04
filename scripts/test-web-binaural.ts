/**
 * test-web-binaural.ts — ★★ b101 BINAURAL AM / BINAURAL I/Q on the web page (web/client/src/binauralModes.ts).
 *   Run: node --no-warnings scripts/test-web-binaural.ts
 * Proves:
 *   1. hwinfo's `binaural` is read defensively: absent / not an object = undefined (an older server: no rows); odd list
 *      entries are dropped; the state is true only when the server said true;
 *   2. a row is drawn only in a mode its list names — none from an older server, no AM row where amModes is EMPTY (a
 *      shared dial), case-insensitive;
 *   3. the listener's choice is restated only where the server can do it (its list not empty); both may be on;
 *   4. ★★★ LAYERS: a press touches its own switch only; the stage per frame — 2 VFOs → VFO A/B's mix, tuning → the lean
 *      (the server's pair folded), on the signal → Binaural AM / I/Q's image, a stereo mode keeps its image; the gate on
 *      synthetic AM frames (tuning in, locked, a fading carrier without flapping); the crossfade with no discontinuity;
 *   5. the wire message is {"type":"binaural","am":…,"iq":…};
 *   6. ★★ BINAURAL TUNING (web/client/src/binauralTuning.ts) on SYNTHETIC spectrum frames: the pan law is binaural.h's
 *      (dead zone, smoothstep, SSB's knee), the panner keeps the near ear and drops the far one by up to 10 dB, and the
 *      lean's SIGN and DEAD ZONE for AM (carrier vs dial), CW (note vs passband centre) and SSB (the waterfall cue).
 * ★ SILENT: no audio, no network.
 */
import { parseBinaural, binauralRows, binauralWant, layerSet, binauralMsg, tuneStage } from '../web/client/src/binauralModes.ts';
import { panFor, panForSsb, pannerFor, WebBinauralTuning, XFADE_TAU_SEC } from '../web/client/src/binauralTuning.ts';
import { binauralFold } from '../src/services/binauralModes.ts';
const binauralFoldLevel = binauralFold(true);

let pass = 0, fail = 0;
const ok = (c: boolean, what: string) => { (c ? pass++ : fail++); console.log(`  ${c ? 'ok  ' : 'FAIL'} ${what}`); };
const eq = (a: unknown, b: unknown) => JSON.stringify(a) === JSON.stringify(b);

console.log('1. parse');
ok(parseBinaural(undefined) === undefined, 'absent = undefined');
ok(parseBinaural(null) === undefined && parseBinaural([]) === undefined && parseBinaural('x') === undefined, 'not an object = undefined');
const full = parseBinaural({ amModes: ['am', 'SAM', 3, ''], iqModes: ['usb', 'lsb', 'cwu'], am: true, iq: 1 });
ok(eq(full, { amModes: ['am', 'sam'], iqModes: ['usb', 'lsb', 'cwu'], am: true, iq: false }), 'lists cleaned, lower-cased; iq:1 is not true');
ok(eq(parseBinaural({}), { amModes: [], iqModes: [], am: false, iq: false }), 'empty object = nothing offered, off');

console.log('2. rows');
ok(eq(binauralRows(undefined, 'am'), { am: false, iq: false }), 'older server: no rows');
ok(eq(binauralRows(full, 'am'), { am: true, iq: false }), 'AM: the AM row only');
ok(eq(binauralRows(full, 'USB'), { am: false, iq: true }), 'USB (any case): the I/Q row only');
ok(eq(binauralRows(full, 'wfm'), { am: false, iq: false }), 'WFM: neither');
const shared = parseBinaural({ amModes: [], iqModes: ['am', 'usb'], am: false, iq: false });
ok(eq(binauralRows(shared, 'am'), { am: false, iq: true }), 'shared dial (amModes empty): no AM row, I/Q where listed');

console.log('3. restate');
ok(eq(binauralWant({}, full), { am: true, iq: false }), 'nothing saved: the server\'s state');
ok(eq(binauralWant({ am: false, iq: true }, full), { am: false, iq: true }), 'saved I/Q wins over the server');
ok(eq(binauralWant({ am: true, iq: false }, shared), { am: false, iq: false }), 'saved AM where AM is impossible: off');
ok(eq(binauralWant({ am: true, iq: true }, full), { am: true, iq: true }), 'both saved: both (they apply in different modes)');
ok(eq(binauralWant({ am: true }, undefined), { am: false, iq: false }), 'older server: nothing to restate');

console.log('4. LAYERS, NOT RIVALS');
const none = { am: false, iq: false, ab: false, tune: false };
const allOn = { am: true, iq: true, ab: true, tune: true };
for (const k of ['am', 'iq', 'ab', 'tune'] as const) {
  ok(eq(layerSet(allOn, k, true), allOn) && eq(layerSet(none, k, true), { ...none, [k]: true }), `${k} on: nothing else switched off`);
  ok(eq(layerSet(allOn, k, false), { ...allOn, [k]: false }), `${k} off: nothing else changes`);
}
const st = (o: Partial<Parameters<typeof tuneStage>[0]>) =>
  tuneStage({ frameCh: 2, abMixing: false, serverBinaural: true, iq: false, onSignal: false, ...o });
ok(eq(st({ abMixing: true, onSignal: true }), { stereo: 1, lean: false, fold: 1 }), '2 VFOs on screen → VFO A/B STEREO\'s mix, no lean');
ok(eq(st({}), { stereo: 0, lean: true, fold: 1 }), 'tuning, Binaural AM → the pair folded and leaned (Binaural Tuning)');
ok(eq(st({ iq: true }), { stereo: 0, lean: true, fold: Math.SQRT2 }), 'tuning, Binaural I/Q → folded at √2 (90° apart)');
ok(eq(st({ onSignal: true }), { stereo: 1, lean: false, fold: 1 }), 'on the signal → Binaural AM\'s image');
ok(eq(st({ onSignal: true, iq: true }).stereo, 1), 'on the signal → Binaural I/Q\'s image');
ok(eq(st({ frameCh: 1, serverBinaural: false, onSignal: true }), { stereo: 0, lean: true, fold: 1 }),
   'Binaural AM off: mono, Binaural Tuning as now (centres on the signal by its own dead zone)');
ok(eq(st({ serverBinaural: false }), { stereo: 1, lean: false, fold: 1 }), 'a stereo MODE (WFM / AM stereo): its own image, never folded');
console.log('5. wire');
ok(eq(binauralMsg(true, false), { type: 'binaural', am: true, iq: false }), '{"type":"binaural","am":true,"iq":false}');

console.log('6. Binaural Tuning');
ok(panFor(10, 15, 300) === 0 && panFor(-15, 15, 300) === 0, 'pan law: nothing inside the dead zone');
ok(panFor(300, 15, 300) === 1 && panFor(-1000, 15, 300) === -1, 'pan law: full at full scale, signed');
ok(Math.abs(panFor(157.5, 15, 300) - 0.5) < 1e-9, 'pan law: half way = 0.5 (smoothstep)');
ok(Math.abs(panForSsb(200, 50, 1000) - 0.3) < 0.01 && Math.abs(panForSsb(1000, 50, 1000) - 1) < 1e-9 && panForSsb(40, 50, 1000) === 0,
   "SSB curve: 30 % at the knee (200 Hz), full at 1 kHz, nothing inside ±50 Hz");
{
  const c = pannerFor(0), f = pannerFor(1), h = pannerFor(-1);
  // a StereoPannerNode on mono: L = cos θ, R = sin θ, θ = (pan + 1)·π/4 — then the make-up gain
  const ears = (p: { pan: number; makeup: number }) => { const th = (p.pan + 1) * Math.PI / 4; return [Math.cos(th) * p.makeup, Math.sin(th) * p.makeup]; };
  const [cl, cr] = ears(c), [fl, fr] = ears(f), [hl, hr] = ears(h);
  ok(c.pan === 0 && Math.abs(cl - 1) < 1e-9 && Math.abs(cr - 1) < 1e-9, 'centred: both ears untouched');
  ok(Math.abs(fr - 1) < 1e-9 && Math.abs(20 * Math.log10(fl) + 10) < 1e-6, 'full right: right ear kept, left 10 dB down');
  ok(Math.abs(hl - 1) < 1e-9 && Math.abs(20 * Math.log10(hr) + 10) < 1e-6, 'full left: the mirror');
}
// Synthetic frames: 1024 bins over 24 kHz (23.4 Hz a bin) centred on the dial, a −100 dB floor.
const N = 1024, BW = 24000, DIAL = 7_100_000, binHz = BW / N;
const frame = (paint: (f: number) => number) => {
  const b = new Float32Array(N);
  for (let k = 0; k < N; k++) b[k] = paint(DIAL + (k - N / 2) * binHz);
  return b;
};
const tone = (at: number) => frame((f) => (Math.abs(f - at) < binHz / 2 ? -40 : -100));
const lean = (mode: string, lo: number, hi: number, mk: () => Float32Array, frames = 1) => {
  const t = new WebBinauralTuning();
  let l = 0;
  for (let i = 0; i < frames; i++) l = t.onFrame(mk(), { centerHz: DIAL, bwHz: BW, tuneHz: DIAL, lo, hi }, mode, 1000 + i * 100);
  return l;
};
const am = (off: number) => lean('am', -5000, 5000, () => tone(DIAL + off));
ok(am(500) > 0.2 && am(-500) < -0.2, `AM: carrier 500 Hz above → right (${am(500).toFixed(2)}), below → left (${am(-500).toFixed(2)})`);
ok(am(0) === 0, 'AM: carrier on the dial → centred (dead zone)');
ok(am(2000) === 1, 'AM: 2 kHz off → full lean');
const cw = (off: number) => lean('cwu', -250, 250, () => tone(DIAL + off));
ok(cw(150) > 0.3 && cw(-150) < -0.3, `CW: note 150 Hz above the passband centre → right (${cw(150).toFixed(2)}), below → left`);
ok(cw(0) === 0, 'CW: note on the passband centre → centred');
ok(lean('cwu', 300, 900, () => tone(DIAL + 600)) === 0 && lean('cwu', 300, 900, () => tone(DIAL + 800)) > 0,
   'CW: the reference is the passband centre, not the dial (a 300-900 Hz passband)');
// SSB: a voice from its carrier + 180 Hz to + 2700 Hz (USB; mirrored LSB), its low audio loudest, averaged over 2 s.
const voice = (carrier: number, lsb: boolean) => frame((f) => {
  const a = lsb ? carrier - f : f - carrier;
  return a >= 180 && a <= 2700 ? (a < 780 ? -80 : -85) : -100;
});
const ssb = (mode: string, lo: number, hi: number, off: number) =>
  lean(mode, lo, hi, () => voice(DIAL + off, mode === 'lsb'), 20);
ok(ssb('usb', 100, 2800, 600) > 0.2 && ssb('usb', 100, 2800, -600) < -0.2,
   `USB: voice 600 Hz above → right (${ssb('usb', 100, 2800, 600).toFixed(2)}), below → left (${ssb('usb', 100, 2800, -600).toFixed(2)})`);
ok(ssb('usb', 100, 2800, 0) === 0 && ssb('usb', 100, 2800, 120) === 0, 'USB: on tune and 120 Hz off (inside the cue\'s error) → centred');
ok(ssb('lsb', -2800, -100, 600) > 0.2 && ssb('lsb', -2800, -100, -600) < -0.2, 'LSB: the same sign (signal above the dial → right)');
ok(ssb('lsb', -2800, -100, 0) === 0, 'LSB: on tune → centred');

console.log('7. LAYERS: the gate and the crossfade');
{
  // the gate on synthetic AM frames: tuning in from 600 Hz, then on the carrier, then a FADING carrier
  const t = new WebBinauralTuning();
  let now = 1000, flips = 0, prev = false;
  const go = (carrierOff: number, dial = DIAL, present = true) => {
    t.onFrame(present ? frame((f) => (Math.abs(f - (dial + carrierOff)) < binHz / 2 ? -40 : -100)) : frame(() => -100),
              { centerHz: DIAL, bwHz: BW, tuneHz: dial, lo: -5000, hi: 5000 }, 'am', now);
    now += 100; return t.onSignal;
  };
  for (let i = 0; i < 6; i++) go(600 - i * 100, DIAL - 600 + i * 100);
  ok(!t.onSignal, 'gate: tuning in → Binaural Tuning keeps the ears');
  for (let i = 0; i < 5; i++) go(0);
  ok(t.onSignal, 'gate: on the carrier → hands over to Binaural AM');
  prev = t.onSignal;
  for (let i = 0; i < 60; i++) { const v = go(0, DIAL, i % 12 < 7); if (v !== prev) flips++; prev = v; }
  ok(flips === 0 && t.onSignal, 'gate: a fading carrier (0.5 s dropouts) → no flapping');
  go(400, DIAL - 400);
  ok(!t.onSignal, 'gate: the dial turned 400 Hz off → back to Binaural Tuning at once');
}
{
  // the crossfade, as audio.ts runs it: foldG = 1 − w, stereoG = w, w gliding by setTargetAtTime (tau = XFADE_TAU_SEC);
  // an I/Q pair at 600 Hz, folded at √2 → no sample-to-sample step beyond the tone's own, the level within 1 dB
  const fs = 48000, tau = XFADE_TAU_SEC, a = 0.3, f0 = 600;
  let w = 0, maxStep = 0, last = NaN, lo = 1e9, hi = -1e9, acc = 0, n = 0;
  for (let i = 0; i < fs * 0.6; i++) {
    const tgt = i >= fs * 0.1 ? 1 : 0;
    w += (tgt - w) * (1 - Math.exp(-1 / (fs * tau)));
    const ph = 2 * Math.PI * f0 * i / fs, I = a * Math.cos(ph), Q = a * Math.sin(ph);
    const m = 0.5 * (I + Q) * binauralFoldLevel;
    const L = (1 - w) * m + w * I;
    if (Number.isFinite(last)) maxStep = Math.max(maxStep, Math.abs(L - last));
    last = L; acc += L * L; n++;
    if (n === 480) { const db = 20 * Math.log10(Math.sqrt(acc / n) / (a / Math.SQRT2)); lo = Math.min(lo, db); hi = Math.max(hi, db); acc = 0; n = 0; }
  }
  const tone0 = a * 2 * Math.PI * f0 / fs;
  ok(tau * 3 >= 0.15 && tau * 3 <= 0.3, `crossfade settles in ${(tau * 3 * 1000).toFixed(0)} ms (150–300)`);
  ok(maxStep <= tone0 * 1.01, `crossfade: no discontinuity (largest step ${maxStep.toFixed(4)} vs the tone's ${tone0.toFixed(4)})`);
  ok(lo > -1 && hi < 1, `crossfade: no level jump (${lo.toFixed(2)} … ${hi.toFixed(2)} dB)`);
}

console.log(`\n${pass} passed, ${fail} failed`);
process.exit(fail ? 1 : 0);
