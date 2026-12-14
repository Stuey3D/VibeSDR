/**
 * FaceplateContext — the faceplate settings, stored, and resolved ONCE for the whole tree.
 *
 * `useFaceplate()` is what the deck draws with (ControlsBar, DrumWheel, TunerKeys, VTSBar,
 * DecoderShell). `useFaceplateSettings()` is for whatever edits them — the CONTROL CUSTOMISATION
 * pane in MenuSheet (brief §1). Stored as `lsv_faceplate`; with nothing stored the app renders
 * exactly as it did.
 *
 * ★★ App-wide, not per server: a faceplate is the hardware in your hand, not a property of the
 *   receiver you are listening to. (Display prefs are per server; this deliberately is not.)
 * ★ Resolution is memoised on the settings object, so a meter update never re-resolves anything —
 *   the theme changes only when a setting does.
 * ★★★ TRANSPARENCY EFFECTS: until the user picks ON / OFF, the DEVICE decides (low-end detection,
 *   src/constants/transparency.ts). This file only GATHERS the signals; the decision is the pure
 *   `autoTransparency`. The theme is resolved with the EFFECTIVE value in `settings.transparency`,
 *   and the auto value is never stored — only a pick from the pane is (`setTransparency`).
 */

import React, { createContext, useCallback, useContext, useEffect, useMemo, useRef, useState,
  type ReactNode } from 'react';
import { AccessibilityInfo, AppState, NativeModules, PixelRatio, Platform } from 'react-native';
import { autoTextures, setAssetScale, TEXTURE_SCALE } from '../constants/assetDensity';
import AsyncStorage from '@react-native-async-storage/async-storage';
import { makeMutable, useSharedValue, type SharedValue } from 'react-native-reanimated';
import { LIGHT_DEFAULT_DEG } from '../constants/plateLight';
import {
  autoFrameRungs, autoWindowLate, decideLaunch, DEFAULT_SETTINGS, FACEPLATE_STORAGE_KEY, frameRateCapHz, parseSettings, resolveFaceplate, withDisplay, withText,
  withTransparency, withMotion, effectiveMotion,
  type FaceplateSettings, type MotionEffects, LIGHT_ANGLE_DEG, type FaceplateTheme, type DisplayStyle, type TextColour, type Transparency,
  type SurfaceTokens,
} from '../constants/faceplate';
import {
  autoTransparency, effectiveTransparency, parseDeviceClass, parseOsVersion,
  type AutoTransparency, type DeviceSignals,
} from '../constants/transparency';
import { installNativeTransliterator } from '../services/transliterator';
import { explainFaceplateReset, faceplateGuard, LAST_CRASHED_KEY, launchMarkOnce } from '../services/faceplateGuard';
import { readNativeDeviceClass } from '../services/deviceClass';
import {
  applyFrameRateCap, frameWatchAvailable, powerSaveOn, readMaxRefreshRate, startFrameWatch, stopFrameWatch, takeFrameWatch,
} from '../services/frameRate';
import { uiFrameCapHz, uiPanelMaxHz } from '../services/uiCadence';
import { setArtColour } from '../services/appIcon';
import { useReduceMotion } from '../hooks/useReduceMotion';

// ★ The dot-matrix / 14-segment displays transliterate non-Latin names with the platform's ICU
//   (brief §7). Installed once, when the faceplate owner loads — before any display draws.
installNativeTransliterator();

interface FaceplateContextValue {
  theme:      FaceplateTheme;
  /** ★ What is ON SCREEN: `transparency` here is the effective value (the user's pick, or the
   *  device's default while `transparencyExplicit` is false) — what the pane must show lit. */
  settings:   FaceplateSettings;
  /** The device's own default and why — the pane says so under the row until the user picks. */
  autoTransparency: AutoTransparency;
  /** ★ The panel's top refresh rate (Hz), or null until known / when the binary cannot say — the
   *  FRAME RATE row is hidden then (faceplate.ts `frameRateChoices`). */
  maxRefreshHz: number | null;
  /** ★ What FRAME RATE → AUTO is running at this session: the cap in Hz, 0 = the panel's maximum. */
  frameRateAutoHz: number;
  /** ★ What HIGH-RESOLUTION TEXTURES' AUTO chose on this device (constants/assetDensity autoTextures). */
  texturesAuto: 'high' | 'standard';
  /** A pick from the pane: ON / OFF, stored as the user's choice from then on. */
  setTransparency: (t: Transparency) => void;
  /** ★★ MOTION EFFECTS (lighting brief §3): a pick from the pane, stored as the user's from then on. The
   *  EFFECTIVE value (pick, or the OS's reduce-motion until picked) is in `settings.motionEffects`. */
  setMotion: (m: MotionEffects) => void;
  /** Display, with its side effects (controls → neon for Nixie, back to amber leaving it; text
   *  colour clamped / restored per display). */
  setDisplay: (d: DisplayStyle) => void;
  setText:    (t: TextColour) => void;
  /** The rest have no side effects. */
  set:        (patch: Partial<Pick<FaceplateSettings, 'chassis' | 'controls' | 'meter' | 'steadyLeds' | 'frameRate' | 'textures'
                                       | 'lightAngle' | 'iconColour' | 'nativeMaps'>>) => void;
  /** ★★ THE LIGHT (lighting brief §2): `lightDeg` is the SETTLED angle (CSS convention, 104 = LEFT = today) —
   *  React state, read by the small surfaces that follow once the light settles (screws). `lightSv` is the
   *  LIVE angle, a Reanimated SharedValue that only PlateLight canvases read on the UI thread.
   *  ★★★ TRAP: never put a moving angle in React state — at 30 Hz that re-renders every consumer of this
   *  context, i.e. the whole deck. ▶ Item 5 (tilt) writes `lightSv` around `lightDeg`; nothing else does. */
  lightDeg: number;
  lightSv:  SharedValue<number>;
  /** ★ Is tilt driving the light? false everywhere until item 5 — so the LIGHT ANGLE row shows on silver /
   *  black on every device (faceplate.ts lightAngleRowShown). */
  tiltDriving: boolean;
}

const DEFAULT_THEME = resolveFaceplate(DEFAULT_SETTINGS);
const AUTO_ON: AutoTransparency = { transparency: 'on', reason: null };

const FaceplateContext = createContext<FaceplateContextValue>({
  theme: DEFAULT_THEME, settings: DEFAULT_SETTINGS, autoTransparency: AUTO_ON, maxRefreshHz: null, frameRateAutoHz: 0, texturesAuto: 'high',
  setTransparency: () => {}, setDisplay: () => {}, setText: () => {}, set: () => {}, setMotion: () => {},
  // ★ Outside a provider (tests, a stray tree) the light is today's, fixed.
  lightDeg: LIGHT_DEFAULT_DEG, lightSv: makeMutable(LIGHT_DEFAULT_DEG), tiltDriving: false,
});

/**
 * The signals low-end detection reads (transparency.ts header says where each comes from).
 * Synchronous — RAM / model / Mac come from one blocking native getter — so the first frame already
 * has the device's default; only Reduce Transparency arrives a moment later, from a promise.
 */
function baseSignals(): DeviceSignals {
  const os = Platform.OS === 'ios' ? 'ios' : Platform.OS === 'android' ? 'android' : 'other';
  return {
    os, osVersion: parseOsVersion(Platform.Version as string | number),
    isPad: Platform.OS === 'ios' && !!(Platform as { isPad?: boolean }).isPad,
    isTV: !!Platform.isTV,
    reduceTransparency: false,
    // ★ No getter (old binary, Expo Go, web) → null / null / false: decides nothing.
    ...parseDeviceClass(readNativeDeviceClass()),
  };
}

/**
 * @param legacyThemeName  ThemeContext's font choice ('amber' = Nixie One, 'white' = Atkinson),
 *   used ONCE to seed Display when nothing has ever been stored (§1 migration).
 */
export function FaceplateProvider({ children, legacyThemeName = 'white' }:
    { children: ReactNode; legacyThemeName?: string }) {
  const [settings, setSettings] = useState<FaceplateSettings>(() => parseSettings(null, legacyThemeName));
  // ★ A change made before the stored copy has loaded must not be overwritten by that load.
  const touched = useRef(false);

  // ★★ The OS Reduce Transparency switch (iOS; Android has none and always reports false). Followed
  //   LIVE — but it can only move what is on screen while the user has not chosen, because
  //   effectiveTransparency() lets a stored choice win. Nothing here is ever stored.
  const [reduceTransparency, setReduceTransparency] = useState(false);
  useEffect(() => {
    if (Platform.OS !== 'ios') return;
    let live = true;
    AccessibilityInfo.isReduceTransparencyEnabled()
      .then((on: boolean) => { if (live) setReduceTransparency(on); })
      .catch(() => {});
    const sub = AccessibilityInfo.addEventListener('reduceTransparencyChanged',
      (on: boolean) => setReduceTransparency(on));
    return () => { live = false; sub.remove(); };
  }, []);
  const base = useMemo(baseSignals, []);
  const auto = useMemo(() => autoTransparency({ ...base, reduceTransparency }), [base, reduceTransparency]);

  // ★★★ A FACEPLATE CANNOT LOCK YOU OUT (constants/faceplate.ts CRASH SAFETY). The previous run's crash mark
  //   is read SYNCHRONOUSLY, here, before anything can arm — and the stored settings are applied only
  //   through decideLaunch, so a faceplate the last run died drawing is never drawn again unasked.
  //   (Until the stored copy loads, the tree draws DEFAULT_SETTINGS, which is the safe faceplate.)
  const launchMark = useMemo(launchMarkOnce, []);
  // ★ FRAME RATE is pushed to the native side only once the STORED copy is known (or the user has
  //   picked): the defaults drawn before the load would otherwise lift a stored 60 Hz cap — which the
  //   native side already applied at launch from its own copy — for the moment the load takes.
  const [storedKnown, setStoredKnown] = useState(false);
  useEffect(() => {
    let live = true;
    AsyncStorage.getItem(FACEPLATE_STORAGE_KEY)
      .then((j: string | null) => {
        if (live) setStoredKnown(true);
        if (!live || touched.current) return;
        const { settings: s, crashed } = decideLaunch(parseSettings(j, legacyThemeName), launchMark);
        // ★ Written BEFORE the stored faceplate is drawn: this launch is now the one on trial.
        faceplateGuard.arm(s);
        setSettings(s);
        // ★ Write the migrated result back, so the migration runs once and a later change to the
        //   legacy default cannot re-seed Display under a user who never touched it.
        if (!j || crashed) AsyncStorage.setItem(FACEPLATE_STORAGE_KEY, JSON.stringify(s)).catch(() => {});
        if (crashed) {
          AsyncStorage.setItem(LAST_CRASHED_KEY, JSON.stringify(crashed)).catch(() => {});
          explainFaceplateReset();
        }
      })
      .catch(() => { if (live) setStoredKnown(true); });
    return () => { live = false; };
  // eslint-disable-next-line react-hooks/exhaustive-deps
  }, []);

  // ★ Going to the BACKGROUND ends the trial (a swipe-away from the switcher is not a crash);
  //   coming back puts the faceplate on trial again for a few seconds (surfaces are rebuilt).
  // ★★ NOT 'inactive': iOS goes inactive for a system prompt at launch (local network permission),
  //   Control Centre or an incoming call — still drawing, still able to crash. Clearing there let a
  //   crashing faceplate through for a launch (B8, iPhone: the reset came on the THIRD attempt). A
  //   swipe-away straight from inactive costs at worst one needless reset, never a lock-out.
  const settingsRef = useRef(settings);
  settingsRef.current = settings;
  useEffect(() => {
    const sub = AppState.addEventListener('change', (st: string) => {
      if (st === 'active') faceplateGuard.arm(settingsRef.current);
      else if (st === 'background') faceplateGuard.clear();
    });
    return () => sub.remove();
  }, []);

  // ★★ FRAME RATE: live, no restart (services/frameRate.ts). Re-sent whenever it changes.
  // ★★ AUTO (Stuart's spec, 2026-10-11/12): count late frames in ~5 s windows; two late windows in a row step one rung
  //   down (constants/faceplate.ts autoWindowLate / autoFrameRungs), never back up within the session. Android only —
  //   frameWatchAvailable says why. The rung is NOT stored: every launch measures afresh.
  const [autoHz, setAutoHz] = useState(Platform.OS === 'android' ? 60 : 0);   // ★ Android AUTO is 60 from the first frame (autoFrameRungs); iOS the panel's maximum
  const [maxRefreshHz, setMaxRefreshHz] = useState<number | null>(null);
  const autoOn = settings.frameRate === 'auto';
  useEffect(() => {
    if (!autoOn || maxRefreshHz == null || !frameWatchAvailable()) return;
    const rungs = autoFrameRungs(maxRefreshHz, Platform.OS);
    setAutoHz((cur: number) => (rungs.includes(cur) ? cur : rungs[0]));
    if (rungs.length < 2) return;   // one rung (Android: 30) — nothing left to decide, so nothing is watched
    let lateRun = 0;
    const diagLog = !!(NativeModules as any).VibePowerModule?.isDiagBuild?.();   // diagnostics builds: log each window
    startFrameWatch();
    takeFrameWatch();   // start the first window clean
    // ★★ A WARM-UP: no verdict in the first 20 s (2026-10-13, Tab A9 measured in-app: AUTO stepped to 30 within seconds
    //   of every launch). Opening the app and joining a server is the heaviest moment it has — those windows said "this
    //   phone cannot keep up" about a phone that can, once settled.
    const startedAt = Date.now();
    const t = setInterval(() => {
      if (Date.now() - startedAt < 20000) { takeFrameWatch(); lateRun = 0; return; }
      if (AppState.currentState !== 'active') { takeFrameWatch(); lateRun = 0; return; }   // a background window says nothing
      const w = takeFrameWatch();
      if (!w) return;
      if (diagLog) console.log(`[VibeDiag] frame-rate auto window: ${w.late}/${w.frames} late, run ${lateRun}`);
      if (!autoWindowLate(w.frames, w.late)) { lateRun = 0; return; }
      if (++lateRun < 2) return;
      lateRun = 0;
      setAutoHz((cur: number) => {
        const i = rungs.indexOf(cur);
        return i >= 0 && i < rungs.length - 1 ? rungs[i + 1] : cur;
      });
    }, 5000);
    return () => { clearInterval(t); stopFrameWatch(); };
  }, [autoOn, maxRefreshHz]);

  /* ★ BATTERY SAVER → 30 (Android; Stuart, 2026-10-13: "monitor how the UI is working and soon as we detect crap then
   *  slow it down, would be useful for low power mode"). Checked every 5 s while AUTO is lit; off again → AUTO's own
   *  rung. A manual pick is never overridden. */
  const [saver, setSaver] = useState(false);
  useEffect(() => {
    if (!autoOn || Platform.OS !== 'android') { setSaver(false); return; }
    const check = () => setSaver(AppState.currentState === 'active' ? powerSaveOn() : false);
    check();
    const t = setInterval(check, 5000);
    return () => clearInterval(t);
  }, [autoOn]);
  const capHz = frameRateCapHz(settings, saver ? 30 : autoHz);
  const capKnown = storedKnown || touched.current;
  useEffect(() => {
    if (!capKnown) return;
    /* ★★ 30 IS THE APP'S OWN PACING, NOT THE DISPLAY'S — ON BOTH PLATFORMS (Stuart, 2026-10-13: on the iPhone "30 feels
     *  like arse especially as the menu's slow down unlike on android"). iOS's native cap clamps EVERY display link —
     *  sheets, menus, Reanimated springs — so a 30 there slowed the whole UI; Android's window keeps its 60 Hz mode and
     *  only our frame callbacks are paced. So a 30 asks the display for 60 and paces the waterfall, spectrum and meters
     *  to 30 itself (services/uiCadence): the UI moves at 60, the drawing at an even 30. */
    applyFrameRateCap(capHz === 30 ? 60 : capHz);
    uiFrameCapHz.value = capHz;   // ★ the app's own pacing (services/uiCadence)
  }, [capKnown, capHz]);
  // ★ ICON & ART: the Now Playing art follows the pick, live (services/appIcon.ts). The ICON is changed only by
  //   the pick itself (MenuSheet) — never at launch, because iOS shows an alert on every change
  //   (and Android's launcher-alias switch can move the home-screen icon).
  useEffect(() => { if (capKnown) setArtColour(settings.iconColour); }, [capKnown, settings.iconColour]);
  useEffect(() => {
    let live = true;
    readMaxRefreshRate().then((hz: number | null) => { if (live) { setMaxRefreshHz(hz); if (hz && hz > 0) uiPanelMaxHz.value = hz; } });
    return () => { live = false; };
  }, []);

  const commit = useCallback((f: (s: FaceplateSettings) => FaceplateSettings) => {
    touched.current = true;
    setSettings((prev: FaceplateSettings) => {
      const next = f(prev);
      if (next !== prev) {
        // ★ A new faceplate from the pane is on trial from before its first frame.
        faceplateGuard.arm(next);
        AsyncStorage.setItem(FACEPLATE_STORAGE_KEY, JSON.stringify(next)).catch(() => {});
      }
      return next;
    });
  }, []);

  const setDisplay = useCallback((d: DisplayStyle) => commit(s => withDisplay(s, d)), [commit]);
  const setText    = useCallback((t: TextColour)   => commit(s => withText(s, t)), [commit]);
  const set        = useCallback((patch: Partial<FaceplateSettings>) =>
    commit(s => ({ ...s, ...patch })), [commit]);
  const setTransparency = useCallback((t: Transparency) => commit(s => withTransparency(s, t)), [commit]);
  const setMotion = useCallback((m: MotionEffects) => commit(s => withMotion(s, m)), [commit]);
  // ★★ The OS's Reduce Motion / Remove animations — the INPUT to effectiveMotion, followed live. It only moves
  //   what is on screen while the user has not picked (the pick wins both ways).
  const osReduceMotion = useReduceMotion();

  // ★ The effective settings: what the theme is resolved from and what the pane shows lit. The
  //   STORED object (`settings`) keeps the user's own `transparency` / `transparencyExplicit`.
  const transparency = effectiveTransparency(settings, auto);
  /* ★★ HIGH-RESOLUTION TEXTURES (constants/assetDensity): resolved and applied HERE, in render, before anything below
   *  draws a sprite — the density is part of every sprite's cache key, so a change redraws them at the new one. */
  const texturesAuto = useMemo(() => autoTextures({ os: Platform.OS, pixelRatio: PixelRatio.get(),
    totalMemoryBytes: parseDeviceClass(readNativeDeviceClass()).totalMemoryBytes }), []);
  const texturesOnScreen = settings.textures === 'auto' ? texturesAuto : settings.textures;
  setAssetScale(TEXTURE_SCALE[texturesOnScreen]);
  const motionEffects = effectiveMotion(settings, osReduceMotion);
  const onScreen = useMemo(() => settings.transparency === transparency && settings.motionEffects === motionEffects
                             ? settings : { ...settings, transparency, motionEffects },
                           [settings, transparency, motionEffects]);
  const theme = useMemo(() => resolveFaceplate(onScreen), [onScreen]);
  // ★★ THE LIGHT: the settled angle (state, from LIGHT ANGLE) and the live one (SharedValue) — see the interface.
  // ✗ NO TILT LIGHTING. Built (lighting brief §5, d94bf9d3), reverted, re-applied, and removed for good on
  //   2026-10-03 — Stuart, after living with it: "glitchiness … when I hold the iPhone flat the light shine seems to
  //   go full circle and has little sticky moments", not worth the time. The light is the LIGHT ANGLE the user picks.
  const lightDeg = LIGHT_ANGLE_DEG[settings.lightAngle] ?? LIGHT_DEFAULT_DEG;
  const tiltDriving = false;
  const lightSv = useSharedValue(lightDeg);
  useEffect(() => { lightSv.value = lightDeg; }, [lightDeg, lightSv]);
  const value = useMemo(() => ({ theme, settings: onScreen, autoTransparency: auto, maxRefreshHz, frameRateAutoHz: saver ? 30 : autoHz, texturesAuto,
                                 setTransparency, setDisplay, setText, set, setMotion, lightDeg, lightSv, tiltDriving }),
                        [theme, onScreen, auto, maxRefreshHz, autoHz, saver, texturesAuto, setTransparency, setDisplay, setText, set, setMotion,
                         lightDeg, lightSv, tiltDriving]);
  return <FaceplateContext.Provider value={value}>{children}</FaceplateContext.Provider>;
}

/**
 * ★★★ The deck (and the VTS strip) put the faceplate on trial as they MOUNT — entering a receiver is
 * where a faceplate is first really drawn, often long after launch. Runs during the first render, so
 * the mark is on disk before the first frame (the write is synchronous and idempotent).
 */
export function useFaceplateOnTrial(): void {
  const { settings } = useContext(FaceplateContext);
  useState(() => { faceplateGuard.arm(settings); return 0; });
}

/** The resolved faceplate — what components draw with. */
export function useFaceplate(): FaceplateTheme {
  return useContext(FaceplateContext).theme;
}

/**
 * ★★★ Transparency OFF — for anything that draws a see-through surface: the deck, DecoderShell,
 * MenuSheet and row 10's PopupShell (menus, sheets, chat, modals). True means: alpha 1.0 EXACTLY
 * (`solidOver()` the colour you had — faceplate.ts), the colour ON the view that carries the shadow,
 * and no BlurView. One switch, one reader of it.
 */
export function useSurfaceOpaque(): boolean {
  return useContext(FaceplateContext).theme.opaque;
}

/**
 * ★★★ The whole OFF contract for a surface that draws itself (row 10's PopupShell: menus, sheets,
 * chat, modals): `fill()` its colours, BlurView only if `blur`, the scrim's opacity × `scrimOpacity`
 * (0 = no dim — keep the invisible tap-to-close view), shadows only if `dropShadow`
 * (NO_DROP_SHADOW otherwise). See SurfaceTokens in faceplate.ts.
 */
export function useSurface(): SurfaceTokens {
  return useContext(FaceplateContext).theme.surface;
}

/** ★★ MOTION EFFECTS, resolved (lighting brief §3): true = decorative motion ON. The ONE reader for every
 *  decorative animation — never call useReduceMotion() for this directly (it would bypass the user's pick). */
export function useMotionEffects(): boolean {
  return useContext(FaceplateContext).settings.motionEffects === 'on';
}

/** ★★ The light (lighting brief §2): the settled angle for small surfaces, the live SharedValue for the
 *  PlateLight canvases. Reading `sv` in a Skia prop costs nothing per React render. */
export function useLight(): { deg: number; sv: SharedValue<number> } {
  const c = useContext(FaceplateContext);
  return useMemo(() => ({ deg: c.lightDeg, sv: c.lightSv }), [c.lightDeg, c.lightSv]);
}

/** Settings + setters — for the settings pane (and ThemeContext's legacy setTheme). */
export function useFaceplateSettings(): FaceplateContextValue {
  return useContext(FaceplateContext);
}
