// test_controllers.ts — the controller layer's shared core (src/utils/controllers/, beta98): MIDI parsing, every
// relative-encoder style, acceleration, absolute pick-up, the universal-remote adapters, the shared-dial gate, the
// wizard (flow A's step pair, flow B's slider range and encoder style), the IF … THEN rules, the controls list,
// SHIFT / WHEN, macros, lights, the display protocol, presets, export / import, the suggested layout, and Sloper's
// two cases (his Teensy's separate up / down CCs, his pad buttons 7 / 9 pressed fast tuning faster).
import { TargetRegistry, normOf, rawOf, type Target } from '../src/utils/controllers/targets';
import { parseMidi, midiKey, relDelta, guessEncoding, Accel, gearFor, AxisKnob, guessAxisMode } from '../src/utils/controllers/inputs';
import { drive, AdapterState, applyCurve } from '../src/utils/controllers/adapters';
import { CtlEngine, importJson, exportProfile, exportAll, loadStore, saveStoreText, checkBinding, srcLabel, type Binding } from '../src/utils/controllers/engine';
import { LearnWizard, ruleText, actionsFor, suggestLayout, quickActions, controlName, type Detected } from '../src/utils/controllers/wizard';
import { fillSysex, OutputPump, VIBESDR_DISPLAY, MACKIE_LCD, deriveLines, sUnits, checkTemplate } from '../src/utils/controllers/output';
import { PRESETS, presetFor, presetProfile } from '../src/utils/controllers/presets';
import { FineLatch } from '../src/utils/fineBySpeed';

let fails = 0, n = 0;
const ok = (c: boolean, what: string) => { n++; console.log(`  ${c ? 'ok  ' : 'FAIL'} ${what}`); if (!c) fails++; };
const eq = (a: unknown, b: unknown, what: string) => ok(JSON.stringify(a) === JSON.stringify(b), `${what} (got ${JSON.stringify(a)})`);
console.log('test_controllers');

// ── A fake receiver: the targets the web page registers, recording what happened ──
function rig(opts: { locked?: boolean } = {}) {
  let clock = 1000;
  const log: string[] = [];
  const st = { freq: 7_000_000, step: 1000, zoom: 0, vol: 0.5, sql: 0.2, nr: 0, mute: 0, mode: 0, nudges: 0 };
  const modes = ['AM', 'USB', 'LSB', 'CW', 'NFM', 'WFM'];
  const reg = new TargetRegistry(() => clock);
  const T = (t: Target) => reg.register(t);
  T({ id: 'tune', label: 'Tune', category: 'TUNING', kind: 'step', radio: true, step: (k) => { st.freq += k * st.step; log.push(`tune ${k}`); } });
  T({ id: 'tune:fine', label: 'Tune fine', category: 'TUNING', kind: 'step', radio: true, step: (k) => { st.freq += k * st.step / 10; log.push(`fine ${k}`); } });
  T({ id: 'tune:coarse', label: 'Tune fast', category: 'TUNING', kind: 'step', radio: true, step: (k) => { st.freq += k * st.step * 10; log.push(`coarse ${k}`); } });
  T({ id: 'zoom', label: 'Zoom', category: 'TUNING', kind: 'step', step: (k) => { st.zoom += k; log.push(`zoom ${k}`); } });
  T({ id: 'audio:volume', label: 'Volume', category: 'AUDIO', kind: 'level', get: () => st.vol, set: (v) => { st.vol = v; } });
  T({ id: 'audio:squelch', label: 'Squelch', category: 'AUDIO', kind: 'level', get: () => st.sql, set: (v) => { st.sql = v; } });
  T({ id: 'noise:nr', label: 'Noise reduction', category: 'NOISE', kind: 'level', radio: true, get: () => st.nr, set: (v) => { st.nr = v; } });
  T({ id: 'audio:mute', label: 'Mute', category: 'AUDIO', kind: 'toggle', get: () => st.mute, set: (v) => { st.mute = v; } });
  T({ id: 'mode', label: 'Mode', category: 'MODE', kind: 'choice', radio: true, options: () => modes, get: () => st.mode, set: (i) => { st.mode = i; } });
  T({ id: 'vfo:swap', label: 'Swap VFO A / B', category: 'VFO', kind: 'press', press: () => log.push('swap') });
  let rsp = false;
  T({ id: 'rx:rspIfGr', label: 'IF gain reduction', category: 'RECEIVER', kind: 'level', radio: true, available: () => rsp, get: () => 0, set: () => {} });
  const saved: string[] = [];
  const eng = new CtlEngine({
    registry: reg,
    gate: () => { if (opts.locked) { st.nudges++; return false; } return true; },
    cond: (w) => w === 'mode:usb' ? st.mode === 1 : false,
    save: (s) => saved.push(saveStoreText(s)),
  });
  const midi = (dev: string, ...b: number[]) => eng.input({ dev, midi: b }, clock);
  const btn = (dev: string, k: string, down: boolean) => eng.input({ dev, button: k, down }, clock);
  return { reg, eng, st, log, saved, midi, btn, adv: (ms: number) => { clock += ms; eng.tick(clock); }, now: () => clock, setRsp: (v: boolean) => { rsp = v; reg.invalidate(); } };
}

// ── MIDI parsing ──
eq(parseMidi([0x90, 36, 100]), { type: 'note', ch: 0, num: 36, vel: 100, on: true }, 'Note On');
eq(parseMidi([0x99, 36, 0])?.type === 'note' && (parseMidi([0x99, 36, 0]) as any).on, false, 'Note On velocity 0 is a Note Off');
eq(parseMidi([0x80, 36, 64]) && (parseMidi([0x80, 36, 64]) as any).on, false, 'Note Off');
eq(parseMidi([0xb2, 7, 99]), { type: 'cc', ch: 2, num: 7, value: 99 }, 'CC');
eq(parseMidi([0xe0, 0, 64]), { type: 'pb', ch: 0, value: 8192 }, 'pitch bend centre');
ok(parseMidi([0xf8]) === null && parseMidi([0x40]) === null, 'clock and stray data bytes are not controls');
eq(midiKey(parseMidi([0xb0, 16, 1])!), 'cc:1:16', 'keys are 1-based channels');
eq(srcLabel('cc:1:16'), 'CC 16 · ch 1', 'srcLabel CC');

// ── every relative style ──
eq([1, 3, 127, 125].map((v) => relDelta(v, 'twos')), [1, 3, -1, -3], "two's complement 0x01 / 0x7F");
eq([65, 67, 63, 61].map((v) => relDelta(v, 'offset64')), [1, 3, -1, -3], 'offset 64 (0x41 / 0x3F)');
eq([1, 3, 65, 67].map((v) => relDelta(v, 'signbit')), [1, 3, -1, -3], 'sign-magnitude (0x01 / 0x41)');
eq(guessEncoding([1, 1, 1, 127, 127]), 'twos', 'guess twos');
eq(guessEncoding([65, 65, 63, 63, 65]), 'offset64', 'guess offset64');
eq(guessEncoding([1, 1, 65, 65, 66]), 'signbit', 'guess signbit');
eq(guessEncoding([10, 20, 30, 45, 60, 80]), 'abs', 'guess an absolute knob');
eq(guessEncoding([127, 0]), 'button', 'guess a CC button');
eq(guessEncoding([127, 127, 127, 127]), 'pulse', "guess a one-direction pulse CC (Sloper's)");
{
  const r = rig();
  r.eng.setBinding('d', { src: 'cc:1:16', target: 'tune', enc: 'twos', accel: false });
  r.eng.setBinding('d', { src: 'cc:1:17', target: 'tune', enc: 'offset64', accel: false });
  r.eng.setBinding('d', { src: 'cc:1:18', target: 'tune', enc: 'signbit', accel: false });
  r.midi('d', 0xb0, 16, 1); r.midi('d', 0xb0, 16, 127); r.midi('d', 0xb0, 17, 65); r.midi('d', 0xb0, 17, 63); r.midi('d', 0xb0, 18, 65); r.midi('d', 0xb0, 18, 2);
  eq(r.log, ['tune 1', 'tune -1', 'tune 1', 'tune -1', 'tune -1', 'tune 2'], 'all three styles drive the tune through the engine');
  r.log.length = 0;
  r.eng.setBinding('d', { src: 'cc:1:20', src2: 'cc:1:21', target: 'zoom', enc: 'incdec', accel: false });
  r.midi('d', 0xb0, 20, 127); r.midi('d', 0xb0, 21, 0); r.midi('d', 0xb0, 21, 127);
  eq(r.log, ['zoom 1', 'zoom -1', 'zoom -1'], 'inc / dec on separate CCs: every arrival is a step, whatever its value');
}

// ── acceleration ──
{
  const a = new Accel();
  eq(a.feed(1, 0), 1, 'the first detent of a turn is one step');
  let t = 0, sum = 0; for (let i = 0; i < 40; i++) { t += 8; sum += a.feed(1, t); }
  ok(sum > 120, `a fast spin (125 detents/s) covers more ground: ${sum} for 40 detents`);
  t += 400; eq(a.feed(1, t), 1, 'a pause resets to one step');
  let slow = 0; for (let i = 0; i < 10; i++) { t += 200; slow += a.feed(1, t); }
  eq(slow, 10, 'a slow turn is one step per detent');
  const b = new Accel(); let s0 = 0, tt = 0; for (let i = 0; i < 40; i++) { tt += 8; s0 += b.feed(1, tt, 0); }
  eq(s0, 40, 'the ACCELERATION slider at 0: no speed-up');
  ok(gearFor(5) === 1 && gearFor(200) === 10, 'gears');
}

// ── absolute pick-up, jump, relative, curve, range ──
{
  const r = rig();
  r.eng.setBinding('k', { src: 'cc:1:7', target: 'audio:volume', enc: 'abs' });
  r.midi('k', 0xb0, 7, 127);
  eq(r.st.vol, 0.5, 'PICK-UP: a fader at the top does nothing to a volume at 50 %');
  r.midi('k', 0xb0, 7, 100); r.midi('k', 0xb0, 7, 70);
  eq(r.st.vol, 0.5, 'still not picked up above it');
  r.midi('k', 0xb0, 7, 60);
  ok(Math.abs(r.st.vol - 60 / 127) < 1e-9, 'crossing the value picks it up');
  r.midi('k', 0xb0, 7, 30);
  ok(Math.abs(r.st.vol - 30 / 127) < 1e-9, 'then it follows');
  r.st.vol = 0.9;                                  // changed on the screen
  r.midi('k', 0xb0, 7, 31);
  eq(r.st.vol, 0.9, 'changed elsewhere: pick-up is lost until the knob reaches it again');
  r.eng.setBinding('k', { src: 'cc:1:7', target: 'audio:volume', enc: 'abs', takeover: 'jump' });
  r.midi('k', 0xb0, 7, 0);
  eq(r.st.vol, 0, 'JUMP takeover sets at once');
  r.eng.setBinding('k', { src: 'cc:1:7', target: 'audio:volume', enc: 'abs', takeover: 'relative' });
  r.st.vol = 0.5; r.midi('k', 0xb0, 7, 10); r.midi('k', 0xb0, 7, 10 + 12.7);
  ok(Math.abs(r.st.vol - 0.6) < 0.01, `RELATIVE takeover moves by the knob's movement (${r.st.vol.toFixed(3)})`);
  ok(Math.abs(applyCurve(0.5, 'exp') - 0.25) < 1e-9 && Math.abs(applyCurve(0.25, 'log') - 0.5) < 1e-9, 'curves');
  // the slider's recorded range, reversed
  r.eng.setBinding('k', { src: 'cc:1:8', target: 'audio:squelch', enc: 'abs', takeover: 'jump', lo: 0.9, hi: 0.1 });
  r.midi('k', 0xb0, 8, Math.round(0.9 * 127));
  ok(r.st.sql < 0.01, 'a reversed slider: its LOWEST (raw 90 %) is 0');
  r.midi('k', 0xb0, 8, Math.round(0.1 * 127));
  ok(r.st.sql > 0.99, '…and its HIGHEST (raw 10 %) is the top');
}

// ── the universal remote: anything to anything ──
{
  const r = rig();
  r.eng.setBinding('p', { src: 'note:1:40', target: 'audio:volume', mode: 'up' });
  r.midi('p', 0x90, 40, 100); r.midi('p', 0x80, 40, 0);
  ok(Math.abs(r.st.vol - 0.55) < 1e-9, 'a button on a level steps it up');
  r.eng.setBinding('p', { src: 'note:1:41', target: 'audio:volume', mode: 'set', value: 0.2 });
  r.midi('p', 0x90, 41, 100); eq(r.st.vol, 0.2, 'a button sets a fixed value');
  r.eng.setBinding('p', { src: 'cc:1:3', target: 'audio:mute', enc: 'abs' });
  r.midi('p', 0xb0, 3, 10); r.midi('p', 0xb0, 3, 100); eq(r.st.mute, 1, 'a knob on a toggle: past the threshold is on');
  r.midi('p', 0xb0, 3, 60); eq(r.st.mute, 1, '…hysteresis: the middle does not chatter');
  r.midi('p', 0xb0, 3, 20); eq(r.st.mute, 0, '…below is off');
  r.eng.setBinding('p', { src: 'cc:1:4', target: 'mode', enc: 'twos' });
  r.midi('p', 0xb0, 4, 1); r.midi('p', 0xb0, 4, 1); eq(r.st.mode, 2, 'an encoder on a list: next, next');
  r.midi('p', 0xb0, 4, 127); eq(r.st.mode, 1, '…previous');
  r.eng.setBinding('p', { src: 'cc:1:5', target: 'mode', enc: 'abs' });
  r.midi('p', 0xb0, 5, 127); eq(r.st.mode, 5, 'a fader on a list selects by position (top = last)');
  r.midi('p', 0xb0, 5, 0); eq(r.st.mode, 0, '…bottom = first');
  r.eng.setBinding('p', { src: 'note:1:50', target: 'mode', mode: 'set', option: 'CW' });
  r.midi('p', 0x90, 50, 1); eq(r.st.mode, 3, 'a button picks one option (Mode: CW)');
  r.eng.setBinding('p', { src: 'note:1:51', target: 'audio:mute', mode: 'momentary' });
  r.st.mute = 0; r.midi('p', 0x90, 51, 1); const held = r.st.mute; r.midi('p', 0x80, 51, 0);
  ok(held === 1 && r.st.mute === 0, 'momentary: on while held');
  r.eng.setBinding('p', { src: 'cc:1:6', target: 'vfo:swap', enc: 'abs' });
  r.midi('p', 0xb0, 6, 0); r.midi('p', 0xb0, 6, 120); r.midi('p', 0xb0, 6, 127); r.midi('p', 0xb0, 6, 10); r.midi('p', 0xb0, 6, 110);
  eq(r.log.filter((x) => x === 'swap').length, 2, 'a knob on a press fires each time it crosses upward');
  // a step target from an absolute knob: its movement
  r.eng.setBinding('p', { src: 'cc:1:9', target: 'zoom', enc: 'abs', span: 16 });
  r.log.length = 0; r.midi('p', 0xb0, 9, 0); r.midi('p', 0xb0, 9, 64);
  eq(r.st.zoom, 8, 'an absolute knob on a step target: half its travel = half the span');
}

// ── held buttons repeat; button presses arriving fast accelerate (Sloper's pad buttons 7 and 9) ──
{
  const r = rig();
  r.eng.setBinding('pad', { src: 'btn:9', target: 'tune', mode: 'up' });
  r.eng.setBinding('pad', { src: 'btn:7', target: 'tune', mode: 'down' });
  ok(r.eng.owns('pad', 'btn:9') && !r.eng.owns('pad', 'btn:0'), 'learnt pad buttons OVERRIDE the default scheme; others keep it');
  ok(!r.eng.owns('other-pad', 'btn:9'), '…for that device only');
  const f0 = r.st.freq;
  for (let i = 0; i < 5; i++) { r.btn('pad', 'btn:9', true); r.adv(150); r.btn('pad', 'btn:9', false); r.adv(150); }
  const slow = (r.st.freq - f0) / 1000;
  eq(slow, 5, 'button 9 pressed slowly: one step a press');
  const f1 = r.st.freq;
  for (let i = 0; i < 20; i++) { r.btn('pad', 'btn:9', true); r.adv(6); r.btn('pad', 'btn:9', false); r.adv(6); }
  const fast = (r.st.freq - f1) / 1000;
  ok(fast > 40, `button 9 pressed FAST tunes faster: ${fast} steps for 20 presses`);
  r.adv(500);
  const f2 = r.st.freq; r.btn('pad', 'btn:7', true); r.adv(10); r.btn('pad', 'btn:7', false);
  eq((r.st.freq - f2) / 1000, -1, 'button 7 tunes down');
  const f3 = r.st.freq; r.adv(500); r.btn('pad', 'btn:7', true);
  for (let i = 0; i < 12; i++) r.adv(50);
  r.btn('pad', 'btn:7', false);
  ok((f3 - r.st.freq) / 1000 >= 3, `a HELD button repeats (${(f3 - r.st.freq) / 1000} steps in 600 ms)`);
}

// ── THE SHARED DIAL: a locked dial is a nudge, never a tune ──
{
  const r = rig({ locked: true });
  r.eng.setBinding('d', { src: 'cc:1:16', target: 'tune', enc: 'twos' });
  r.eng.setBinding('d', { src: 'cc:1:7', target: 'noise:nr', enc: 'abs', takeover: 'jump' });
  r.eng.setBinding('d', { src: 'cc:1:8', target: 'audio:volume', enc: 'abs', takeover: 'jump' });
  r.midi('d', 0xb0, 16, 1); r.midi('d', 0xb0, 7, 100); r.midi('d', 0xb0, 8, 127);
  eq(r.st.freq, 7_000_000, 'locked: the MIDI tune never reached the dial');
  eq(r.st.nr, 0, 'locked: the shared NR never changed');
  eq(r.st.vol, 1, "…but this listener's own volume did (not a radio target)");
  ok(r.st.nudges === 2, `the gate was asked (the host nudges ASK TO TUNE) for each radio action: ${r.st.nudges}`);
  // macros go through the gate step by step
  r.eng.saveMacro({ id: 'ft8', name: '40 m FT8', steps: [{ target: 'mode', op: 'option', option: 'USB' }, { target: 'audio:volume', op: 'set', v: 0.3 }] });
  r.eng.runMacro('ft8', r.now()); r.adv(200);
  ok(r.st.mode === 0 && r.st.vol === 0.3, 'a macro on a locked dial: the mode step is refused, the volume step runs');
}

// ── unavailable targets: a radio's missing control is not listed, and a rule to it is inert ──
{
  const r = rig();
  ok(!r.reg.list().some((t) => t.id === 'rx:rspIfGr'), "an RSP's IF gain is not listed on another radio");
  r.setRsp(true); ok(r.reg.list().some((t) => t.id === 'rx:rspIfGr'), '…and is on an RSP');
  r.setRsp(false);
  r.eng.setBinding('d', { src: 'cc:1:30', target: 'rx:rspIfGr', enc: 'abs' });
  ok(r.midi('d', 0xb0, 30, 50) === true && r.reg.known('rx:rspIfGr') !== undefined, 'a rule to an absent control is inert, not an error');
  eq(r.reg.search('noise').map((t) => t.id), ['noise:nr'], 'search by words');
  eq(normOf(5, 0, 10), 0.5, 'normOf'); eq(rawOf(0.33, 0, 1, 0.1), 0.3, 'rawOf snaps to the step');
}

// ── SHIFT and WHEN ──
{
  const r = rig();
  r.eng.setBinding('d', { src: 'note:1:1', target: 'ctl:shift' });
  r.eng.setBinding('d', { src: 'cc:1:16', target: 'tune', enc: 'twos', accel: false });
  r.eng.setBinding('d', { src: 'cc:1:16', target: 'zoom', enc: 'twos', accel: false, when: 'shift' });
  r.eng.setBinding('d', { src: 'note:1:2', target: 'vfo:swap' });
  r.eng.setBinding('d', { src: 'note:1:2', target: 'audio:mute', when: 'mode:usb' });
  r.midi('d', 0xb0, 16, 1); r.midi('d', 0x90, 1, 127); r.midi('d', 0xb0, 16, 1); r.midi('d', 0x80, 1, 0); r.midi('d', 0xb0, 16, 1);
  eq(r.log.filter((x) => !x.startsWith('swap')), ['tune 1', 'zoom 1', 'tune 1'], 'SHIFT held gives the wheel its second function');
  r.midi('d', 0x90, 2, 1); eq([r.log.includes('swap'), r.st.mute], [true, 0], 'WHEN mode is USB does not hold in AM: the plain rule');
  r.log.length = 0; r.st.mode = 1; r.midi('d', 0x90, 2, 1);
  eq([r.log.includes('swap'), r.st.mute], [false, 1], '…in USB the WHEN rule wins');
}

// ── macros, lights ──
{
  const r = rig();
  r.eng.saveMacro({ id: 'm1', name: '40 m FT8', steps: [{ target: 'mode', op: 'option', option: 'USB' }, { target: 'tune', op: 'step', v: 3 }, { target: 'audio:volume', op: 'set', v: 0.7 }] });
  ok(r.reg.list().some((t) => t.id === 'macro:m1' && t.category === 'MACROS'), 'a macro is a target');
  r.eng.setBinding('d', { src: 'note:1:9', target: 'macro:m1' });
  r.midi('d', 0x90, 9, 1);
  eq(r.st.mode, 1, 'the macro starts at once'); r.adv(130); r.adv(130);
  ok(r.st.freq === 7_003_000 && r.st.vol === 0.7, 'and finishes its steps in order');
  // lights
  r.eng.setBinding('d', { src: 'note:1:12', target: 'audio:mute' });
  r.eng.setBinding('d', { src: 'cc:1:7', target: 'audio:squelch', enc: 'abs' });
  r.eng.setBinding('d', { src: 'note:1:13', target: 'mode', mode: 'set', option: 'USB' });
  const fb = r.eng.feedback('d');
  ok(fb.some((m) => m[0] === 0x80 && m[1] === 12) && fb.some((m) => m[0] === 0xb0 && m[1] === 7 && m[2] === Math.round(0.2 * 127))
     && fb.some((m) => m[0] === 0x90 && m[1] === 13), 'lights: mute off, squelch ring at 20 %, the USB key lit');
  eq(r.eng.feedback('d'), [], 'nothing changed: nothing sent');
  r.st.mute = 1;                                   // muted on the screen
  eq(r.eng.feedback('d'), [[0x90, 12, 127]], 'muted ELSEWHERE: the light follows');
}

// ── the wizard: flow A (Stuart: the fader up → NR increase, then the fader down → NR decrease) ──
{
  const r = rig();
  const w = new LearnWizard(r.eng, r.reg);
  w.begin();
  eq(w.words(), 'Move a control or press a button on your device.', 'A1 wording');
  for (const v of [40, 50, 60, 70]) { r.midi('f', 0xb0, 3, v); r.adv(20); }
  r.adv(400);
  eq([w.step, w.detected?.type, w.detected?.dir], ['assign', 'slider', 1], 'A2 detected a fader moved up');
  eq(w.detected?.words, 'Fader CC 3 moved up', '…in plain words');
  eq(w.words(), 'Assign this to a VibeSDR action', 'A3 wording');
  const inc = w.actions('noise').flatMap(([, l]) => l).find((a) => a.label === 'Noise reduction: increase')!;
  ok(!!inc, 'the list offers "Noise reduction: increase"');
  w.assign(inc);
  eq([w.step, w.words()], ['done', 'Success: control mapped.'], 'A4 success');
  eq(ruleText(w.rule!, r.reg), 'IF Fader CC 3 moves up THEN Noise reduction: increase', 'the rule reads as IF … THEN');
  w.otherDirection();
  eq(w.detected?.words, 'Fader CC 3 moved down', 'A5 the other direction');
  const dec = w.actions('noise').flatMap(([, l]) => l).find((a) => a.label === 'Noise reduction: decrease')!;
  w.assign(dec);
  eq(r.eng.store.devices.f.bindings.length, 2, 'two rules on one fader');
  r.midi('f', 0xb0, 3, 70); r.midi('f', 0xb0, 3, 90); r.midi('f', 0xb0, 3, 110);
  const up = r.st.nr;
  ok(up > 0.1, `moving the fader up raises NR (${up.toFixed(2)})`);
  r.midi('f', 0xb0, 3, 80); r.midi('f', 0xb0, 3, 60);
  ok(r.st.nr < up, `…and down lowers it (${r.st.nr.toFixed(2)})`);
  // a button in flow A
  w.begin(); r.btn('pad', 'btn:5', true);
  eq([w.step, w.detected?.words], ['assign', 'Button 5 pressed'], 'a pad button in plain words');
  w.assign(w.actions('mode').flatMap(([, l]) => l).find((a) => a.label === 'Mode: USB')!);
  eq(ruleText(w.rule!, r.reg), 'IF Button 5 is pressed THEN Mode: USB', 'IF Button 5 is pressed THEN Mode: USB');
  // quick list first
  w.begin(); r.midi('e', 0xb0, 40, 1); r.adv(10); r.midi('e', 0xb0, 40, 1); r.adv(10); r.midi('e', 0xb0, 40, 1); r.adv(400);
  eq([w.detected?.type, w.detected?.words], ['encoder', 'Encoder CC 40 turned right'], 'an encoder turned right');
  ok(quickActions(w.detected!, r.reg).some((a) => a.label === 'Tune: up'), 'the short list has Tune first');
}

// ── the wizard: flow B slider (LOWEST, HIGHEST → whole range with pick-up) ──
{
  const r = rig();
  const w = new LearnWizard(r.eng, r.reg);
  w.begin('slider');
  eq(w.words(), 'Move the slider to its LOWEST position.', 'B2 wording');
  for (const v of [60, 30, 12]) { r.midi('s', 0xb0, 9, v); r.adv(30); } r.adv(700);
  eq([w.step, w.words()], ['high', 'Now move it to its HIGHEST position.'], 'then the highest');
  for (const v of [40, 90, 115]) { r.midi('s', 0xb0, 9, v); r.adv(30); } r.adv(700);
  eq(w.words(), 'Choose the VibeSDR slider control to map', 'B3 wording');
  const acts = w.actions().flatMap(([, l]) => l);
  ok(acts.every((a) => /\(whole range\)|\(select by position\)|\(by how far it moves\)/.test(a.label)) && !acts.some((a) => a.target === 'vfo:swap'),
     'only continuous targets (and lists) are offered for a slider');
  w.assign(acts.find((a) => a.target === 'audio:squelch')!);
  eq(w.words(), 'Done: the slider now drives Squelch across its range.', 'B4 wording');
  eq(ruleText(w.rule!, r.reg), 'IF Fader CC 9 moves THEN Squelch (whole range)', 'the slider rule');
  r.eng.store.devices.s.bindings[0].takeover = 'jump';
  r.midi('s', 0xb0, 9, 115); ok(r.st.sql > 0.99, 'the recorded HIGHEST (115, not 127) is the top of the range');
  r.midi('s', 0xb0, 9, 12); ok(r.st.sql < 0.01, '…and 12 the bottom');
}

// ── the wizard: flow B encoder (right, left → style); Sloper's separate CCs ──
{
  const r = rig();
  const w = new LearnWizard(r.eng, r.reg);
  w.begin('encoder');
  for (let i = 0; i < 4; i++) { r.midi('x', 0xb0, 16, 65); r.adv(20); } r.adv(400);
  eq(w.step, 'left', 'turn right, then left');
  for (let i = 0; i < 4; i++) { r.midi('x', 0xb0, 16, 63); r.adv(20); } r.adv(400);
  eq([w.detected?.enc, w.detected?.type], ['offset64', 'encoder'], 'right 65 / left 63 is offset 64');
  w.begin('encoder');
  for (let i = 0; i < 3; i++) { r.midi('x', 0xb0, 20, 1); r.adv(20); } r.adv(400);
  for (let i = 0; i < 3; i++) { r.midi('x', 0xb0, 20, 65); r.adv(20); } r.adv(400);
  eq(w.detected?.enc, 'signbit', 'right 1 / left 65 is sign-bit');
  w.begin('encoder');
  for (let i = 0; i < 3; i++) { r.midi('teensy', 0xb0, 35, 127); r.adv(20); } r.adv(400);
  for (let i = 0; i < 3; i++) { r.midi('teensy', 0xb0, 36, 127); r.adv(20); } r.adv(400);
  eq([w.detected?.type, w.detected?.enc, w.detected?.src, w.detected?.src2], ['updown', 'incdec', 'cc:1:35', 'cc:1:36'],
     "Sloper's wheel: separate up / down CCs are one control");
  w.assign(w.actions('tune').flatMap(([, l]) => l).find((a) => a.target === 'tune')!);
  eq(ruleText(w.rule!, r.reg), 'IF Wheel (CC 35/36) turns THEN Tune', 'its rule');
  r.log.length = 0; r.midi('teensy', 0xb0, 35, 127); r.adv(400); r.midi('teensy', 0xb0, 36, 127);
  eq(r.log, ['tune 1', 'tune -1'], 'and it tunes both ways');
  // pad buttons as a pair through the wizard (Sloper today: 9 right, 7 left)
  w.begin('encoder'); r.btn('sp', 'btn:9', true); r.btn('sp', 'btn:9', false); r.adv(400); r.btn('sp', 'btn:7', true); r.btn('sp', 'btn:7', false); r.adv(400);
  eq([w.detected?.type, controlName(w.detected!.src, 'updown', w.detected!.src2)], ['updown', 'Buttons 9/7'], 'pad buttons 9 / 7 as one wheel');
  w.assign({ target: 'tune', label: 'Tune', category: 'TUNING' });
  eq(r.eng.store.devices.sp.bindings.map((b) => `${b.src}:${b.mode}`), ['btn:9:up', 'btn:7:down'], '…two button rules, up and down');
}

// ── the axis wizard (Sloper's wheel moving X / Y) ──
{
  const r = rig();
  const w = new LearnWizard(r.eng, r.reg);
  w.begin('axis');
  r.eng.input({ dev: 'joy', axes: [0, 0, 0, 0] }, r.now());
  for (let i = 0; i < 40; i++) { const a = i * 0.3; r.adv(16); r.eng.input({ dev: 'joy', axes: [Math.cos(a), Math.sin(a), 0, 0] }, r.now()); }
  r.adv(400);
  eq([w.detected?.src, w.detected?.enc], ['axes:0,1', 'pair'], 'X and Y turning together are one knob (pair)');
  const k = new AxisKnob({ mode: 'pair', degPer: 20 });
  let d = 0; for (let i = 0; i <= 18; i++) d += k.feed(Math.cos(i * Math.PI / 9), i * 16, Math.sin(i * Math.PI / 9));
  eq(d, 18, 'a full turn of a pair = 360 / 20 detents');
  const p = new AxisKnob({ mode: 'position', per: 0.1 });
  p.feed(0.9, 0); eq(p.feed(-0.9, 16), 2, 'position: the wrap from +1 to −1 is unfolded (a small move, not a huge one)');
  const v = new AxisKnob({ mode: 'velocity', maxRate: 20, dead: 0.1 });
  let vs = 0; for (let i = 0; i <= 50; i++) vs += v.feed(1, i * 20); ok(vs >= 18 && vs <= 21, `velocity: full deflection for 1 s ≈ 20 detents (${vs})`);
  eq(v.feed(0.05, 1100), 0, 'inside the dead zone: nothing');
  const dl = new AxisKnob({ mode: 'delta', per: 0.1 });
  eq(dl.feed(0.3, 0) + dl.feed(0, 16) + dl.feed(0.2, 32), 5, 'delta: each report is movement');
  eq(guessAxisMode([0, 0.3, 0, 0.4, 0, 0.3, 0]), 'delta', 'guess a movement-report axis');
  eq(guessAxisMode([0, 0.2, 0.4, 0.6, 0.6, 0.6]), 'position', 'guess a knob axis');
  r.eng.setBinding('joy', { src: 'axes:0,1', target: 'tune', enc: 'pair', accel: false });
  ok(r.eng.boundAxes('joy').has(0) && r.eng.boundAxes('joy').has(1), 'bound axes are left alone by the stick-rotate jog');
}

// ── the controls list ──
{
  const r = rig();
  for (const v of [127, 127, 127]) r.midi('t', 0xb0, 35, v);
  for (const v of [127, 127, 127]) r.midi('t', 0xb0, 36, v);
  r.midi('t', 0x90, 60, 100);
  for (const v of [10, 30, 50, 70]) r.midi('t', 0xb0, 7, v);
  const rows = r.eng.inventory.rows('t');
  eq(rows.map((x) => [x.src, x.src2 ?? '', x.type]), [['cc:1:35', 'cc:1:36', 'updown'], ['note:1:60', '', 'button'], ['cc:1:7', '', 'slider']],
     'touched controls are listed, typed, and the wheel\'s two CCs are ONE row');
  ok(r.eng.inventory.active('t', rows[2], r.now()), 'a control that just moved is lit');
  r.adv(1000); ok(!r.eng.inventory.active('t', rows[2], r.now()), '…and goes dark');
  r.eng.inventory.rename('t', 'cc:1:36', 'Big wheel');
  eq(r.eng.inventory.rows('t')[0].name, 'Big wheel', 'rename a row (either CC finds it)');
  // the suggested layout: 2 wheels, 3 faders, 8 buttons
  const r2 = rig();
  r2.midi('u', 0xb0, 16, 1); r2.midi('u', 0xb0, 16, 1); r2.midi('u', 0xb0, 16, 127);
  r2.midi('u', 0xb0, 17, 1); r2.midi('u', 0xb0, 17, 1); r2.midi('u', 0xb0, 17, 127);
  for (const c of [1, 2, 3]) for (const v of [10, 40, 80]) r2.midi('u', 0xb0, c, v);
  for (let b = 0; b < 8; b++) r2.midi('u', 0x90, 36 + b, 100);
  const sug = suggestLayout(r2.eng.inventory.rows('u'), r2.reg);
  eq(sug.slice(0, 5).map((b) => b.target), ['tune', 'zoom', 'audio:volume', 'audio:squelch', 'noise:nr'], 'suggested: wheels tune / zoom, faders volume / squelch / NR');
  eq(sug.filter((b) => b.src.startsWith('note')).map((b) => b.target).slice(0, 3), ['mode', 'audio:mute', 'vfo:swap'], '…buttons mode / mute / swap');
}

// ── the display protocol, Mackie, templates ──
{
  eq(fillSysex('F0 7D 56 53 01 {text:4} F7', { field: 'x' }, 'AB'), [0xf0, 0x7d, 0x56, 0x53, 1, 65, 66, 32, 32, 0xf7], 'text padded');
  eq(fillSysex('F0 7D {u14} F7', { field: 'smeter' }, 0.5), [0xf0, 0x7d, 0, 64, 0xf7], 'u14 LSB first');
  eq(fillSysex('F0 7D {nib:4} F7', { field: 'x' }, 0x1234), [0xf0, 0x7d, 1, 2, 3, 4, 0xf7], 'nibbles');
  eq(fillSysex('F0 7D {len} 41 42 F7', { field: 'x' }, ''), [0xf0, 0x7d, 2, 0x41, 0x42, 0xf7], 'length byte');
  ok(fillSysex('F0 7D 80 F7', { field: 'x' }, '') === null && fillSysex('7D 01', { field: 'x' }, '') === null, 'invalid SysEx refused');
  const pump = new OutputPump(VIBESDR_DISPLAY);
  const s = deriveLines({ freq: 7074000, freqText: '7.074.000', mode: 'USB', station: 'FT8', sunits: 'S7', smeter: 0.5, step: '1k', vfo: 'A' });
  const f1 = pump.frame(s, 0);
  ok(f1.length === VIBESDR_DISPLAY.items.length && f1[0].slice(0, 5).join() === [0xf0, 0x7d, 0x56, 0x53, 1].join(), 'every field once');
  eq(pump.frame(s, 500), [], 'unchanged: nothing (only on change)');
  eq(pump.frame({ ...s, smeter: 0.6 }, 520).length, 1, 'one field changed: one message');
  eq(pump.frame({ ...s, smeter: 0.7 }, 560).length, 0, '…rate limited (10 a second)');
  const mk = new OutputPump(MACKIE_LCD).frame(s, 0);
  ok(mk[0].slice(0, 7).join() === [0xf0, 0, 0, 0x66, 0x14, 0x12, 0].join() && mk[0].length === 7 + 56 + 1, 'Mackie LCD top line, 56 chars');
  eq(sUnits(-73), 'S9', 'S9'); eq(sUnits(-53), 'S9+20', 'S9+20'); eq(sUnits(-91), 'S6', 'S6');
  ok(checkTemplate({ items: [{ field: 'x', sysex: 'F0 7D {bogus} F7' }] }) === null, 'a template with a bad placeholder is refused');
}

// ── presets, export / import, store ──
{
  const r = rig();
  for (const p of PRESETS) {
    const back = importJson(JSON.stringify(p));
    ok(back?.kind === 'profile' && back.profile.bindings.length === p.profile.bindings.length, `preset "${p.name}" passes the importer`);
  }
  eq(presetFor('Teensy MIDI')?.id, 'sloper-teensy', "Sloper's Teensy is recognised by its port name");
  eq(presetFor('X-TOUCH MINI')?.id, 'xtouch-mini', 'X-Touch Mini'); eq(presetFor('X-Touch')?.id, 'mackie', 'an X-Touch (MC) is Mackie');
  eq(presetFor('Some Keyboard'), null, 'an unknown device: none');
  r.eng.setProfile('Teensy MIDI', presetProfile(presetFor('Teensy MIDI')!));
  r.log.length = 0;
  r.midi('Teensy MIDI', 0xb0, 35, 127); r.adv(400); r.midi('Teensy MIDI', 0xb0, 36, 127); r.adv(400);
  r.midi('Teensy MIDI', 0xb0, 25, 64); r.adv(400); r.midi('Teensy MIDI', 0xb0, 46, 1); r.adv(400); r.midi('Teensy MIDI', 0xb0, 45, 1);
  eq(r.log, ['tune 1', 'tune -1', 'fine 1', 'coarse 1', 'coarse -1'], "Sloper's preset: CC 35/36 tune, 25 fine, 46/45 ×10 — no setup");
  const f = r.eng.inventory.rows('Teensy MIDI'); eq(f.length, 3, 'his three wheels are in the controls list from the preset');
  // export / import round trip, with a macro
  r.eng.saveMacro({ id: 'm', name: 'M', steps: [{ target: 'mode', op: 'option', option: 'USB' }] });
  r.eng.setBinding('Teensy MIDI', { src: 'note:1:1', target: 'macro:m', name: 'Red' });
  const text = exportProfile(r.eng.store, 'Teensy MIDI');
  const back = importJson(text);
  ok(back?.kind === 'profile' && back.device === 'Teensy MIDI' && back.macros.length === 1 && back.profile.bindings.some((b) => b.name === 'Red'),
     'export → import keeps the rules, names and the macros they use');
  const all = importJson(exportAll(r.eng.store));
  ok(all?.kind === 'all' && !!all.store.devices['Teensy MIDI'], 'export everything → import');
  ok(loadStore(saveStoreText(r.eng.store)).devices['Teensy MIDI'].bindings.length === 7, 'saved store loads back');
  ok(loadStore('garbage{').v === 1 && loadStore(null).macros.length === 0, 'an unreadable store is a fresh one');
  ok(importJson('{"kind":"vibesdr-controller","v":1,"profile":{"bindings":[{"src":"cc:1:1","target":"<script>"}]}}') === null, 'a hostile target id is refused');
  ok(importJson('{"kind":"vibesdr-controller","v":1,"profile":{"bindings":[{"src":"rm -rf","target":"tune"}]}}') === null, 'a bad control key is refused');
  ok(checkBinding({ src: 'cc:1:1', target: 'tune', dir: 2 }) === null && checkBinding({ src: 'cc:1:1', target: 'tune', when: 'mode:usb' })?.when === 'mode:usb', 'binding fields checked');
  ok(r.saved.length > 0, 'changes are saved');
}

// ── identify ("what is this control mapped to?") and actionsFor's adapters ──
{
  const r = rig();
  const seen: string[] = [];
  r.eng.host.notify = (e) => { if (e.kind === 'input') seen.push(`${e.label}=${e.bindings.map((b) => b.target).join(',')}`); };
  r.eng.setBinding('d', { src: 'cc:1:16', target: 'tune', enc: 'twos' });
  r.eng.identify = true;
  r.midi('d', 0xb0, 16, 1);
  ok(seen[0] === 'CC 16 · ch 1=tune' && r.st.freq === 7_000_000, 'IDENTIFY: touching the control says what it does, and does not do it');
  r.eng.identify = false;
  const d: Detected = { dev: 'd', src: 'note:1:1', type: 'button', words: '' };
  const labels = actionsFor(d, r.reg.list()).map((a) => a.label);
  ok(['Volume: increase', 'Volume: decrease', 'Mute: on / off', 'Mute: while held', 'Mode: next', 'Mode: CW', 'Swap VFO A / B', 'Tune: up', 'Zoom: in'].every((l) => labels.includes(l)),
     'a button can be given any function (step, level, toggle, choice, press)');
}

// ── ★★ Phase 2: recording a macro from what the controls DO; hideControls kept in the profile ──
{
  const r = rig();
  r.eng.setBinding('d', { src: 'cc:1:16', target: 'mode', enc: 'twos' });
  r.eng.setBinding('d', { src: 'cc:1:7', target: 'audio:volume', enc: 'abs', takeover: 'jump' });
  r.eng.setBinding('d', { src: 'note:1:1', target: 'vfo:swap' });
  r.eng.recordStart([{ target: 'tune', op: 'raw', raw: 7_074_000 }]);
  r.midi('d', 0xb0, 16, 1); r.midi('d', 0xb0, 16, 1);                 // mode → LSB
  for (const v of [10, 40, 90]) r.midi('d', 0xb0, 7, v);              // a fader swept: ONE step, its final value
  r.midi('d', 0x90, 1, 100);
  const steps = r.eng.recordStop();
  eq(steps.map((x) => `${x.target}:${x.op}:${x.option ?? x.v ?? x.raw ?? ''}`),
     ['tune:raw:7074000', 'mode:option:LSB', 'audio:volume:set:0.709', 'vfo:swap:press:'],
     'a recorded macro keeps where each control ENDED (the mode it chose, the fader once at its final value), in order');
  ok(r.eng.recordingSteps === null, 'recording stops');
  const back = importJson(JSON.stringify({ kind: 'vibesdr-controller', v: 1, profile: { bindings: [], hideControls: true, outputOn: true } }));
  ok(back?.kind === 'profile' && back.profile.hideControls === true && back.profile.outputOn === true, 'HIDE and the screen switch travel with a profile');
}

// ── ★★ 12-12 a MIDI FINE BUTTON (vfo:fine): HOLD (while held) or TOGGLE (press on, press off); the 'tune' wheel then steps
//    fine — one FINE state with the key / double tap / SELECT (fineBySpeed FineLatch). No fine by speed: a slow wheel is the step.
{
  let clock = 50_000;
  const log: string[] = [];
  const latch = new FineLatch();
  const reg = new TargetRegistry(() => clock);
  // as web controllers.ts / the app's SDRScreen register them
  reg.register({ id: 'tune', label: 'Tune', category: 'TUNING', kind: 'step', radio: true,
    step: (k) => { log.push(`${latch.on(clock) ? 'fine' : 'tune'} ${k}`); } });
  reg.register({ id: 'vfo:fine', label: 'FINE tuning', category: 'TUNING', kind: 'toggle',
    get: () => (latch.on(clock) ? 1 : 0), set: (v) => latch.latch(v >= 0.5) });
  const eng = new CtlEngine({ registry: reg, gate: () => true });
  eng.setBinding('d', { src: 'cc:1:16', target: 'tune', enc: 'twos' });
  eng.setBinding('d', { src: 'note:1:40', target: 'vfo:fine', mode: 'momentary' });   // HOLD
  eng.setBinding('d', { src: 'note:1:41', target: 'vfo:fine', mode: 'toggle' });      // TOGGLE
  const cc = (v: number, gap: number) => { clock += gap; eng.input({ dev: 'd', midi: [0xb0, 16, v] }, clock); };
  const down = (note: number) => { clock += 100; eng.input({ dev: 'd', midi: [0x90, note, 100] }, clock); };
  const up = (note: number) => { clock += 100; eng.input({ dev: 'd', midi: [0x80, note, 0] }, clock); };
  for (let i = 0; i < 3; i++) cc(1, 400);
  eq(log, ['tune 1', 'tune 1', 'tune 1'], 'no FINE button: a SLOW wheel steps the step (no fine by speed any more)');
  log.length = 0;
  down(40); cc(1, 400); cc(1, 400); cc(127, 40);
  eq(log, ['fine 1', 'fine 1', 'fine -1'], 'HOLD: while the FINE button is held, the wheel steps fine (any speed)');
  up(40); log.length = 0; cc(1, 400);
  eq(log, ['tune 1'], 'HOLD: let go — the wheel steps the step again');
  log.length = 0;
  down(41); up(41); clock += 60_000; cc(1, 400); cc(1, 400);
  eq(log, ['fine 1', 'fine 1'], 'TOGGLE: one press — FINE stays on (a minute later too) until pressed again');
  down(41); up(41); log.length = 0; cc(1, 400);
  eq(log, ['tune 1'], 'TOGGLE: pressed again — off');
  const det: Detected = { dev: 'd', src: 'note:1:42', type: 'button', words: 'Button 42 pressed' } as Detected;
  const qs = quickActions(det, reg).filter((a) => a.target === 'vfo:fine');
  ok(qs.some((a) => a.mode === 'toggle' && a.label === 'FINE tuning: on / off') && qs.some((a) => a.mode === 'momentary' && a.label === 'FINE tuning: while held'),
    `a button's short list offers FINE as TOGGLE and HOLD (${qs.map((a) => a.label).join(' · ')})`);
}

console.log(`\n${n - fails}/${n} passed`);
if (fails) { console.log(`${fails} FAILED`); process.exit(1); }
