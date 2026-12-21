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
 *   7. ★★★ THE CONTENT'S CHANNEL COUNT (web/client/src/contentCh.ts): a VibeServer's Opus is ALWAYS stereo, so the stage
 *      reads the content — a duplicated mono (through real libopus when ffmpeg is here) is 1, stereo is 2 at once,
 *      silence holds — and on mono content the stage leans (the 12-04 fault: it never did, in any mode);
 *   6. ★★ BINAURAL TUNING (web/client/src/binauralTuning.ts) on SYNTHETIC spectrum frames: the pan law is binaural.h's
 *      (dead zone, smoothstep, SSB's knee), the panner keeps the near ear and drops the far one by up to 10 dB, and the
 *      lean's SIGN and DEAD ZONE for AM (carrier vs dial), CW (note vs passband centre) and SSB (the waterfall cue).
 * ★ SILENT: no audio, no network.
 */
import { parseBinaural, binauralRows, binauralWant, layerSet, binauralMsg, tuneStage } from '../web/client/src/binauralModes.ts';
import { panFor, panForSsb, pannerFor, WebBinauralTuning, XFADE_TAU_SEC } from '../web/client/src/binauralTuning.ts';
import { binauralFold } from '../src/services/binauralModes.ts';
import { contentChannels, newContentChState } from '../web/client/src/contentCh.ts';
import { execFileSync } from 'node:child_process';
import { mkdtempSync, readFileSync, rmSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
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

console.log('7. the content\'s channel count (the Opus wrapper is always stereo)');
{
  const frame = (f: (i: number) => [number, number]) => { const p = new Int16Array(1920); for (let i = 0; i < 960; i++) { const [l, r] = f(i); p[2 * i] = l; p[2 * i + 1] = r; } return p; };
  const tone = (i: number) => Math.round(8000 * Math.sin(2 * Math.PI * 700 * i / 48000));
  const st = newContentChState();
  const mono = frame((i) => [tone(i), tone(i)]);
  let first1 = -1;
  for (let k = 0; k < 40; k++) if (contentChannels(mono, 2, st) === 1 && first1 < 0) first1 = k;
  ok(first1 === 24, `duplicated mono in a stereo wrapper → 1 after 0.5 s (frame ${first1 + 1})`);
  ok(contentChannels(frame(() => [0, 0]), 2, st) === 1, 'silence holds it');
  const stereo = frame((i) => [tone(i), Math.round(0.7 * tone(i + 17))]);
  ok(contentChannels(stereo, 2, st) === 2, 'a stereo frame → 2 at once');
  ok(contentChannels(new Int16Array(960), 1, newContentChState()) === 1, 'a mono wrapper → 1 at once');
  // ★ the Worker gets it by toString(): it must stand alone
  const inj = new Function(`return (${contentChannels.toString()});`)() as typeof contentChannels;
  const s2 = newContentChState(); let c = 2; for (let k = 0; k < 30; k++) c = inj(mono, 2, s2);
  ok(c === 1, 'the injected copy (the Worker\'s) works alone');
  // ★ real libopus, encoded as the server does (stereo, application audio, complexity 6) — when ffmpeg is here
  let ff = false; try { execFileSync('ffmpeg', ['-version'], { stdio: 'ignore' }); ff = true; } catch { /* not here */ }
  if (ff) {
    const dir = mkdtempSync(join(tmpdir(), 'cch-'));
    try {
      const run = (src: string, ac: string[], br: string) => {
        const o = join(dir, 'o.ogg'), d = join(dir, 'd.raw');
        execFileSync('ffmpeg', ['-hide_banner', '-loglevel', 'error', '-y', '-f', 'lavfi', '-i', src, ...ac, '-c:a', 'libopus', '-application', 'audio', '-compression_level', '6', '-b:a', br, o]);
        execFileSync('ffmpeg', ['-hide_banner', '-loglevel', 'error', '-y', '-i', o, '-ac', '2', '-f', 's16le', '-ar', '48000', d]);
        const b = readFileSync(d), a = new Int16Array(b.buffer, b.byteOffset, b.length >> 1);
        const s = newContentChState(); let last = 0, flips = 0;
        for (let k = 0; (k + 2) * 1920 <= a.length; k++)   // ★ not the last: the encoder's end-of-stream flush (a live stream has none)
          { const v = contentChannels(a.subarray(k * 1920, (k + 1) * 1920), 2, s); if (k > 30 && v !== last) flips++; last = v; }
        return { last, flips };
      };
      const voice = 'anoisesrc=d=4:c=pink:r=48000:a=0.3,highpass=f=300,lowpass=f=2800';
      for (const br of ['24k', '48k', '96k']) {
        const r = run(voice, ['-ac', '2'], br);
        ok(r.last === 1 && r.flips === 0, `libopus ${br}: a mono voice duplicated to stereo reads 1, steadily`);
      }
      const st2 = run('anoisesrc=d=4:c=pink:r=48000:a=0.3[a];anoisesrc=d=4:c=white:r=48000:a=0.3:seed=7[b];[a][b]amerge=inputs=2', [], '96k');
      ok(st2.last === 2 && st2.flips === 0, 'libopus: real stereo reads 2, steadily');
    } finally { rmSync(dir, { recursive: true, force: true }); }
  } else console.log('  (no ffmpeg: the libopus half skipped)');
  // ★★★ and on that content the stage LEANS (it stood down on every frame before)
  const sMono = tuneStage({ frameCh: 1, abMixing: false, serverBinaural: false, iq: false, onSignal: false });
  ok(sMono.lean && sMono.stereo === 0, 'mono content: the stage leans');
}

{
  // ★★★ REGRESSION (Stuart 12-04, local48, RX888 zoomed out: Binaural AM only took over after a ZOOM). Tune onto the
  // carrier at a WIDE view and hold still, no zoom: the hand-over must come within ~0.5 s.
  const wide = (bw: number, mode = 'sam', dialOffBin = 0.3) => {
    const n = 1024, bh = bw / n, ctr = DIAL - dialOffBin * bh;   // the dial 0.3 bin from a bin centre: the reading quantised
    const t = new WebBinauralTuning();
    const fr = (dial: number) => {
      const b = new Float32Array(n);
      for (let k = 0; k < n; k++) { const f = ctr + (k - n / 2) * bh; b[k] = Math.abs(f - DIAL) < bh / 2 ? -40 : -100; }
      return { b, g: { centerHz: ctr, bwHz: bw, tuneHz: dial, lo: -4500, hi: 4500 } };
    };
    let now = 1000;
    for (let i = 0; i < 8; i++) { const f = fr(DIAL - 5000 + i * 600); t.onFrame(f.b, f.g, mode, now); now += 100; }   // tuning in
    const before = t.onSignal;
    const t0 = now; let at = NaN;
    for (let i = 0; i < 30; i++) { const f = fr(DIAL); t.onFrame(f.b, f.g, mode, now); if (t.onSignal && Number.isNaN(at)) at = now - t0; now += 50; }
    return { before, at };
  };
  for (const [bw, what] of [[24_000, 'zoomed in (23 Hz bins)'], [300_000, '293 Hz bins'], [1_200_000, '1.2 kHz bins'],
                            [30_000_000, 'the whole RX888 span (29 kHz bins: no carrier readable)']] as const) {
    const r = wide(bw);
    ok(!r.before && r.at <= 550, `hold still on the carrier, ${what}: hands over to Binaural AM in ${r.at} ms (≤ ~0.5 s), no zoom needed`);
  }
  {
    // ★★★ REGRESSION (Stuart 12-04: "zoom out and binaural am collapses"): locked zoomed in, then zoomed out step by step
    // to the whole RX888 span with the dial still — real frames, the view centred elsewhere each step — never hands back
    const t = new WebBinauralTuning();
    let now = 1000, drops = 0;
    // zoomed out the sidebands fill the carrier's few bins: it no longer stands 10 dB clear — no reading for seconds
    const at = (bw: number, dial: number, shift: number, side = bw > 24_000 ? -48 : -70) => {
      const n = 1024, bh = bw / n, ctr = DIAL + shift * bh;
      const b = new Float32Array(n);
      for (let k = 0; k < n; k++) { const f = ctr + (k - n / 2) * bh; b[k] = Math.abs(f - DIAL) < bh / 2 ? -40 : (Math.abs(f - DIAL) < 4500 ? side : -100); }
      t.onFrame(b, { centerHz: ctr, bwHz: bw, tuneHz: dial, lo: -4500, hi: 4500 }, 'sam', now); now += 50;
      return t.onSignal;
    };
    for (let i = 0; i < 10; i++) at(24_000, DIAL, 0.37);
    ok(t.onSignal, 'zoom-out test: locked on the carrier, zoomed in');
    for (const bw of [48_000, 96_000, 192_000, 384_000, 768_000, 1_536_000, 3_072_000, 6_144_000, 12_288_000, 30_000_000])
      for (let i = 0; i < 40; i++) if (!at(bw, DIAL, 0.13 + 0.07 * (i % 10))) drops++;
    ok(drops === 0, 'zoomed out step by step to the full RX888 span (30 MHz), panning as it goes: stays in Binaural AM throughout');
    at(30_000_000, DIAL + 5000, 0.5);
    ok(!t.onSignal, '…a real retune (5 kHz) hands back');
  }
  const ecss = wide(300_000, 'ecssu');
  ok(ecss.at <= 550, `ECSS (an AM-family mode the server offers Binaural AM in): hands over too (${ecss.at} ms)`);
}
// ★★★ 12-21 THE ESTIMATOR'S ANSWER (ssbProbe.ts — the app's own, as WebAssembly): small offsets now lean, the cue can't
{
  const run = (fineAt: (i: number) => number, tuneAt: (i: number) => number = () => DIAL, frames = 20) => {
    const t = new WebBinauralTuning(); let l = 0;
    for (let i = 0; i < frames; i++) {
      const tune = tuneAt(i);
      l = t.onFrame(voice(DIAL + 120, true), { centerHz: DIAL, bwHz: BW, tuneHz: tune, lo: -2800, hi: -100 }, 'lsb', 1000 + i * 100, fineAt(i));
    }
    return l;
  };
  ok(run(() => 150) > 0 && run(() => -150) < 0, `SSB fine: 150 Hz off leans the right way (${run(() => 150).toFixed(2)}) — the cue alone centred 120 Hz`);
  ok(run(() => 70) === 0, 'SSB fine: an ESTIMATE of 70 Hz does not START a lean (native kSsbEnterHz 90)');
  ok(run((i) => (i < 10 ? 150 : 70)) > 0, 'SSB fine: …but once leaning, 70 Hz keeps it (centres only inside the dead zone)');
  ok(run((i) => (i < 10 ? 150 : 10)) === 0, 'SSB fine: on tune (10 Hz) → centred');
  ok(run((i) => (i < 5 ? NaN : 70), (i) => DIAL + (i === 6 ? 5 : 0)) > 0, 'SSB fine: a turned dial makes a 70 Hz answer lean at once (firm)');
}
console.log(`\n${pass} passed, ${fail} failed`);
process.exit(fail ? 1 : 0);
