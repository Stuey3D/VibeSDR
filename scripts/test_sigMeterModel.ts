/**
 * THE APP'S ONE SIGNAL-METER MODEL (src/constants/sigMeterModel.ts, b101 Stuart 12-05): the bar on the web's S scale on
 * every absolute level, and the squelch line placed — per backend — exactly where the bar's level makes that backend's
 * gate change state; a drag sends exactly the value whose line is drawn there.
 *
 * Run: node --no-warnings scripts/test_sigMeterModel.ts
 */
import {
  sPos, sDb, S_BAR_BOTTOM_DB, S_BAR_TOP_DB, barPos, barValue, meterBackendOf, barMapFor, sqlGateOf, sqlOffOf, sqlIsOn,
  levelPos, sqlPos, sqlFromPos, sqlReadout, sqlClosed, uberSnrGateWire, uberSnrBwDb,
  type MeterBackend, type MeterFrame, type SignalMode,
} from '../src/constants/sigMeterModel.ts';
import { sScaleNorm, sigNorm } from '../src/constants/sigBar.ts';
import { meterPos, VU_SEGMENTS, S9_DB, sMeterText } from '../src/constants/meters.ts';
import { VS_SQL_OFF } from '../src/services/vibeSquelch.ts';

let pass = 0, fail = 0;
const ok = (c: boolean, what: string) => { if (c) pass++; else { fail++; console.log('FAIL', what); } };
const near = (a: number, b: number, eps = 1e-9) => Math.abs(a - b) <= eps;

// ── 1. the level map IS the web's bar (sScaleNorm = main.ts barNormOf), and inverts exactly ──
{
  let same = true, inv = true;
  for (let db = -140; db <= 10; db += 0.25) {
    if (!near(barPos('level', db), Math.max(0, Math.min(1, sScaleNorm(db))))) same = false;
    if (!near(sPos(db), sScaleNorm(db))) same = false;
  }
  ok(same, "barPos('level') ≡ sScaleNorm (the web bar) from −140 to +10");
  for (let x = 0; x <= 1.0000001; x += 0.001) if (!near(sPos(sDb(x)), Math.min(1, x), 1e-9)) inv = false;
  ok(inv, 'sDb is the exact inverse of sPos on [0, 1]');
  for (let db = S_BAR_BOTTOM_DB; db <= S_BAR_TOP_DB; db += 0.5) if (!near(sDb(sPos(db)), db, 1e-9)) inv = false;
  ok(inv, 'sPos ∘ sDb = identity inside the bar');
  ok(near(S_BAR_BOTTOM_DB, -127) && near(S_BAR_TOP_DB, -3), `bar spans −127 … −3 (${S_BAR_BOTTOM_DB} … ${S_BAR_TOP_DB})`);
  // the S-units sit where the printed scale and the web put them: label i at (i + 0.5) / 10
  ok(near(sPos(S9_DB), 4.5 / 10) && near(sPos(S9_DB + 30), 7.5 / 10) && near(sPos(S9_DB + 60), 9.5 / 10), 'S9 at 45 %, +30 at 75 %, +60 at 95 %');
  ok(near(sPos(S9_DB - 6 * 8), 0.5 / 10), 'S1 at 5 %');
  ok(sMeterText(sDb(0.45)) === 'S9' && sMeterText(sDb(0.75)) === 'S9+30', 'the readout names the place on the bar');
  // ★ the old app top (−40 dBFS ≈ S9+33) is no longer full scale
  ok(sPos(-40) < 0.8 && sPos(-40) > 0.75, `−40 (old full scale) now ${sPos(-40).toFixed(3)} of the bar`);
  for (const m of ['snr', 'snrpk'] as const)
    ok(near(barPos(m, 20), sigNorm(20)) && near(barValue(m, barPos(m, 20)), 20), `'${m}' = sigNorm and inverts`);
}

// ── 2. backend → bar map → gate ──
{
  const be = (o: Partial<{ isLocal: boolean; isKiwi: boolean; isOwrx: boolean; icom: boolean }>) =>
    meterBackendOf({ isLocal: false, isKiwi: false, isOwrx: false, icom: false, ...o });
  ok(be({ isLocal: true }) === 'vibe', 'VibeServer / own radio / rtl_tcp / SpyServer → vibe');
  ok(be({ isLocal: true, icom: true }) === 'icom', 'an Icom on a VibeServer → icom');
  ok(be({ isKiwi: true }) === 'kiwi' && be({ isOwrx: true }) === 'owrx' && be({}) === 'ubersdr', 'kiwi / owrx / ubersdr');
  for (const b of ['vibe', 'kiwi', 'owrx', 'icom', 'ubersdr'] as MeterBackend[]) {
    ok(barMapFor(b, 'smeter') === 'level' && barMapFor(b, 'dbfs') === 'level', `${b}: S-meter and dB readouts draw the level bar`);
  }
  ok(barMapFor('vibe', 'snr', true) === 'snrpk' && barMapFor('vibe', 'snr', false) === 'snr', 'vibe SNR: snrpk when sent');
  ok(barMapFor('ubersdr', 'snr') === 'snr', 'ubersdr SNR');
  for (const b of ['kiwi', 'owrx', 'icom'] as MeterBackend[])
    ok(barMapFor(b, 'snr', true) === 'level', `${b}: no SNR feed — never an SNR bar it cannot fill`);
  ok(sqlGateOf('vibe') === 'level' && sqlGateOf('kiwi') === 'level' && sqlGateOf('owrx') === 'level', 'level gates');
  ok(sqlGateOf('ubersdr') === 'snr' && sqlGateOf('icom') === 'none', 'ubersdr SNR gate, icom none');
  ok(sqlOffOf('vibe') === VS_SQL_OFF && !sqlIsOn('vibe', VS_SQL_OFF) && sqlIsOn('vibe', -115), 'vibe off = VS_SQL_OFF; −115 is ON');
  ok(!sqlIsOn('kiwi', -130) && sqlIsOn('kiwi', -129) && !sqlIsOn('owrx', -150) && !sqlIsOn('ubersdr', -999), 'off sentinels');
}

// ── 3. ★★★ THE INVARIANT: the line sits where the bar's level makes the gate change state, per backend ──
//    For a frame and a threshold: sweep the level; wherever the gate's verdict flips, the fill must cross the line there.
{
  interface Case { b: MeterBackend; mode: SignalMode; pk?: boolean; vg: number; floor: number; thr: number }
  const cases: Case[] = [
    { b: 'vibe', mode: 'smeter', vg: 0, floor: -100, thr: -95 },
    { b: 'vibe', mode: 'smeter', vg: -33 + 3, floor: -100, thr: -80 },     // an RSP: cal −33, trim +3
    { b: 'vibe', mode: 'dbfs', vg: 1.4, floor: -110, thr: -118 },          // Airspy HF+ airband, a threshold below −100
    { b: 'vibe', mode: 'snr', pk: true, vg: 5, floor: -104, thr: -90 },    // level gate on the display-SNR bar
    { b: 'vibe', mode: 'snr', pk: false, vg: 0, floor: -98, thr: -85 },
    { b: 'kiwi', mode: 'smeter', vg: 0, floor: NaN, thr: -100 },
    { b: 'kiwi', mode: 'smeter', vg: -10, floor: NaN, thr: -90 },
    { b: 'owrx', mode: 'smeter', vg: 0, floor: NaN, thr: -105 },
    { b: 'ubersdr', mode: 'snr', vg: 0, floor: -110, thr: 12 },
    { b: 'ubersdr', mode: 'smeter', vg: 0, floor: -110, thr: 12 },          // SNR gate on the level bar
    { b: 'ubersdr', mode: 'dbfs', vg: -6, floor: -95, thr: 20 },
  ];
  for (const c of cases) {
    const gate = sqlGateOf(c.b);
    const fr: MeterFrame = { map: barMapFor(c.b, c.mode, c.pk), vg: c.vg, floor: c.floor };
    const line = sqlPos(gate, fr, c.thr);
    let flips = 0, worst = 0;
    let prevClosed: boolean | null = null;
    for (let lvl = -140; lvl <= -5; lvl += 0.05) {
      const snr = Number.isFinite(c.floor) ? lvl - c.floor : NaN;        // floor = level − SNR
      const reading = gate === 'snr' ? snr : lvl;
      const closed = sqlClosed(c.b, c.thr, reading);
      if (prevClosed !== null && closed !== prevClosed) {
        flips++;
        worst = Math.max(worst, Math.abs(levelPos(fr, lvl, snr) - line));
      }
      prevClosed = closed;
    }
    const tag = `${c.b}/${c.mode}${c.pk ? '/pk' : ''} vg ${c.vg} thr ${c.thr}`;
    ok(line >= 0 && line <= 1, `${tag}: line on the bar (${line.toFixed(3)})`);
    ok(flips === 1, `${tag}: the gate changes state once along the sweep (${flips})`);
    ok(worst < 0.004, `${tag}: the fill meets the line where the gate opens (Δ ${worst.toFixed(4)} of the bar)`);
    // the drag: put the finger on the line → the exact threshold back
    const back = sqlFromPos(gate, fr, line);
    ok(back != null && near(back, c.thr, 1e-6), `${tag}: drag to the line sends the threshold (${back})`);
    // and any position round-trips
    let rt = true;
    for (let x = 0.02; x <= 0.98; x += 0.02) {
      const t = sqlFromPos(gate, fr, x);
      const p = t == null ? NaN : sqlPos(gate, fr, t);
      // the SNR curve is flat below 5 dB / above 55 dB; inside it every position is exact
      if (!(Math.abs(p - x) < 1e-9)) rt = false;
    }
    ok(rt, `${tag}: every drag position → value → the same line`);
    // the readout's ring/hand stands where the readout reads at the gate
    const snrReadout = c.mode === 'snr';
    const rv = sqlReadout(gate, fr, snrReadout, c.thr);
    const atGateReading = gate === 'level'
      ? (snrReadout ? c.thr - c.floor : c.thr + c.vg)
      : (snrReadout ? c.thr : c.thr + c.floor + c.vg);
    ok(near(rv, atGateReading, 1e-9), `${tag}: the readout's threshold = the readout at the gate (${rv})`);
  }
}

// ── 4. VibeServer: what goes out is RAW dBFS — never the calibrated or trimmed figure ──
{
  const fr: MeterFrame = { map: 'level', vg: -30 + 2, floor: NaN };   // cal −30, trim +2
  // the user drags to S9 on the bar (calibrated −73) → raw −73 − (−28) = −45 dBFS goes to setSquelchVfo
  const sent = sqlFromPos('level', fr, sPos(S9_DB))!;
  ok(near(sent, -45, 1e-9), `drag to S9 sends raw −45 dBFS (${sent})`);
  // and the line is drawn back at S9
  ok(near(sqlPos('level', fr, sent), sPos(S9_DB)), 'and its line is drawn at S9');
  // a trim/cal change moves the line WITH the level, never the gate
  const fr2: MeterFrame = { ...fr, vg: fr.vg + 10 };
  ok(near(levelPos(fr2, -45, 0) - sqlPos('level', fr2, sent), 0), 'trim/cal move fill and line together');
  // the bottom of the bar is a real (low) threshold, not off
  const bottom = sqlFromPos('level', { map: 'level', vg: 0, floor: NaN }, 0)!;
  ok(near(bottom, -127) && sqlIsOn('vibe', bottom), 'the bottom of the bar is −127, a threshold (OFF is the drag off the left)');
}

// ── 5. no floor yet → a cross-quantity gate cannot be placed or set (never a jump somewhere arbitrary) ──
{
  ok(sqlPos('snr', { map: 'level', vg: 0, floor: -1000 }, 10) === -1, 'SNR gate on level bar, no floor → no line');
  ok(sqlFromPos('snr', { map: 'level', vg: 0, floor: NaN }, 0.5) === null, '… and no drag');
  ok(sqlPos('level', { map: 'snrpk', vg: 0, floor: NaN }, -90) === -1, 'level gate on SNR bar, no floor → no line');
  ok(sqlPos('none', { map: 'level', vg: 0, floor: -100 }, -90) === -1 && sqlFromPos('none', { map: 'level', vg: 0, floor: -100 }, 0.5) === null, 'Icom: no line, no drag');
  ok(sqlPos('level', { map: 'dbf', vg: 0, floor: -100 }, -90) === -1, 'FM-DX bar: no squelch line');
}

// ── 6. UberSDR's wire figure: the inverse of the meter's own conversion ──
{
  // the meter: snr = raw − 10·log10(width). A threshold T on the bar opens where raw = T + 10·log10(width).
  for (const [lo, hi] of [[-2700, -300], [-5000, 5000], [300, 800], [-50, 50]]) {
    const T = 12;
    const wire = uberSnrGateWire(T, lo, hi);
    const rawAtLine = T + uberSnrBwDb(lo, hi);
    ok(Math.abs(wire - rawAtLine) <= 0.05, `UberSDR ${hi - lo} Hz: wire ${wire} = T + 10·log10(width)`);
  }
  ok(uberSnrGateWire(-999, -2700, -300) === -999, 'off stays −999');
  ok(near(uberSnrBwDb(0, 1000), 30), 'a 1 kHz filter = the old fixed +30');
  ok(Math.abs(uberSnrGateWire(10, -5000, 5000) - 50) < 1e-9, 'AM 10 kHz: +40 (was +30 — the gate opened 10 dB below the line)');
}

// ── 7. the LED / analogue meters' own chain agrees with the bar's S scale ──
{
  ok(near(meterPos('smeter', -73) / VU_SEGMENTS, sPos(-73)), 'LED/analogue S-meter position = the bar position');
}

console.log(`test_sigMeterModel: ${pass} passed, ${fail} failed`);
if (fail) process.exit(1);
