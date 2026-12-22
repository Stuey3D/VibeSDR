/**
 * useDeepLinks — cold/warm-start wiring for `vibesdr://` links.
 *
 * Mounted once at the app root. Handles both entry points:
 *   - cold start: Linking.getInitialURL() (app launched by the link)
 *   - warm start: Linking 'url' event (app already running)
 *
 * A link that arrives before the app is ready (fonts/splash/init) is queued and
 * drained once `ready` flips true, so we never navigate mid-splash. Duplicate
 * deliveries (Android fires both getInitialURL and the event on some launch
 * paths) are de-duped within a short window.
 */

import { allocProbeRun } from '../services/allocProbe';
import { useEffect, useRef } from 'react';
import { Linking, NativeModules, ToastAndroid, Platform, Settings } from 'react-native';
import { CommonActions } from '@react-navigation/native';
import * as FileSystem from 'expo-file-system/legacy';
import { renderTraceRun } from '../utils/renderTrace';
import AsyncStorage from '@react-native-async-storage/async-storage';

import { navigationRef } from '../../App';
import { getViewMode } from '../services/viewMode';
import { parseVibeSdrUrl, resolveRequest, type ResolvedTarget } from './DeepLinkHandler';
import { parseSdrUrl } from './SdrLinkHandler';
import { markDeepLinkActive, markInitialLinkChecked } from './deepLinkState';
import { parseUrlStrict, SERVER_SCHEMES } from '../utils/safeUrl';
import { appAlert } from '../components/AppAlert';
import { NATIVE_METERS } from '../components/nativeMetersOn';
import { GPU_METERS_OK } from '../components/native/GpuMeters';
import { nativeMeterAvailable } from '../services/nativeMeter';
import { tuneTraceJson } from '../services/tuneTrace';   // ★ 12-18 TEST HOOK
import { jsPriorityState, setJsPriorityEnabled } from '../services/jsPriority';

/** ★ 12-17 the one-shot test link taken from lsv_dev_open_url this launch (null = none) — see the cold-start probe. */
let devUrl: string | null = null;

function toast(msg: string) {
  if (Platform.OS === 'android') ToastAndroid.show(msg, ToastAndroid.LONG);
  else appAlert('VibeSDR', msg);
}

/**
 * Reset the stack to the picker with an `autoSpy` param — the picker's effect
 * runs connectSpy() (which pushes the SDR screen itself once the native shim
 * answers). We deliberately do NOT synthesise a ResolvedTarget: the resolve
 * pipeline rejects non-URL backends, and the SpyServer nav params only exist
 * after the shim starts. Single-route reset so a failed connect leaves the user
 * cleanly on the picker.
 */
function goToSpy(host: string, port: number) {
  if (!navigationRef.isReady()) return;
  navigationRef.dispatch(CommonActions.reset({
    index: 0,
    routes: [{ name: 'InstancePicker', params: { autoSpy: { host, port } } }],
  }));
}

/** Reset the stack to the SDR screen for a resolved target (fresh mount). */
async function goToTarget(target: ResolvedTarget) {
  if (!navigationRef.isReady()) return;
  /* ★★ A VIBESERVER GOES THROUGH THE PICKER (2026-10-16) — it owns the PIN probe and the PIN box
   *  (see RootStackParamList.linkVibe). Straight to SDR, a PIN-protected VibeServer was refused at
   *  the socket with nothing on screen to type the PIN into, on Android and iOS alike. */
  if (target.serverType === 'vibeserver') {
    navigationRef.dispatch(CommonActions.reset({
      index: 0,
      routes: [{ name: 'InstancePicker', params: {
        noAutoConnect: true,
        linkVibe: { url: target.baseUrl, name: target.instanceName,
                    freq: target.freq, mode: target.mode, zoom: target.zoom },
      } }],
    }));
    return;
  }
  const viewMode = await getViewMode();
  navigationRef.dispatch(CommonActions.reset({
    index: 1,
    routes: [
      { name: 'InstancePicker' },
      {
        name: 'SDR',
        params: {
          baseUrl:      target.baseUrl,
          instanceName: target.instanceName,
          serverType:   target.serverType,
          viewMode,
          deepLink:     true,
          initialFreq:  target.freq,
          initialMode:  target.mode,
          initialZoom:  target.zoom,
        },
      },
    ],
  }));
}

/** ★ 12-17 TEST HOOK: Hermes's sampling profiler for `seconds` after `delay`, the trace left in
 *  Documents/jsprofile.cpuprofile (overwritten each run). A release Hermes keeps the profiler off HermesInternal;
 *  spectrum_jsi.cpp offers it as __vibeJsProfile (looked up when the timer fires: the spectrum module installs it with
 *  the first waterfall). Started by lsv_dev_jsprofile at launch, or by vibesdr://dev/jsprofile?s=N on a running app
 *  (macOS keeps this app's storage closed to other processes, so a link is the only door from outside). */
/** ★ 12-21 Android: the app's EXTERNAL files folder (MainApplication makes it) — a release build's documentDirectory is
 *  closed to adb, this one is not: adb pull /sdcard/Android/data/net.vibesdr.app/files/jsprofile.cpuprofile */
const ANDROID_DEV_DIR = 'file:///storage/emulated/0/Android/data/net.vibesdr.app/files/';
function devDir(): string { return Platform.OS === 'android' ? ANDROID_DEV_DIR : (FileSystem.documentDirectory ?? ''); }
function runJsProfile(delaySec: number, seconds: number): void {
  const dir = devDir().replace(/^file:\/\//, '');
  if (!dir) return;
  const secs = Math.max(1, Math.min(60, seconds || 20));
  setTimeout(() => {
    const P = (globalThis as unknown as { __vibeJsProfile?: (cmd: string, path?: string) => boolean }).__vibeJsProfile;
    if (!P) return;
    try { P('start'); } catch { return; }
    setTimeout(() => {
      try { P('dump', decodeURIComponent(dir) + 'jsprofile.cpuprofile'); } catch { /* */ }
    }, secs * 1000);
  }, Math.max(0, delaySec) * 1000);
}

/** ★ 12-17 TEST HOOK: vibesdr://dev/heap — a Hermes HEAP SNAPSHOT (after a full GC) to Documents/heap-<n>.heapsnapshot,
 *  plus the heap's figures to heap-<n>.txt. Two of them minutes apart show what the Air & Sea + SNAP creep is keeping. */
let heapSnapN = 0;
function runHeapSnap(): void {
  const dir = decodeURIComponent(devDir().replace(/^file:\/\//, ''));
  const P = (globalThis as unknown as { __vibeJsProfile?: (cmd: string, path?: string) => unknown }).__vibeJsProfile;
  if (!dir || !P) return;
  const n = ++heapSnapN;
  try { const st = P('stats'); if (typeof st === 'string') void FileSystem.writeAsStringAsync('file://' + dir + `heap-${n}.txt`, st); } catch { /* */ }
  try { P('heap', dir + `heap-${n}.heapsnapshot`); } catch { /* */ }
}

export function useDeepLinks(ready: boolean) {
  const pending    = useRef<string | null>(null);
  const lastUrl    = useRef<string>('');
  const lastAt     = useRef<number>(0);
  const readyRef   = useRef(ready);
  readyRef.current = ready;

  // Parse → resolve → (confirm if needed) → navigate.
  const process = async (url: string) => {
    // sdr:// SpyServer links — arbitrary third-party host, opens a raw TCP
    // socket, so ALWAYS confirm (stricter than vibesdr://, which auto-connects).
    if (/^sdr:\/\//i.test(url)) {
      const t = parseSdrUrl(url);
      if (!t) { toast('Invalid SpyServer link'); return; }
      const onSDR = navigationRef.getCurrentRoute?.()?.name === 'SDR';
      appAlert(
        'Connect to SpyServer?',
        `${t.host}:${t.port}\n\nSpyServer links come from third-party sources — only connect to servers you trust.`
          + (onSDR ? '\nThis will disconnect your current session.' : ''),
        [
          { text: 'Cancel', style: 'cancel' },
          { text: 'Connect', onPress: () => goToSpy(t.host, t.port) },
        ],
      );
      return;
    }

    const req = parseVibeSdrUrl(url);
    if (!req) { toast('Invalid VibeSDR link'); return; }
    const res = await resolveRequest(req);
    if (!res.ok) { toast(res.reason); return; }

    // Cold start (nothing to interrupt) → connect directly. If we're already on
    // an SDR session, confirm before tearing it down.
    /* ★★★ A url= LINK ALWAYS ASKS, COLD START INCLUDED (security, 2026-10-03). It names an arbitrary
     *  host — a QR code, a forum post — and connecting tells that host our address and session. Only the
     *  uuid form, which can only name a server already in the directory, still connects straight away.
     *  The HOST is shown, not the link's own name for itself, as the sdr:// path already does. */
    const onSDR = navigationRef.getCurrentRoute?.()?.name === 'SDR';
    // ★ 12-17 the test hook's own link (see lsv_dev_open_url below): it came from this app's storage, not from anyone else.
    const devLink = devUrl !== null && url === devUrl;
    if (devLink) devUrl = null;
    if (req.url && devLink && !onSDR) { void goToTarget(res.target); return; }
    if (req.url) {
      const host = parseUrlStrict(res.target.baseUrl, SERVER_SCHEMES)?.host || res.target.baseUrl;
      appAlert(
        'Open server from link?',
        `${host}\n\nLinks can come from anyone — only connect to servers you trust.`
          + (onSDR ? '\nThis will disconnect your current session.' : ''),
        [
          { text: 'Cancel', style: 'cancel' },
          { text: 'Connect', onPress: () => { void goToTarget(res.target); } },
        ],
      );
    } else if (onSDR) {
      appAlert(
        'Open server from link?',
        `Connect to ${res.target.instanceName}?\nThis will disconnect your current session.`,
        [
          { text: 'Cancel', style: 'cancel' },
          { text: 'Connect', onPress: () => { void goToTarget(res.target); } },
        ],
      );
    } else {
      void goToTarget(res.target);
    }
  };

  const handle = (url: string | null) => {
    if (!url || !/^(vibesdr|sdr):\/\//i.test(url)) return;
    if (/^vibesdr:\/\/dev\/heap$/i.test(url)) { runHeapSnap(); return; }   // ★ 12-17 TEST HOOK (runHeapSnap)
    // ★ 12-17 TEST HOOK (allocProbe.ts): who allocates, N seconds → Documents/alloc.json
    const al = /^vibesdr:\/\/dev\/alloc(?:\?s=(\d+))?$/i.exec(url);
    if (al) {
      const dir = FileSystem.documentDirectory ?? '';
      allocProbeRun(Math.max(5, Math.min(120, Number(al[1]) || 30)), (o) => { if (dir) void FileSystem.writeAsStringAsync(dir + 'alloc.json', JSON.stringify(o, null, 1)); });
      return;
    }
    // ★ 12-17 TEST HOOK (runJsProfile): profile the JS now, no navigation, no prompt.
    const jp = /^vibesdr:\/\/dev\/jsprofile(?:\?s=(\d+))?$/i.exec(url);
    if (jp) { runJsProfile(0, Number(jp[1]) || 20); return; }
    /* ★★★ 12-17 FALLBACK SWITCHES for the native-everything build (iOS / Mac, the app's own NSUserDefaults, read at the next
     *  launch): vibesdr://dev/nativemeters?on=0 — the meters, auto squelch and binaural back on the JS path (on=1 = native);
     *  vibesdr://dev/nativemeters?timers=0 — JS timers no longer let the display link sleep (VibeLocalSDR.mm, VibeTimerSleepOff). */
    const nm = /^vibesdr:\/\/dev\/nativemeters\?(.*)$/i.exec(url);
    if (nm) {
      if (Platform.OS !== 'ios') return;
      for (const kv of nm[1].split('&')) {
        const [k, v] = kv.split('=');
        if (k === 'on') Settings.set({ VibeNativeMetersOff: v === '0' ? 1 : 0 });
        if (k === 'timers') Settings.set({ VibeTimerSleepOff: v === '0' ? 1 : 0 });
      }
      toast('Saved — quit and reopen VibeSDR to apply');
      return;
    }
    // ★ 12-17 TEST HOOK (S-core experiment): vibesdr://dev/qos?js=ut&eng=ut — the QoS class of the JS thread and of the
    //   spectrum engine's (ui / in / ut / def). spectrum_jsi.cpp __vibeQos; Apple only, a no-op elsewhere.
    // ★ 12-17 TEST HOOK (utils/renderTrace): which state re-renders SDRScreen — Documents/renders.json after s seconds.
    // ★ 12-17 TEST HOOK (frame gate): why spectrum frames crossed into JS over s seconds — Documents/gate.json
    const gm = /^vibesdr:\/\/dev\/gate(?:\?s=(\d+))?$/i.exec(url);
    if (gm) {
      const G = (globalThis as unknown as { __vibeSpecGateStats?: (reset?: boolean) => Record<string, number> }).__vibeSpecGateStats;
      const dir = FileSystem.documentDirectory ?? '';
      if (!G || !dir) return;
      const secs = Math.max(1, Math.min(120, Number(gm[1]) || 20));
      G(true);
      // ★ 12-17 (701: every count 0 — the gate never ran) WHY: the switch's three parts and what the clients did with it
      const diag = (): Record<string, unknown> => {
        let off: unknown = null; try { off = Settings.get('VibeNativeMetersOff') ?? null; } catch { /* none */ }
        return { nativeMeters: NATIVE_METERS, gpuMetersOk: GPU_METERS_OK, nativeMeterAvailable: nativeMeterAvailable(), settingsOff: off,
                 clients: (globalThis as unknown as { __vibeGateDiag?: unknown }).__vibeGateDiag ?? null };
      };
      setTimeout(() => {
        const json = JSON.stringify({ seconds: secs, ...G(true), ...diag() });
        if (Platform.OS === 'android') console.log('[gate] ' + json);   // ★ 12-18 a release APK's files are not readable over adb
        void FileSystem.writeAsStringAsync(dir + 'gate.json', json).catch(() => {});
      }, secs * 1000);
      return;
    }
    const rm = /^vibesdr:\/\/dev\/renders(?:\?s=(\d+))?$/i.exec(url);
    if (rm) {
      const dir = FileSystem.documentDirectory ?? '';
      if (dir) renderTraceRun(Math.max(1, Math.min(120, Number(rm[1]) || 20)),
        (json) => { void FileSystem.writeAsStringAsync(dir + 'renders.json', json).catch(() => {}); });
      return;
    }
    // ★ 12-18 TEST HOOK (services/tuneTrace): the last 2 minutes of tuning → Documents/tunetrace.json at once
    if (/^vibesdr:\/\/dev\/tunetrace\/?$/i.test(url)) {
      const dir = FileSystem.documentDirectory ?? '';
      if (dir) void FileSystem.writeAsStringAsync(dir + 'tunetrace.json', tuneTraceJson()).catch(() => {});
      return;
    }
    const qm = /^vibesdr:\/\/dev\/qos\?(.*)$/i.exec(url);
    if (qm) {
      const Q = (globalThis as unknown as { __vibeQos?: (w: string, k: string) => number }).__vibeQos;
      for (const kv of qm[1].split('&')) {
        const [k, v] = kv.split('=');
        if ((k === 'js' || k === 'eng') && v) { try { Q?.(k, v); } catch { /* */ } }
        if (k === 'auto' && v) setJsPriorityEnabled(v !== '0');   // ★★ 12-18 jsPriority on / off for an A/B
      }
      const dq = FileSystem.documentDirectory ?? '';
      if (dq) void FileSystem.writeAsStringAsync(dq + 'qos.json', JSON.stringify({ ...jsPriorityState, jsNow: (() => { try { return Q?.('', ''); } catch { return null; } })() })).catch(() => {});
      return;
    }
    const now = Date.now();
    if (url === lastUrl.current && now - lastAt.current < 2000) return; // dedup
    lastUrl.current = url;
    lastAt.current  = now;
    // A deep link now owns this launch — stop the picker auto-connecting to the
    // user's default instance (which would otherwise stomp the link's target).
    markDeepLinkActive();
    if (!readyRef.current) { pending.current = url; return; } // queue until ready
    void process(url);
  };

  // Cold start + warm-start listener. The picker blocks its default-instance
  // auto-connect until this probe answers (link or not), so ALWAYS mark it
  // checked — including on null/throw, which is the common "no link" case.
  useEffect(() => {
    Linking.getInitialURL()
      /* ★ V12 held session: a tap on "VibeSDR paused" that LAUNCHED the app (iOS had ended it while suspended) reopens
       *  that server — the note carries its vibesdr:// link (VibeHoldNotice). A suspended app tapped back simply resumes
       *  where it was, and the link is cleared without being used (cancelHoldNotice). */
      .then(async (u) => u ?? (Platform.OS === 'ios'
        ? await ((NativeModules.VibePowerModule as { takeHoldNoticeLink?: () => Promise<string | null> } | undefined)
            ?.takeHoldNoticeLink?.() ?? Promise.resolve(null)).catch(() => null)
        : null))
      /* ★ 12-17 TEST HOOK (scripts/build-ios-sim.sh — the simulator here has no window to tap a link's "Open" prompt):
       *  a one-shot link left in this app's own storage under lsv_dev_open_url is opened as if launched by it, then
       *  removed. Nothing in the app writes the key, so a user never has one. */
      .then(async (u) => {
        if (u) return u;
        // ★ 12-17 TEST HOOK, the same kind: "delay,seconds" under lsv_dev_jsprofile runs Hermes's sampling profiler for
        //   `seconds` after `delay` and leaves the trace in Documents/jsprofile.cpuprofile (what JS still does per second
        //   with the GPU renderer on). One-shot; nothing in the app writes the key.
        const prof = await AsyncStorage.getItem('lsv_dev_jsprofile').catch(() => null);
        if (prof) {
          await AsyncStorage.removeItem('lsv_dev_jsprofile').catch(() => {});
          const [d, n] = prof.split(',').map(Number);
          runJsProfile(d || 30, n || 20);
        }
        const dev = await AsyncStorage.getItem('lsv_dev_open_url').catch(() => null);
        if (dev) { await AsyncStorage.removeItem('lsv_dev_open_url').catch(() => {}); devUrl = dev; }
        return dev;
      })
      .then(handle)
      .catch(() => {})
      .finally(markInitialLinkChecked);
    const sub = Linking.addEventListener('url', (e) => handle(e.url));
    return () => sub.remove();
    // eslint-disable-next-line react-hooks/exhaustive-deps
  }, []);

  // Drain a queued link once the app reaches its ready state.
  useEffect(() => {
    if (ready && pending.current) {
      const url = pending.current;
      pending.current = null;
      void process(url);
    }
    // eslint-disable-next-line react-hooks/exhaustive-deps
  }, [ready]);
}
