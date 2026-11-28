// test_app_controllers.ts — ★★★ beta98 the APP's controller layer (src/services/appControllers.ts) on the shared engine,
// with a FAKE native MIDI module (modules/vibe-midi's shape) and a fake store: plug and play (Sloper's Teensy preset by
// name), the screen's targets (the same ids as the web page), the ASK TO TUNE gate, an unknown device offered, the store
// saved and read back, the wizard through the app's instance, the screen output only when ON.
import { createAppControllers, type MidiNative } from '../src/services/appControllers';
import { VIBESDR_DISPLAY } from '../src/utils/controllers/output';

let fails = 0, n = 0;
const ok = (c: boolean, what: string) => { n++; console.log(`  ${c ? 'ok  ' : 'FAIL'} ${what}`); if (!c) fails++; };
const sleep = (ms: number) => new Promise((r) => setTimeout(r, ms));
console.log('test_app_controllers');

function fakeNative() {
  const ls = new Map<string, ((e: any) => void)[]>();
  const sent: [string, number[]][] = [];
  let started = 0;
  const devs = [{ name: 'Teensy MIDI', input: true, output: true }];
  const nat: MidiNative = {
    start: () => { started++; },
    stop: () => {},
    send: (d, b) => { sent.push([d, b]); return true; },
    devices: () => devs,
    addListener: (ev, f) => { const l = ls.get(ev) ?? []; l.push(f); ls.set(ev, l); return { remove: () => { ls.set(ev, (ls.get(ev) ?? []).filter((x) => x !== f)); } }; },
  };
  const emit = (ev: string, e: unknown) => (ls.get(ev) ?? []).forEach((f) => f(e));
  return { nat, emit, sent, devs, started: () => started };
}
function fakeKv(init: Record<string, string> = {}) {
  const m = new Map(Object.entries(init));
  return { m, getItem: async (k: string) => m.get(k) ?? null, setItem: async (k: string, v: string) => { m.set(k, v); } };
}

(async () => {
  const f = fakeNative();
  const kv = fakeKv();
  const ac = createAppControllers(f.nat, kv);
  await ac.ready;
  ok(ac.supported && !ac.started && f.started() === 0, 'nothing runs until CONNECT (or an earlier session connected)');
  let freq = 0, locked = false, nudges = 0, mode = 'wfm';
  const modes = ['wfm', 'nfm', 'am', 'usb'];
  ac.registerTargets([
    { id: 'tune', label: 'Tune', category: 'TUNING', kind: 'step', radio: true, step: (k) => { freq += k; } },
    { id: 'tune:coarse', label: 'Tune fast', category: 'TUNING', kind: 'step', radio: true, step: (k) => { freq += k * 10; } },
    { id: 'mode', label: 'Mode', category: 'MODE', kind: 'choice', radio: true, options: () => modes.map((m) => m.toUpperCase()),
      get: () => modes.indexOf(mode), set: (i) => { mode = modes[i]; } },
  ]);
  ac.host.askGate = () => { if (locked) { nudges++; return true; } return false; };
  ac.start();
  ok(ac.started && f.started() === 1, 'CONNECT starts the native side once');
  ok(!!ac.engine.store.devices['Teensy MIDI']?.bindings.length, "Sloper's Teensy got its preset by name — no setup");
  f.emit('onMidi', { device: 'Teensy MIDI', data: [0xb0, 35, 127] });
  await sleep(300);
  f.emit('onMidi', { device: 'Teensy MIDI', data: [0xb0, 36, 127] });
  await sleep(300);
  f.emit('onMidi', { device: 'Teensy MIDI', data: [0xb0, 46, 127] });
  ok(freq === 10, `CC 35 up, CC 36 down, CC 46 ×10 → the app's tune targets (${freq})`);
  locked = true;
  f.emit('onMidi', { device: 'Teensy MIDI', data: [0xb0, 35, 127] });
  ok(freq === 10 && nudges === 1, 'a locked dial: ASK TO TUNE nudged, nothing tuned');
  locked = false;
  // an unknown device
  let offered = '';
  ac.onOffer((d) => { offered = d; });
  f.emit('onMidi', { device: 'Mystery Box', data: [0x90, 60, 100] });
  ok(offered === 'Mystery Box', 'an unknown controller is offered ("New controller found … Set it up?")');
  // the wizard through the app instance
  ac.wizard.begin(null);
  f.emit('onMidi', { device: 'Mystery Box', data: [0x90, 61, 100] });
  ok(ac.wizard.step === 'assign', 'MAP A CONTROL: a press is detected at once');
  const a = ac.wizard.actions('mode').flatMap(([, l]) => l).find((x) => x.label === 'Mode: USB');
  ac.wizard.assign(a!);
  f.emit('onMidi', { device: 'Mystery Box', data: [0x90, 61, 100] });
  ok(mode === 'usb', 'the rule it made works: IF Button … THEN Mode: USB');
  await sleep(20);
  ok((kv.m.get('vibe.controllers') ?? '').includes('Mystery Box'), 'the store is saved');
  ok(kv.m.get('vibe.midiWanted') === '1', '…and that MIDI was connected (next launch starts it quietly)');
  // the screen: only when ON
  await sleep(250);
  ok(!f.sent.some(([, b]) => b[0] === 0xf0), 'no screen SysEx while the screen is OFF');
  const p = ac.engine.profile('Teensy MIDI'); p.outputOn = true; p.output = VIBESDR_DISPLAY; ac.engine.setProfile('Teensy MIDI', p);
  ac.host.outputState = () => ({ freq: 7074000, freqText: '7.074.000', mode: 'USB' });
  ac.startOutput();
  await sleep(250);
  ok(f.sent.some(([d, b]) => d === 'Teensy MIDI' && b[0] === 0xf0 && b[4] === 0x10), 'ON: the VibeSDR display protocol goes to its screen');
  ac.stop();
  // read back in a new instance
  const kv2 = fakeKv(Object.fromEntries(kv.m));
  const f2 = fakeNative();
  const ac2 = createAppControllers(f2.nat, kv2);
  await ac2.ready; await sleep(20);
  ok(!!ac2.engine.store.devices['Mystery Box']?.bindings.length && f2.started() === 1, 'a new launch reads the rules back and reconnects by itself');
  ac2.stop();
  // ── ★★ Phase 2: pads and keys learn too; learnt buttons override the default scheme for that pad only ──
  {
    const f3 = fakeNative(); const ac4 = createAppControllers(f3.nat, fakeKv()); await ac4.ready;
    let tuned = 0, swaps = 0;
    ac4.registerTargets([
      { id: 'tune', label: 'Tune', category: 'TUNING', kind: 'step', radio: true, step: (k) => { tuned += k; } },
      { id: 'vfo:swap', label: 'Swap', category: 'VFO', kind: 'press', press: () => { swaps++; } },
    ]);
    // Sloper's wheel arrives as pad buttons: START (bit 1024, index 9) right, SELECT (bit 2048, index 8) left
    ac4.engine.setBinding('pad:Sloper', { src: 'btn:9', target: 'tune', mode: 'up' });
    ac4.engine.setBinding('pad:Sloper', { src: 'btn:8', target: 'tune', mode: 'down' });
    const pass = ac4.padReport({ id: 'Sloper', b: 1024 | 16 });       // START (learnt) + south (not learnt)
    ok(tuned === 1 && pass !== null && pass.b === 16, `a learnt pad button tunes and is MASKED from the default scheme; south passes on (b=${pass?.b})`);
    ac4.padReport({ id: 'Sloper', b: 0 });
    const other = ac4.padReport({ id: 'Another pad', b: 1024 });
    ok(other?.b === 1024 && tuned === 1, 'another pad: its START is still the default scheme’s');
    let t0 = 0;
    for (let i = 0; i < 12; i++) { ac4.padReport({ id: 'Sloper', b: 2048 }); await sleep(4); ac4.padReport({ id: 'Sloper', b: 0 }); await sleep(4); }
    t0 = tuned;
    ok(t0 < -13, `SELECT pressed fast tunes down faster (12 presses: ${t0 - 1} steps)`);
    // the wizard listening: the whole report is dropped (nothing else acts)
    ac4.wizard.begin(null);
    ok(ac4.padReport({ id: 'Sloper', b: 16 }) === null && ac4.wizard.step === 'assign', 'while learning, the pad acts on nothing else and the press is learnt');
    ac4.wizard.assign({ target: 'vfo:swap', label: 'Swap', category: 'VFO' });
    ac4.padReport({ id: 'Sloper', b: 0 }); ac4.padReport({ id: 'Sloper', b: 16 });
    ok(swaps === 1, 'IF Button 0 is pressed THEN Swap VFO');
    // keys
    ac4.engine.setBinding('keyboard', { src: 'key:F5', target: 'vfo:swap' });
    ok(ac4.keyIn('F5', true, false) && swaps === 2, 'a learnt key acts and is the controller layer’s');
    ok(!ac4.keyIn('ArrowUp', true, false), 'an unlearnt key stays the default scheme’s');
    ok(!ac4.keyIn('F5', true, true), 'typing in a field is never taken');
    // sticks as a tuning knob: an axis pair learnt → the default jog no longer sees those axes
    ac4.engine.setBinding('pad:Sloper', { src: 'axes:0,1', target: 'tune', enc: 'pair', accel: false });
    const st = ac4.padReport({ id: 'Sloper', b: 0, lx: 0.9, ly: 0.1 });
    ok(st?.lx === 0 && st?.ly === 0, 'a learnt stick is centred for the default scheme (no double tuning)');
    // hide hook
    let hid = '';
    ac4.setHideHook((d) => { hid = d; });
    ac4.padReport({ id: 'Sloper', b: 1024 }); ac4.padReport({ id: 'Sloper', b: 0 });
    ok(hid === 'pad:Sloper', 'a controller action tells the screen (it hides its controls if that device asks)');
    // recording a macro from the controller's actions
    ac4.engine.recordStart();
    ac4.padReport({ id: 'Sloper', b: 16 }); ac4.padReport({ id: 'Sloper', b: 0 });
    const steps = ac4.engine.recordStop();
    ok(steps.length === 1 && steps[0].target === 'vfo:swap', 'RECORD in the app: the controller’s actions become the macro');
    ac4.stop();
  }
  // ── ★★ Phase 2 Bluetooth MIDI: paired BLE-MIDI controllers are opened at start, only where the app may ──
  {
    for (const [state, want] of [['ok', 1], ['undeclared', 0], ['denied', 0]] as const) {
      const fb = fakeNative(); let opened = 0;
      (fb.nat as any).bluetoothState = () => state; (fb.nat as any).openBluetooth = () => { opened++; return 1; };
      const acb = createAppControllers(fb.nat, fakeKv()); await acb.ready; acb.start();
      ok(opened === want && acb.bluetooth === state, `Bluetooth ${state}: paired BLE-MIDI ${want ? 'opened' : 'left alone (no dead control)'}`);
      acb.stop();
    }
  }
  // ── ★★ Bluetooth MIDI asked JUST IN TIME, once: granted / refused / undeclared ──
  {
    const mk = (state: string) => { const fb = fakeNative(); const o = { state, opened: 0 };
      (fb.nat as any).bluetoothState = () => o.state; (fb.nat as any).openBluetooth = () => { o.opened++; return 1; }; return { fb, o }; };
    { const { fb, o } = mk('denied'); const kvb = fakeKv(); const a = createAppControllers(fb.nat, kvb); await a.ready; a.start();
      ok(o.opened === 0, 'start never asks for Bluetooth (just in time only)');
      let asked = 0;
      const r = await a.ensureBluetooth(async () => { asked++; o.state = 'ok'; return true; });
      ok(r === 'on' && asked === 1 && o.opened === 1, 'GRANTED: the prompt once, then the paired BLE-MIDI controllers are opened');
      a.stop(); }
    { const { fb, o } = mk('denied'); const kvb = fakeKv(); const a = createAppControllers(fb.nat, kvb); await a.ready; a.start();
      let asked = 0;
      const r1 = await a.ensureBluetooth(async () => { asked++; return false; });
      const r2 = await a.ensureBluetooth(async () => { asked++; return false; });
      ok(r1 === 'refused' && r2 === 'refused' && asked === 1 && o.opened === 0, 'REFUSED: asked once only, Bluetooth stays off (the card says so)');
      fb.emit('onMidi', { device: 'Teensy MIDI', data: [0xb0, 35, 127] });
      ok(!!a.engine.store.devices['Teensy MIDI']?.bindings.length, '…and USB MIDI still works (the Teensy got its preset)');
      a.stop(); }
    { const { fb } = mk('undeclared'); const a = createAppControllers(fb.nat, fakeKv()); await a.ready; a.start();
      let asked = 0;
      ok(await a.ensureBluetooth(async () => { asked++; return true; }) === 'unavailable' && asked === 0, 'UNDECLARED: never prompts');
      a.stop(); }
    { const { fb } = mk('native'); const a = createAppControllers(fb.nat, fakeKv()); await a.ready;
      ok(await a.ensureBluetooth(async () => true) === 'native', 'iOS / Mac: nothing to ask (paired BLE MIDI is a CoreMIDI source)'); }
  }
  // no native module (Expo Go / the web build of the app)
  const ac3 = createAppControllers(null, fakeKv());
  ac3.start();
  ok(!ac3.supported && !ac3.started, 'no native MIDI: not supported, nothing started (the card draws no MIDI control)');
  console.log(`\n${n - fails}/${n} passed`);
  process.exit(fails ? 1 : 0);
})();
