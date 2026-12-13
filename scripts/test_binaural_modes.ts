/**
 * test_binaural_modes.ts — src/services/binauralModes.ts: the b101 BINAURAL AM / BINAURAL I/Q rows (shown only where
 * hwinfo `binaural` lists the mode), the layers (lrTakeOver, lrLayer, OnSignalGate) and the once-a-connection restate;
 * plus the wiring in AudioSheet / SDRScreen / VibeServerWsClient and the BINAURAL → BINAURAL TUNING rename.
 *   Run: node --no-warnings --max-old-space-size=512 scripts/test_binaural_modes.ts
 * ★ SILENT: no audio, no network.
 */
import { readFileSync } from 'node:fs';
import { BINAURAL_AM_HELP, BINAURAL_IQ_HELP, BINAURAL_XFADE_SEC, binauralAmShown, binauralFold, binauralIqShown, binauralMessage,
         binauralRestate, binauralServerIq, binauralServerLive, lrLayer, lrTakeOver, OnSignalGate, parseBinauralCaps, sigFamily,
         type LrUse } from '../src/services/binauralModes.ts';
import { binauralStereoHint } from '../src/services/binauralOffset.ts';

let pass = 0, fail = 0;
const ok = (c: boolean, what: string) => { (c ? pass++ : fail++); console.log(`  ${c ? 'ok  ' : 'FAIL'} ${what}`); };
const same = (a: unknown, b: unknown) => JSON.stringify(a) === JSON.stringify(b);

console.log('── hwinfo `binaural` ──');
ok(parseBinauralCaps(undefined) === null && parseBinauralCaps(null) === null && parseBinauralCaps([]) === null
   && parseBinauralCaps('x') === null, 'absent / not an object (an older server, any other backend) → null: neither row');
const caps = parseBinauralCaps({ amModes: ['AM', 'sam', 7, '<x>'], iqModes: ['usb', 'lsb', 'cwu', 'cwl'], am: true, iq: 'yes' })!;
ok(same(caps.amModes, ['am', 'sam']) && same(caps.iqModes, ['usb', 'lsb', 'cwu', 'cwl']), 'lists cleaned and lower-cased');
ok(caps.am === true && caps.iq === false, 'am / iq only when literally true');
const bare = parseBinauralCaps({})!;
ok(!!bare && bare.amModes.length === 0 && bare.iqModes.length === 0 && !bare.am && !bare.iq, 'an empty object → no modes, both off');

console.log('── which rows are drawn ──');
ok(binauralAmShown(caps, 'AM') && binauralAmShown(caps, 'sam') && !binauralAmShown(caps, 'usb'), 'BINAURAL AM: only in a listed mode');
ok(binauralIqShown(caps, 'usb') && binauralIqShown(caps, 'cwl') && !binauralIqShown(caps, 'am'), 'BINAURAL I/Q: only in a listed mode');
ok(!binauralAmShown(caps, 'wfm') && !binauralIqShown(caps, 'wfm') && !binauralAmShown(caps, 'amst') && !binauralIqShown(caps, 'amst'),
   'WFM / AM stereo (modes of their own) not listed → no binaural row');
const shared = parseBinauralCaps({ amModes: [], iqModes: ['usb'], am: false, iq: false })!;
ok(!binauralAmShown(shared, 'am') && binauralIqShown(shared, 'usb'), 'empty amModes (a shared dial) → no BINAURAL AM row; I/Q unaffected');
ok(!binauralAmShown(null, 'am') && !binauralIqShown(undefined, 'usb'), 'no caps → neither row');

console.log('── the server is binaural in this mode ──');
ok(binauralServerLive(caps, 'am') && !binauralServerLive(caps, 'usb'), 'AM on, in AM → live; in USB (not listed) → not');
ok(!binauralServerLive(null, 'am'), 'no caps → never');
ok(binauralServerIq(parseBinauralCaps({ amModes: ['am'], iqModes: ['usb'], am: false, iq: true }), 'usb') && !binauralServerIq(caps, 'am'),
   'I/Q live only where I/Q is on and listed');

console.log('── LAYERS, NOT RIVALS: a press touches its own switch only (lrTakeOver) ──');
const all: LrUse = { binAm: true, binIq: true, vfoStereo: true, tuning: true };
const none: LrUse = { binAm: false, binIq: false, vfoStereo: false, tuning: false };
for (const k of ['binAm', 'binIq', 'vfoStereo', 'tuning'] as const) {
  ok(same(lrTakeOver(all, k, true), all), `${k} ON with the rest on → all stay on`);
  ok(same(lrTakeOver(none, k, true), { ...none, [k]: true }), `${k} ON from nothing → just that one`);
  const off = lrTakeOver(all, k, false);
  ok(!off[k] && Object.values(off).filter(Boolean).length === 3, `${k} OFF → nothing else touched`);
}

console.log('── who has the ears (lrLayer) ──');
ok(lrLayer({ abMixing: true, serverBinaural: true, tuning: true, onSignal: true }) === 'ab', '2 VFOs on screen → VFO A/B STEREO, whatever else');
ok(lrLayer({ abMixing: true, serverBinaural: false, tuning: false, onSignal: false }) === 'ab', '2 VFOs, nothing else → VFO A/B');
ok(lrLayer({ abMixing: false, serverBinaural: true, tuning: true, onSignal: false }) === 'tune', 'tuning towards a signal → Binaural Tuning');
ok(lrLayer({ abMixing: false, serverBinaural: true, tuning: true, onSignal: true }) === 'binaural', 'on the signal → Binaural AM / I/Q');
ok(lrLayer({ abMixing: false, serverBinaural: false, tuning: true, onSignal: true }) === 'tune', 'Binaural AM off → Binaural Tuning stays (it centres on the signal, as now)');
ok(lrLayer({ abMixing: false, serverBinaural: true, tuning: false, onSignal: false }) === 'binaural', 'Binaural AM alone → always its image');
ok(lrLayer({ abMixing: false, serverBinaural: false, tuning: false, onSignal: false }) === 'plain', 'nothing → the audio as it comes');
ok(binauralFold(false) === 1 && Math.abs(binauralFold(true) - Math.SQRT2) < 1e-12, 'fold level: AM ×1, I/Q ×√2');
ok(BINAURAL_XFADE_SEC >= 0.15 && BINAURAL_XFADE_SEC <= 0.3, 'crossfade inside 150–300 ms');
ok(binauralStereoHint(false, false) === 3 && binauralStereoHint(true, false) === 4 && binauralStereoHint(false, true) === 5
   && binauralStereoHint(true, true) === 6, 'native hints: fold AM / fold I/Q / on AM / on I/Q = 3…6 (binaural.h Stereo)');

console.log('── on the signal (OnSignalGate) ──');
ok(sigFamily('SAM') === 'am' && sigFamily('am') === 'am' && sigFamily('usb') === 'iq' && sigFamily('cw') === 'iq' && sigFamily('wfm') === 'none',
   'families: AM by its carrier, SSB / CW by a dial at rest, the rest never');
{
  const g = new OnSignalGate(); const D = 6_105_000;
  let t = 0, on = false;
  const am = (hz: number, okR = true, dial = D) => { on = g.step('am', dial, { ok: okR, hz }, okR, t); t += 50; return on; };
  for (let i = 0; i < 10; i++) am(400 - i * 40, true, D - 400 + i * 40);   // tuning in
  ok(!on, 'AM: tuning towards the carrier → not on the signal');
  am(10); am(10); am(8);
  ok(!on, 'AM: just arrived within 30 Hz → not yet (300 ms)');
  for (let i = 0; i < 6; i++) am(5);
  ok(on, 'AM: carrier locked within 30 Hz for 300 ms → ON the signal');
  // a fading carrier: readings wander to 60 Hz and drop out for 2 s — never off
  let flips = 0, prev = on;
  for (let i = 0; i < 200; i++) {
    const fade = (i % 40) >= 20;   // 1 s carrier, 1 s faded
    const v = am(fade ? 0 : 55 * Math.sin(i / 3), !fade);
    if (v !== prev) flips++; prev = v;
  }
  ok(flips === 0 && on, 'AM: a fading carrier (wobble to ±55 Hz, 1 s dropouts) → no flapping');
  am(200);
  ok(on, 'AM: a reading 200 Hz off with the dial still (a view or a fade, not a retune) → stays on');
  am(200, true, D - 200);
  ok(!on, 'AM: the dial turned 200 Hz away → off at once');
  for (let i = 0; i < 8; i++) am(5);
  ok(on, '…back on it → on again');
  for (let i = 0; i < 70; i++) am(0, false);
  ok(on, 'AM: carrier unreadable 3 s with the dial still → stays on (only the dial hands back)');
}
{
  const g = new OnSignalGate(); const D = 7_074_000;
  let t = 0, on = false;
  const iq = (dial: number, present = true) => { on = g.step('iq', dial, { ok: false, hz: 0 }, present, t); t += 50; return on; };
  for (let i = 0; i < 20; i++) iq(D + i * 10);   // turning the knob
  ok(!on, 'SSB: the dial moving → tuning, not on the signal');
  for (let i = 0; i < 18; i++) iq(D + 200);
  ok(!on, 'SSB: at rest under 1 s → not yet');
  for (let i = 0; i < 4; i++) iq(D + 200);
  ok(on, 'SSB: at rest ~1 s with a signal in the passband → ON');
  let flips = 0, prev = on;
  for (let i = 0; i < 100; i++) { const v = iq(D + 200 + (i % 2), i % 30 < 25); if (v !== prev) flips++; prev = v; }
  ok(flips === 0 && on, 'SSB: ±1 Hz dial jitter and pauses between overs → no flapping');
  iq(D + 300);
  ok(!on, 'SSB: the knob turns → off at once');
  const g2 = new OnSignalGate(); t = 0;
  for (let i = 0; i < 40; i++) on = g2.step('iq', D, { ok: false, hz: 0 }, false, (t += 50));
  ok(!on, 'SSB: at rest on an empty passband → never on');
}

{
  // ★★★ REGRESSION (Stuart 12-04, local48): the thresholds follow the view's bins — a carrier read 300 Hz off on 1.2 kHz
  // bins is ON the signal; a passband under 4 bins (no carrier readable) hands over on a dial at rest 0.5 s
  const g = new OnSignalGate(); let t = 0, on = false;
  for (let i = 0; i < 8; i++) { on = g.step('am', 1e6, { ok: true, hz: 300 }, true, t, { binHz: 1172, passHz: 9000 }); t += 50; }
  ok(on, 'AM on 1.2 kHz bins: a carrier read 300 Hz off (a third of a bin) → on the signal within 0.4 s');
  on = g.step('am', 1e6 + 1500, { ok: true, hz: 1500 }, true, t, { binHz: 1172, passHz: 9000 });
  ok(!on, '…the dial turned 1.5 kHz away → off');
  const c = new OnSignalGate(); t = 0;
  for (let i = 0; i < 6; i++) { on = c.step('am', 1e6 + i * 1000, { ok: false, hz: 0 }, false, t, { binHz: 29000, passHz: 9000 }); t += 100; }
  ok(!on, 'AM, no carrier readable (29 kHz bins): turning the knob → not on');
  for (let i = 0; i < 6; i++) { on = c.step('am', 1e6 + 5000, { ok: false, hz: 0 }, false, t, { binHz: 29000, passHz: 9000 }); t += 100; }
  ok(on, '…the dial at rest 0.5 s → on the signal');
  // ★★★ REGRESSION (Stuart 12-04: "zoom out and binaural am collapses it seems to be based on zoom level"): locked on
  // fine bins, then zoomed out step by step to the whole RX888 span — readings coarsen, wander, vanish — stays on
  const z = new OnSignalGate(); t = 0;
  for (let i = 0; i < 8; i++) { on = z.step('am', 1e6, { ok: true, hz: 3 }, true, t, { binHz: 23, passHz: 9000 }); t += 50; }
  let drops = 0;
  for (const bh of [94, 375, 1172, 2930, 7300, 29000]) for (let i = 0; i < 20; i++) {
    const rd = bh * 4 > 9000 ? { ok: false, hz: 0 } : { ok: i % 3 !== 0, hz: (i % 2 ? 1 : -1) * 0.5 * bh };
    on = z.step('am', 1e6, rd, true, t, { binHz: bh, passHz: 9000 }); t += 50; if (!on) drops++;
  }
  ok(drops === 0, 'AM locked, zoomed out step by step to 29 kHz bins (readings ±½ bin, dropping out, then none): never hands back');
  for (let i = 0; i < 5; i++) { on = z.step('am', 1e6 + 30, { ok: false, hz: 0 }, true, t, { binHz: 29000, passHz: 9000 }); t += 50; }
  ok(on, '…a 30 Hz nudge of the dial at that view → stays');
  on = z.step('am', 1e6 + 5000, { ok: false, hz: 0 }, true, t, { binHz: 29000, passHz: 9000 });
  ok(!on, '…a real retune (5 kHz) → hands back at once');
}

console.log('── the wire ──');
ok(same(binauralMessage(true, false), { type: 'binaural', am: true, iq: false }), 'always both halves');

console.log('── the remembered choice, stated once a connection ──');
const srv = parseBinauralCaps({ amModes: ['am'], iqModes: ['usb'], am: false, iq: false })!;
ok(binauralRestate({ am: null, iq: null }, srv) === null, 'never chosen → the server\'s default stands, nothing sent');
ok(same(binauralRestate({ am: true, iq: false }, srv), { am: true, iq: false }), 'remembered AM on → sent');
ok(binauralRestate({ am: false, iq: false }, srv) === null, 'already what the server has → nothing sent');
ok(same(binauralRestate({ am: true, iq: true }, srv), { am: true, iq: true }), 'both may be on (they apply in different modes)');
ok(binauralRestate({ am: true, iq: null }, shared) === null, 'AM not offered here (shared dial) → not asked for');

console.log('── help text promises ──');
ok(/headphones/i.test(BINAURAL_AM_HELP) && /left/.test(BINAURAL_AM_HELP) && /carrier/.test(BINAURAL_AM_HELP), 'AM help: headphones, ears, carrier');
ok(/headphones/i.test(BINAURAL_IQ_HELP) && /90°/.test(BINAURAL_IQ_HELP) && /CW/.test(BINAURAL_IQ_HELP), 'I/Q help: headphones, 90°, CW');
ok(/BINAURAL TUNING/.test(BINAURAL_AM_HELP) && /second VFO/.test(BINAURAL_AM_HELP) && /BINAURAL TUNING/.test(BINAURAL_IQ_HELP)
   && /second VFO/.test(BINAURAL_IQ_HELP), 'both helps say how they combine (Binaural Tuning, a second VFO)');
ok(!/turns this off|turns them off|take both ears to themselves/.test(readFileSync(new URL('../src/components/AudioSheet.tsx', import.meta.url), 'utf8')),
   'AudioSheet: no hint says the keys switch each other off');

console.log('── wiring ──');
const sheet = readFileSync(new URL('../src/components/AudioSheet.tsx', import.meta.url), 'utf8');
const scr = readFileSync(new URL('../src/screens/SDRScreen.tsx', import.meta.url), 'utf8');
const ws = readFileSync(new URL('../src/services/VibeServerWsClient.ts', import.meta.url), 'utf8');
ok(/>BINAURAL TUNING<\/Text>/.test(sheet) && !/>BINAURAL<\/Text>/.test(sheet), 'AudioSheet: the row reads BINAURAL TUNING');
ok(/>BINAURAL AM<\/Text>/.test(sheet) && />BINAURAL I\/Q<\/Text>/.test(sheet), 'AudioSheet: BINAURAL AM and BINAURAL I/Q rows');
ok((sheet.match(/<Toggle label=\{binaural(Am|Iq) \? 'ON' : 'OFF'\}/g) || []).length === 2, 'AudioSheet: both are Toggles (registered with the pad)');
ok(/setBinaural\(am: boolean, iq: boolean\) \{ this\._sendCtl\(binauralMessage\(am, iq\)\); \}/.test(ws), 'ws client: setBinaural sends the pair');
ok(/parseBinauralCaps\(msg\.binaural\)/.test(ws), 'ws client: hwinfo `binaural` parsed');
ok(/const BINAURAL_KEY = 'lsv_binaural';/.test(scr), 'SDRScreen: Binaural Tuning\'s stored key unchanged (the choice carries over)');
ok(/binSentRef\.current = false;/.test(scr) && /binauralRestate\(binWantRef\.current, caps\)/.test(scr), 'SDRScreen: restated once per connection');
// ★★ 12-12 (11d41badb) and never on DAB — its audio arrives finished
ok(/onBinauralAm=\{!dabOn && binauralAmShown\(binCaps, status\.mode\) \? onBinauralAm : undefined/.test(scr)
   && /onBinauralIq=\{!dabOn && binauralIqShown\(binCaps, status\.mode\) \? onBinauralIq : undefined\}/.test(scr), 'SDRScreen: rows only in listed modes, never on DAB');
ok(/onBinauralTuningPress : undefined/.test(scr) && /onVfoStereoPress : undefined/.test(scr), 'SDRScreen: Binaural Tuning and VFO STEREO go through the same press path');
ok(/binauralLive = binaural && !abAudio;/.test(scr), 'SDRScreen: Binaural Tuning live under the server\'s pair (it rests only while VFO B is on)');
ok(/binGate\.current\.step\(sigFamily\(s\.mode\)/.test(scr) && /bt\.setStereo\(binauralStereoHint\(bs\.iq, on\)\)/.test(scr),
   'SDRScreen: every frame, the gate picks fold (tuning) or the pair (on the signal)');

console.log(`\n${pass} passed, ${fail} failed`);
process.exit(fail ? 1 : 0);
