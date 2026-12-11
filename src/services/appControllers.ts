/**
 * ★★★ CONTROLLERS IN THE APP (beta98) — the same engine, registry, wizard, presets and output templates as the web page
 * (src/utils/controllers/), fed by the app's native MIDI module (modules/vibe-midi: CoreMIDI on iPhone / iPad / Mac,
 * android.media.midi). The receiver screen registers its targets (SDRScreen useControllerTargets); the Controllers card
 * (src/components/ControllersCard.tsx) draws the wizard and the controls list.
 *
 *  ★ PLUG AND PLAY: a device whose name matches a preset (Sloper's "Teensy MIDI") gets it at once, no setup; an unknown
 *    one is offered ("New controller found … Set it up?") through onOffer.
 *  ★ THE SHARED DIAL: every radio target asks the screen's askGate (a locked dial nudges ASK TO TUNE; nothing sent).
 *  ★ Nothing runs until MIDI is started (the card's CONNECT, or an earlier session that connected): no native client,
 *    no timers. The output pump only for a device whose screen / lights are switched ON.
 *
 * createAppControllers() is the factory (tested by scripts/test_app_controllers.ts with a fake native module and a
 * fake store); appControllers() is the app's one instance.
 */
import { TargetRegistry, type Target } from '../utils/controllers/targets';
import { CtlEngine, loadStore, saveStoreText, type CtlStore, type EngineEvent } from '../utils/controllers/engine';
import { LearnWizard } from '../utils/controllers/wizard';
import { OutputPump, deriveLines, type OutputState } from '../utils/controllers/output';
import { presetFor, presetProfile } from '../utils/controllers/presets';
import { parseFineSens, FINE_SENS_DEFAULT, type FineSens } from '../utils/fineBySpeed';
import { EncoderFine } from '../utils/controllers/encoderFine';

export interface MidiNative {
  start(): void;
  stop(): void;
  send(device: string, bytes: number[]): boolean;
  devices(): { name: string; input: boolean; output: boolean }[];
  bluetoothState?(): string;
  openBluetooth?(): number;
  addListener(event: string, f: (e: any) => void): { remove(): void };
}
export interface KV { getItem(k: string): Promise<string | null>; setItem(k: string, v: string): Promise<void> }

export interface AppCtlHost {
  /** The screen's ASK TO TUNE gate: true = locked (it has nudged). Set by the receiver screen. */
  askGate: (() => boolean) | null;
  cond: ((when: string) => boolean) | null;
  outputState: (() => OutputState) | null;
}

const STORE_KEY = 'vibe.controllers';
const MIDI_WANTED = 'vibe.midiWanted';
const BT_ASKED = 'vibe.midiBtAsked';

export function createAppControllers(native: MidiNative | null, kv: KV, now: () => number = () => Date.now()) {
  const registry = new TargetRegistry(now);
  const host: AppCtlHost = { askGate: null, cond: null, outputState: null };
  const subs = new Set<() => void>();
  const offerSubs = new Set<(dev: string) => void>();
  const notify = () => subs.forEach((f) => { try { f(); } catch { /* a listener's fault */ } });
  let lastInput: { dev: string; src: string; at: number; text?: string } | null = null;
  const engine = new CtlEngine({
    registry,
    gate: () => !(host.askGate?.() ?? false),
    cond: (w) => host.cond?.(w) ?? false,
    send: (dev, b) => { native?.send(dev, b); },
    save: (s) => { void kv.setItem(STORE_KEY, saveStoreText(s)).catch(() => {}); },
    notify: (e: EngineEvent) => { if (e.kind === 'input') lastInput = { dev: e.dev, src: e.src, at: now() }; notify(); },
  });
  const wizard = new LearnWizard(engine, registry);
  wizard.onChange = () => { kick(); notify(); };
  let started = false;
  let devices: { name: string; input: boolean; output: boolean }[] = [];
  const offered = new Set<string>();
  const pumps = new Map<string, OutputPump>();
  let tick: ReturnType<typeof setInterval> | null = null;
  let outT: ReturnType<typeof setInterval> | null = null;
  let subsNative: { remove(): void }[] = [];
  const ready = kv.getItem(STORE_KEY).then((t) => { engine.store = loadStore(t); registry.invalidate(); notify(); }).catch(() => {});

  function kick() {
    if (tick || !engine.busy()) return;
    tick = setInterval(() => {
      engine.tick(now());
      if (!engine.busy()) { clearInterval(tick!); tick = null; }
      notify();
    }, 50);
  }

  function plugged(dev: string) {
    if (engine.hasProfile(dev) || offered.has(dev)) return;
    const p = presetFor(dev);
    offered.add(dev);
    if (p) { engine.setProfile(dev, presetProfile(p)); startOutput(); notify(); return; }
  }

  function onMidi(e: { device: string; data: number[] }) {
    if (!e || !Array.isArray(e.data)) return;
    const used = engine.input({ dev: e.device, midi: e.data }, now());
    kick();
    if (used && !engine.capture && !engine.identify) hideHook?.(e.device);
    if (!used && !engine.hasProfile(e.device) && !offered.has(e.device)) { offered.add(e.device); offerSubs.forEach((f) => f(e.device)); }
  }

  function start() {
    if (started || !native) return;
    started = true;
    subsNative = [
      native.addListener('onMidi', onMidi),
      native.addListener('onDevices', (e: { devices: typeof devices }) => { devices = e?.devices ?? []; devices.forEach((d) => d.input && plugged(d.name)); startOutput(); notify(); }),
    ];
    native.start();
    try { devices = native.devices(); devices.forEach((d) => d.input && plugged(d.name)); } catch { /* none yet */ }
    // ★★ Phase 2 BLUETOOTH MIDI (Android): open the PAIRED BLE-MIDI controllers too — only where the app may (the state
    //    says; iOS / Mac list them as ordinary CoreMIDI sources already)
    try { if (native.bluetoothState?.() === 'ok') native.openBluetooth?.(); } catch { /* none */ }
    void kv.setItem(MIDI_WANTED, '1').catch(() => {});
    startOutput();
    notify();
  }
  function stop() {
    if (!started || !native) return;
    started = false;
    subsNative.forEach((s) => s.remove()); subsNative = [];
    native.stop();
    if (outT) { clearInterval(outT); outT = null; }
  }

  function startOutput() {
    const any = Object.entries(engine.store.devices).some(([d, p]) => p.outputOn && devices.some((x) => x.name === d && x.output));
    if (any && !outT) outT = setInterval(outFrame, 100);
    if (!any && outT) { clearInterval(outT); outT = null; }
  }
  function outFrame() {
    let st: OutputState | null = null;
    for (const [dev, p] of Object.entries(engine.store.devices)) {
      if (!p.outputOn || !devices.some((x) => x.name === dev && x.output)) continue;
      st ??= deriveLines({ ...(host.outputState?.() ?? {}), layer: engine.layer });
      for (const m of engine.feedback(dev)) native?.send(dev, m);
      if (!p.output) continue;
      let pump = pumps.get(dev);
      if (!pump || pump.tpl !== p.output) { pump = new OutputPump(p.output); pumps.set(dev, pump); }
      for (const m of pump.frame(st, now())) native?.send(dev, m);
    }
  }

  // ── ★★ Phase 2: GAME CONTROLLERS AND KEYS learn too (hardwareKeys calls these before its own scheme) ──
  /** The pad's buttons by POSITION (padActions PAD_BIT) → the Gamepad API's standard indices, so a profile made on
   *  the web page (btn:9 = START) means the same button here. */
  const PAD_INDEX: [number, number][] = [[16, 0], [32, 1], [64, 2], [128, 3], [256, 4], [512, 5], [2048, 8], [1024, 9], [1, 12], [2, 13], [4, 14], [8, 15]];
  const padWas = new Map<string, number>();
  /**
   * One pad report. Learnt buttons and axes are this layer's; the rest goes on to the default scheme (PadMapper).
   * Returns null = drop the whole report (the wizard is listening), else the report with the owned buttons masked out
   * and the owned sticks centred.
   */
  function padReport<R extends { id: string; b?: number; lx?: number; ly?: number; rx?: number; ry?: number; gone?: boolean }>(r: R): R | null {
    const dev = `pad:${r.id}`;
    const b = r.gone ? 0 : r.b ?? 0;
    const was = padWas.get(dev) ?? 0;
    padWas.set(dev, b);
    const listening = !!engine.capture || engine.identify;
    const p = engine.store.devices[dev];
    if (!listening && !p?.bindings.length && scanning !== dev) return r;
    const t = now();
    let mask = 0;
    for (const [bit, idx] of PAD_INDEX) {
      const src = `btn:${idx}`;
      const d = !!(b & bit);
      if (d !== !!(was & bit)) { const used = engine.input({ dev, button: src, down: d }, t); if (used && d && !listening) hideHook?.(dev); }
      if (engine.owns(dev, src)) mask |= bit;
    }
    const axes = [r.lx ?? 0, r.ly ?? 0, r.rx ?? 0, r.ry ?? 0];
    const bound = engine.boundAxes(dev);
    if (listening || bound.size || scanning === dev) engine.input({ dev, axes }, t);
    kick(); notify();
    if (listening) return null;
    const out = { ...r, b: b & ~mask };
    if (bound.has(0) || bound.has(1)) { out.lx = 0; out.ly = 0; }
    if (bound.has(2) || bound.has(3)) { out.rx = 0; out.ry = 0; }
    return out;
  }
  /** A hardware key (VibeKeyWindow's DOM name). True = a learnt key or the wizard listening: the default scheme skips it. */
  function keyIn(key: string, down: boolean, typing: boolean): boolean {
    if (typing || !key) return false;
    if (engine.capture && (key === 'Escape' || key === 'Backspace')) return false;   // ★ the way out of the wizard stays
    const src = `key:${key.replace(/[^\w.,\-+=<>/\\;'\[\]`#]/g, '').slice(0, 24) || 'Unknown'}`;
    if (!engine.owns('keyboard', src)) return false;
    if (down) { const used = engine.input({ dev: 'keyboard', button: src, down: true }, now()); if (used && !engine.capture) hideHook?.('keyboard'); kick(); }
    else engine.input({ dev: 'keyboard', button: src, down: false }, now());
    notify();
    return true;
  }
  let scanning: string | null = null;
  let hideHook: ((dev: string) => void) | null = null;

  /** Register the screen's targets; returns the unregister. */
  function registerTargets(ts: Target[]): () => void {
    const offs = ts.map((t) => registry.register(t));
    return () => offs.forEach((f) => f());
  }

  /* ★★ 12-11 FINE BY SPEED: a wheel on 'Tune' turned slowly steps a tenth of the step (the screen's 'tune' target asks
   *  wheelFineNow). How slow counts: the card's SLOW WHEEL = FINE — one setting for every controller on this device. */
  const WHEEL_FINE_KEY = 'vibe.wheelFine';
  let wheelFine: FineSens = FINE_SENS_DEFAULT;
  const encFine = new EncoderFine();
  void kv.getItem(WHEEL_FINE_KEY).then((v) => { wheelFine = parseFineSens(v); }).catch(() => {});

  // ★ An earlier session connected: start again quietly (no prompt exists on iOS / Android for USB MIDI)
  void kv.getItem(MIDI_WANTED).then((v) => { if (v === '1') { void ready.then(start); } }).catch(() => {});

  return {
    registry, engine, wizard, host, ready,
    get supported() { return !!native; },
    get started() { return started; },
    get devices() { return devices; },
    get lastInput() { return lastInput; },
    /**
     * ★★ BLUETOOTH MIDI, JUST IN TIME (Android 12+ asks for BLUETOOTH_CONNECT — never at app start; the Controllers card
     * calls this when it connects MIDI, with `request` = the system prompt and its plain reason). Asked ONCE: a refusal
     * is remembered and USB MIDI goes on working; the card then says Bluetooth MIDI is off.
     * → 'on' (paired controllers opened) · 'refused' · 'off' (Bluetooth switched off) · 'native' (iOS / Mac: nothing to
     *   ask) · 'unavailable' (no BLE / no MIDI / not declared).
     */
    async ensureBluetooth(request: () => Promise<boolean>): Promise<'on' | 'refused' | 'off' | 'native' | 'unavailable'> {
      let st = '';
      try { st = native?.bluetoothState?.() ?? ''; } catch { st = ''; }
      if (st === 'native') return 'native';
      if (st === 'off') return 'off';
      if (st === 'ok') { try { native?.openBluetooth?.(); } catch { /* */ } return 'on'; }
      if (st !== 'denied') return 'unavailable';
      const asked = await kv.getItem(BT_ASKED).catch(() => null);
      if (asked === '1') return 'refused';
      await kv.setItem(BT_ASKED, '1').catch(() => {});
      let granted = false;
      try { granted = await request(); } catch { granted = false; }
      if (!granted) return 'refused';
      try { if (native?.bluetoothState?.() === 'ok') { native?.openBluetooth?.(); return 'on'; } } catch { /* */ }
      return 'refused';
    },
    /** 'ok' / 'undeclared' / 'denied' / 'off' / 'none' (Android) · 'native' (iOS / Mac) · '' (no module). */
    get bluetooth() { try { return native?.bluetoothState?.() ?? ''; } catch { return ''; } },
    start, stop, startOutput, registerTargets, kick, padReport, keyIn,
    get wheelFine() { return wheelFine; },
    setWheelFine(v: FineSens) { wheelFine = v; void kv.setItem(WHEEL_FINE_KEY, v).catch(() => {}); notify(); },
    /** ★★ 12-11 the 'tune' wheel's step of n, turned: fine now? (fineBySpeed EncoderFine — rate + hysteresis) */
    wheelFineNow(n: number): boolean { return encFine.feed(n, now(), wheelFine); },
    /** The controls list is filling for this device ("Move every control once"): its pad inputs are listened to. */
    setScanning(dev: string | null) { scanning = dev; },
    /** ★ Phase 2: the receiver screen hides its controls while a controller with hideControls drives. */
    setHideHook(f: ((dev: string) => void) | null) { hideHook = f; },
    snapshot: () => saveStoreText(engine.store),
    restore: (s: string) => { engine.store = loadStore(s); engine.host.save?.(engine.store); registry.invalidate(); notify(); },
    subscribe(f: () => void) { subs.add(f); return () => { subs.delete(f); }; },
    onOffer(f: (dev: string) => void) { offerSubs.add(f); return () => { offerSubs.delete(f); }; },
  };
}

export type AppControllers = ReturnType<typeof createAppControllers>;
let inst: AppControllers | null = null;

/** The app's one instance (lazily: the native module and storage are only touched on first use). */
export function appControllers(): AppControllers {
  if (inst) return inst;
  // eslint-disable-next-line @typescript-eslint/no-var-requires
  const native = (require('../../modules/vibe-midi').default ?? null) as MidiNative | null;
  // eslint-disable-next-line @typescript-eslint/no-var-requires
  const AsyncStorage = require('@react-native-async-storage/async-storage').default as KV;
  inst = createAppControllers(native, AsyncStorage);
  return inst;
}

// ── The card's open / close (mounted at the root, like the controller guide) ──
const cardSubs = new Set<(open: boolean, dev?: string) => void>();
export function openControllersCard(dev?: string) { cardSubs.forEach((f) => f(true, dev)); }
export function addControllersCardListener(f: (open: boolean, dev?: string) => void): { remove(): void } {
  cardSubs.add(f);
  return { remove: () => { cardSubs.delete(f); } };
}

export type { CtlStore };
