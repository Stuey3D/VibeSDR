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
  // no native module (Expo Go / the web build of the app)
  const ac3 = createAppControllers(null, fakeKv());
  ac3.start();
  ok(!ac3.supported && !ac3.started, 'no native MIDI: not supported, nothing started (the card draws no MIDI control)');
  console.log(`\n${n - fails}/${n} passed`);
  process.exit(fails ? 1 : 0);
})();
