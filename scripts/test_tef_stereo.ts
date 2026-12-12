/**
 * test_tef_stereo.ts — the TEF screen's stereo rings, the web's rule (tefUi.ts measureSide / tefStereoLit) in the app
 * (src/utils/tefStereo.ts). Stuart 12-12: "stereo icon missing in the app" (Horizon 104.7, VibeServer TEF, pilot flag dark).
 * Run: node --no-warnings scripts/test_tef_stereo.ts
 */
import { readFileSync } from 'node:fs';
import { stereoMeterInit, stereoMeterFeed, stereoMeterRetune, tefStereoLit, carrierOk, tefScreenStereo } from '../src/utils/tefStereo.ts';
import { parseTefStatus, tefFmdxState } from '../src/utils/tefVibe.ts';

let fails = 0, passes = 0;
const ok = (name: string, cond: boolean, extra = '') => {
  if (cond) passes++; else { fails++; console.log(`FAIL ${name} ${extra}`); }
};
/** feed `db` ~30 times a second for `ms`, from t0; returns the end time */
const run = (m: ReturnType<typeof stereoMeterInit>, db: number, t0: number, ms: number) => {
  let t = t0; for (; t < t0 + ms; t += 33) stereoMeterFeed(m, db, t); return t;
};

// ── Horizon: plainly stereo audio, the pilot flag DARK (the DP-666) → lit, on a real carrier ──
{
  const m = stereoMeterInit();
  let t = run(m, -12, 10_000, 600);
  ok('not before ~1 s of stereo (hysteresis)', !tefStereoLit(m, false, true, t));
  t = run(m, -12, t, 2000);
  ok('stereo audio lights it with the pilot dark', tefStereoLit(m, false, true, t));
  ok('… but never without a carrier', !tefStereoLit(m, false, false, t));
  ok('screen: VibeServer TEF lit', tefScreenStereo({ fm: true, forcedMono: false, vibeTef: true, pilot: false, carrier: true, meter: m, now: t }));
  ok('screen: forced mono = dark', !tefScreenStereo({ fm: true, forcedMono: true, vibeTef: true, pilot: true, carrier: true, meter: m, now: t }));
  ok('screen: off FM = dark', !tefScreenStereo({ fm: false, forcedMono: false, vibeTef: true, pilot: true, carrier: true, meter: m, now: t }));
  stereoMeterRetune(m);
  ok('a retune forgets it', !tefStereoLit(m, false, true, t + 1));
}

// ── mono (L = R): the measure never lights; the pilot alone needs separation once audio is measured ──
{
  const m = stereoMeterInit();
  const t = run(m, -90, 10_000, 4000);
  ok('mono audio, no pilot: dark', !tefStereoLit(m, false, true, t));
  ok('pilot but fully blended (no separation): dark (12-08 "far too early")', !tefStereoLit(m, true, true, t));
  const m2 = stereoMeterInit();
  const t2 = run(m2, -37, 10_000, 4000);
  ok('pilot + some separation: lit', tefStereoLit(m2, true, true, t2) && !m2.audioStereo);
}

// ── no audio measured (silence, an older native build): the pilot's word ──
{
  const m = stereoMeterInit();
  ok('never measured + pilot: lit', tefStereoLit(m, true, true, 50_000));
  ok('never measured, no pilot: dark', !tefStereoLit(m, false, true, 50_000));
  const t = run(m, -200, 10_000, 4000);   // silence says nothing
  ok('silence changes nothing', m.sideAt === 0 && tefStereoLit(m, true, true, t));
}

// ── FM-DX: its own st ──
{
  const m = stereoMeterInit();
  ok('FM-DX: st lights it', tefScreenStereo({ fm: true, forcedMono: false, vibeTef: false, pilot: true, carrier: false, meter: m, now: 1 }));
  ok('FM-DX: no st, dark', !tefScreenStereo({ fm: true, forcedMono: false, vibeTef: false, pilot: false, carrier: true, meter: m, now: 1 }));
  ok('FM-DX: forced mono, dark', !tefScreenStereo({ fm: true, forcedMono: true, vibeTef: false, pilot: true, carrier: true, meter: m, now: 1 }));
}

// ── the carrier: the server's verdict, else level + USN (an older server) ──
{
  ok('carrier: server true', carrierOk(0, 99, true));
  ok('carrier: server false', !carrierOk(60, 2, false));
  ok('carrier: older server, strong + quiet', carrierOk(40, 5, null));
  ok('carrier: older server, noisy', !carrierOk(40, 30, null) && !carrierOk(5, 2, null));
  const st = parseTefStatus({ type: 'tef', freq: 104_700_000, fm: true, level: 55, stereo: false, usn: 3, carrier: true });
  ok('status carries carrier', st.carrier === true && parseTefStatus({}).carrier === null);
  const s = tefFmdxState(st, null, 0, 1);
  ok('FmdxState carries carrier + usn', s.carrier === true && s.usn === 3);
}

// ── wiring ──
{
  const scr = readFileSync(new URL('../src/screens/TunerScreen.tsx', import.meta.url), 'utf8');
  ok('TunerScreen: the deck gets the measured light', /fmStereo=\{fmStereo\}/.test(scr) && /useMeasuredStereo\(\{/.test(scr)
    && !/fmStereo=\{curBand === 'fm' && !!st\?\.stereo/.test(scr));
  const swift = readFileSync(new URL('../ios/VibeSDR/VibePowerModule.swift', import.meta.url), 'utf8');
  const objc = readFileSync(new URL('../ios/VibeSDR/VibePowerModule.m', import.meta.url), 'utf8');
  ok('iOS: setStereoMeter exported, VibeAudioSide supported + fed', /RCT_EXTERN_METHOD\(setStereoMeter:\(BOOL\)on\)/.test(objc)
    && /"VibeAudioSide"\]/.test(swift) && /if sideOn \{ sideFeed\(buf\) \}/.test(swift));
  const mod = readFileSync(new URL('../android/app/src/main/java/com/vibesdr/app/VibeStreamModule.kt', import.meta.url), 'utf8');
  const svc = readFileSync(new URL('../android/app/src/main/java/com/vibesdr/app/VibeStreamService.kt', import.meta.url), 'utf8');
  ok('Android: setStereoMeter + VibeAudioSide', /fun setStereoMeter\(on: Boolean\) \{ VibeAudioAnalyser\.sideOn = on \}/.test(mod)
    && /emitEvent\("VibeAudioSide"\)/.test(svc));
}

console.log(`${passes} passed, ${fails} failed`);
if (fails) process.exit(1);
