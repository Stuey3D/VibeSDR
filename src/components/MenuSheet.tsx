/**
 * MenuSheet — slide-up panel matching VibeSDR_Mockup_SAVE.html exactly.
 *
 * Sections (in order):
 *   Nearby Station · Spectrum/Waterfall · Audio · Server Maps
 *   Client Decoders · Server Extensions · Controls · Instance
 *   Reset Interface Settings
 */

import { portLabel, portNamesFrom, coverageFrom, useAerialList, aerialRows, aerialStatus, bandInputsFrom, bandInputRows, switchChip, type AerialRow } from '../utils/antennaPortNames';
import StationLogo from './StationLogo';
import { usePadField } from './ControllerKeyboard';
import { NavCtx, NavRow, NavSlot, usePanelNav, useNavButton, useNavRange, useListNav, noteTouchInteraction, revealIn, useKeyboardMode, useFullKeyboardAccessSuspected, NAV_ADJUST } from './PanelNav';
import React, { useCallback, useDeferredValue, useEffect, useMemo, useRef, useState } from 'react';
import {
  Alert,
  Animated,
  Share,
  Dimensions,
  Image,
  Modal,
  ScrollView,
  StyleSheet,
  Text,
  TextInput,
  TouchableOpacity,
  TouchableWithoutFeedback,
  View,
  useWindowDimensions,

  NativeEventEmitter,
  NativeModules,
  Platform,} from 'react-native';
import { RotateSheet, SheetRisingCtx } from './RotateFade';
import { useSafeAreaInsets } from 'react-native-safe-area-context';
import { BlurView } from 'expo-blur';
import Slider from '@react-native-community/slider';
import { paletteLabel, paletteNamesByLabel } from '../assets/colormapUtils';
import { RTTY_PRESETS, type RttySettings } from '../services/DecoderClient';
import { RTTY_BAUD_ROWS, RTTY_PARITIES, RTTY_SHIFTS, rttyStops, RTTY_ENCODING_LABELS } from '../utils/rttySpec';
import {
  searchStations, fmtFreq, fmtRange, grpAbbr,
  type ServerBookmark, type ServerBand, type SearchResult,
} from '../services/stations';
import { type UserBookmark } from '../services/userBookmarks';
import {
  getSyncStatus, loadSyncEnabled, onSyncStatus, setSyncEnabled, resetCloudToThisDevice,
  syncDiagnostic, type SyncStatus,
} from '../services/cloudSync';
import { linkDebug } from '../services/linkManager';
import { appIconSupported, setAppIcon } from '../services/appIcon';
import { APP_VERSION } from '../constants/version';
import UsbSdrIcon from './UsbSdrIcon';
import VfoLockIcon from './VfoLockIcon';
import SectionIcon, { type SectionIconName } from './SectionIcon';
import { isKiwiProtocol, kiwiFamilyLabel } from '../services/sdrTypes';
import { useFaceplateSettings, useSurfaceOpaque } from '../contexts/FaceplateContext';
import {
  androidGlass, CHASSIS_CHOICES, DISPLAY_CHOICES, METER_CHOICES, TRANSPARENCY_CHOICES, TRANSPARENCY_NOTE, CONTROLS, LED,
  MOTION_CHOICES, MOTION_NOTE, LIGHT_ANGLE_CHOICES, lightAngleRowShown, ICON_COLOURS, ICON_NOTE, ICON_NOTE_ANDROID, ART_ONLY_NOTE,
  COLOUR_NAMES, TEXT_LOCKED_NOTE, textChoices, controlsDot, feelRows, solidOver, frameRateChoices, TEXTURE_CHOICES, TEXTURES_NOTE,
  FRAME_RATE_NOTE,
  type PaneChoice, type Chassis, type SignalMeter, type FrameRate, type MotionEffects, type LightAngle,
} from '../constants/faceplate';
import { AUTO_REASON_NOTE } from '../constants/transparency';
import {
  usePopupStyles, usePopupTheme, usePopupFrame, onMetal, engraveText, windowStyle,
  PopupKey, PopupFader, PopupPlate, PopupHandle, useSheetDrag, type PopupTokens, SHEET_MAX_W, POPUP_FONT,
} from './PopupShell';
import { Canvas, LinearGradient, Rect, vec } from '@shopify/react-native-skia';
import { isLegacyPackage, openLegacyNotice } from './LegacyPackageNotice';
import { TABLET_MIN_SIDE, useUiScale } from '../hooks/useUiScale';
import { IS_TV } from '../utils/tv';
import { usePortraitScheme, setPortraitScheme, type PortraitScheme } from '../services/portraitScheme';
import type { Textures } from '../constants/assetDensity';
import { appAlert } from './AppAlert';
import { autoVfoBColour, VFO_B_AUTO } from '../services/vfoAB';
import { type WfSpeedSetting, DATA_LABEL, DATA_NOTE } from '../assets/wfSpeedCap';
import { WF_BRIGHT_BASE, wfBrightLabel } from '../utils/wfBright';
import { FINE_SENS, FINE_SENS_LABEL, type FineSens } from '../utils/fineBySpeed';
import { loadStickFine, stickFineSens, setStickFineSens, stickPadSeen, addStickPadSeenListener } from '../utils/hardwareKeys';

// ── Types ──────────────────────────────────────────────────────────────────────

export interface MenuSheetProps {
  visible:     boolean;
  serverName:  string;
  serverUrl:   string;

  colormap:    string;
  dbMin:       number;
  dbMax:       number;
  onColormap:  (n: string) => void;
  onDbMin:     (v: number) => void;
  onDbMax:     (v: number) => void;

  filterLow:    number;
  filterHigh:   number;
  /** Per-edge passband half-width cap (Hz) for the active mode/backend.
      Drives the bandwidth sliders' range — never hardcode it. Default 6000. */
  bwEdgeMax?:   number;
  onFilterLow:  (v: number) => void;
  onFilterHigh: (v: number) => void;
  /** Atomic both-edges setter — used by the mirrored sliders + SYNC. */
  onFilterBoth?: (low: number, high: number) => void;
  nr?:          boolean;
  onNr?:        (mode: 'off'|'nr') => void;
  onZoomIn?:    () => void;
  onZoomOut?:   () => void;
  onZoomMin?:   () => void;   // full span out
  onZoomMax?:   () => void;   // full zoom in
  onSetDefault?: () => void;
  isDefaultInstance?: boolean;
  /** Favourite the current instance (network receivers only — hidden for local
   *  USB / RTL-TCP / SpyServer, which favourite via the picker instead). */
  isFavourite?: boolean;
  onToggleFavourite?: () => void;
  /** Client decoders — skin semantics: toggle start/stop, menu stays open. */
  decMode?:        'rtty'|'navtex'|'wefax'|'sstv'|'morse'|'whisper'|'time'|'transcribe'|'cw'|'psk'|'jtty'|'ncdxf'|'balloon'|'tones'|'vor'|'sarsat'|'dsc'|'sitora'|'same'|'selcal'|'ale'|'mfsk'|'hell'|'paging'|'aprs'|'hfdl'|null;
  decOn?:          boolean;
  onDecToggle?:    (m: 'rtty'|'navtex'|'wefax'|'sstv'|'morse'|'whisper'|'time'|'transcribe'|'cw'|'psk'|'jtty'|'ncdxf'|'balloon'|'tones'|'vor'|'sarsat'|'dsc'|'sitora'|'same'|'selcal'|'ale'|'mfsk'|'hell'|'paging'|'aprs') => void;
  /** Digital/CW spots feeds (skin lsvSpots). */
  spotsKind?:      'digi'|'cw'|null;
  onSpotsToggle?:  (k: 'digi'|'cw') => void;
  /** Server map overlays (skin lsv-hfdl / lsv-digmap / lsv-cwmap). */
  /** Local/Kiwi: open the on-device-decoder FT8 spots map. */
  onSpotsMap?:     () => void;
  rttySettings?:   RttySettings;
  onRttySettings?: (s: RttySettings) => void;
  wefaxLpm?:       number;
  onWefaxLpm?:     (lpm: number) => void;
  nb?:          boolean;
  onNb?:        (on: boolean) => void;
  recording?:   boolean;
  onRec?:       () => void;
  recSeconds?:  number;

  // SNR squelch — value ≤ -999 = off/open
  snrSquelch?:    number;
  onSnrSquelch?:  (v: number) => void;
  /** Adaptive waterfall-rate policy. 'adaptive' follows the link, 'full' never throttles,
   *  'lowData' pins the floor by choice (so it must never read as a poor link). */
  // Local SDR power-based squelch (dBFS, -100 = off). Replaces the (dead) SNR
  // squelch slider on local instances.
  localSquelch?:   number;
  onLocalSquelch?: (db: number) => void;
  // Local SDR audio noise reduction strength (0=off..20).
  localNR?:        number;
  onLocalNR?:      (level: number) => void;
  // Automatic notch (adaptive line enhancer) on/off — all backends.
  notchOn?:        boolean;
  onNotch?:        (on: boolean) => void;
  // EiBi on-device shortwave schedule (fallback bookmarks) on/off.
  eibiEnabled?:    boolean;
  onEibiToggle?:   (on: boolean) => void;
  // Kiwi server-side squelch (0=off..99).
  kiwiSquelch?:    number;
  onKiwiSquelch?:  (v: number) => void;
  // FM squelch — only shown for fm/nfm modes
  fmSquelch?:     number;
  onFmSquelch?:   (v: number) => void;
  isFmMode?:      boolean;
  // OWRX squelch (dB, -150=off) + NR (threshold dB, 0=off) — replace the UberSDR
  // SNR/FM squelch + NR/NB controls (which do nothing on OWRX).
  serverLabel?:   string | null;
  onOwrxSquelch?: (db: number) => void;
  onOwrxNr?:      (threshold: number) => void;
  // OWRX server/profile preset DSP defaults — seeds the squelch/NR sliders on
  // connect + each profile switch (seq forces a re-sync even on an identical value).
  owrxDspDefaults?: { squelchDb?: number; nrEnabled?: boolean; nrThreshold?: number; seq: number };

  // Server DSP
  serverDspEnabled?:   boolean;
  serverDspFilter?:    string;
  serverDspParams?:    Record<string, string>;
  dspFilters?:         DspFilterDesc[];
  dspError?:           string | null;
  onServerDsp?:        (enabled: boolean) => void;
  onServerDspFilter?:  (name: string) => void;
  onServerDspParam?:   (name: string, value: string) => void;

  signalMode?:     'snr' | 'smeter' | 'dbfs';
  onSignalMode?:   (m: 'snr' | 'smeter' | 'dbfs') => void;
  displayStyle?:   'amber' | 'white';
  onDisplayStyle?: (s: 'amber' | 'white') => void;
  drumMode?:       'normal' | 'precise';
  onDrumMode?:     (m: 'normal' | 'precise') => void;
  /** ★★ 12-11 SLOW DRUM = FINE (fine-by-speed's sensitivity). Absent = this screen's drum has no fine (the row is hidden). */
  drumFine?:       FineSens;
  onDrumFine?:     (v: FineSens) => void;
  mediaSkip?:      'step' | 'bookmark';
  onMediaSkip?:    (m: 'step' | 'bookmark') => void;
  /** Recentre the spectrum view on the tuned frequency (skin parity). */
  onCentreVfo?:    () => void;
  /** VFO lock: true = view follows VFO (default). Unlocked = waterfall pans. */
  vfoLocked?:      boolean;
  onToggleVfoLock?: () => void;
  /** Hide the controls bar for a full-screen waterfall (chevron restores). */
  onHideControls?: () => void;
  /** Opens the full keyboard reference — see KeyboardShortcuts.tsx. */
  onKeyHelp?: () => void;
  /** Opens the controller guide — see PadGuide.tsx (SELECT on a pad opens it too). */
  onPadGuide?: () => void;
  /** ★★ beta98 the Controllers card: MIDI controllers, and any key / pad button learnt onto any function. */
  onControllers?: () => void;
  onDispReset?:      () => void;
  onDispSaveServer?: () => void;
  onDispSaveGlobal?: () => void;
  hapticsEnabled?: boolean;
  onHaptics?:      (on: boolean) => void;
  hapticsHardware?: boolean;   // false → device has no haptic motor, hide toggle
  /** Per-control drum-or-keys. Two independent settings — the drums are the
   *  default, and either control can be swapped for the HiFi tuner keys. */
  vfoKeys?:    boolean;
  zoomKeys?:   boolean;
  onVfoKeys?:  (on: boolean) => void;
  onZoomKeys?: (on: boolean) => void;
  /** The ONE pointing-device question: what the vertical scroll wheel does. The
   *  opposite control falls to whatever orthogonal axis the hardware has. */
  wheelAction?:   'zoom' | 'tune';
  onWheelAction?: (m: 'zoom' | 'tune') => void;
  /** ★★ b101 FREQUENCY AT POINTER (the web's CONTROLS → MOUSE switch). `onPtrFreq` undefined = no mouse seen on this
   *  device yet: the row is not drawn (it would do nothing on touch alone). */
  ptrFreqOn?:  boolean;
  onPtrFreq?:  (on: boolean) => void;

  vtsName?:    string;
  vtsFreq?:    number;
  onVtsNext?:  () => void;
  onVtsPrev?:  () => void;
  // OWRX profiles (hidden unless a backend reports them)
  profiles?:        { id: string; name: string }[];
  activeProfileId?: string;
  sdrUsage?:        Record<string, { name: string; inUse: boolean; activeProfileId?: string }>;  // OWRX: per-SDR usage
  clientCount?:     number;     // OWRX: live users online
  onSelectProfile?: (id: string) => void;
  // OWRX DAB ensemble — programme picker (hidden unless a DAB ensemble is tuned)
  dabProgrammes?:   { id: number; name: string }[];
  activeDabId?:     number;
  onSelectDab?:     (id: number) => void;
  dabSpeed?:        number;            // DAB speed-correction factor (1 = off)
  onDabSpeed?:      (scale: number) => void;
  serverType?:      string;   // 'ubersdr' | 'owrx' | 'kiwi' | 'web888' — picks the footer logo
  /** ★★★ A VibeServer SPEAKS THE UberSDR PROTOCOL, SO serverType SAYS 'ubersdr' — and the SERVER
   *  ADMIN buttons below therefore offered UberSDR's pages (/admin.html, /noisefloor.html …),
   *  which a VibeServer does not serve. The result was a section of links that 404, and no way at
   *  all to reach the admin or setup pages that DO exist (Stuart, 2026-08-12: "no admin/setup
   *  buttons when admin password is entered").
   *  ★ Supplied only when we are admin: the pages refuse without the credential, and offering a
   *    button that cannot work is worse than not offering one. */
  vibeAdminUrl?:    string;
  vibeSetupUrl?:    string;
  searchBookmarks?: ServerBookmark[];
  searchBands?:     ServerBand[];
  onSearchTune?:    (hz: number, mode?: string | null, isBand?: boolean) => void;
  userBookmarks?:     UserBookmark[];
  currentFreq?:       number;
  currentMode?:       string;
  onAddBookmark?:     (name: string, allInstances: boolean) => void;
  onDeleteBookmark?:  (bm: UserBookmark) => void;
  onExportBookmarks?: () => void;
  onImportBookmarks?: (text: string, allInstances: boolean) => string;
  onPickImportFile?: (allInstances: boolean) => Promise<string>;

  onClose:          () => void;
  onBack?:          () => void;
  /** The connected radio's model, from the server — names the controls button. */
  radioModel?: string;
  /** V4 local hardware: opens the radio's controls submenu (Android only). */
  onLocalHardware?: () => void;
  /** ★★ THE ANTENNA SECTION (2026-10-09) — the owner's aerial names (an external switch, or an SDRplay's own sockets),
   *  the one the radio reports in use, whether the owner locked it, and the choice. Absent (<2 names) = no section. */
  antennas?: string[];
  antennaInUse?: string;
  antennaLocked?: boolean;
  antennaNote?: string;
  /** ★ V12 the owner's names for the radio's own ports (hwinfo `antennaNames`) — shown, never sent. */
  antennaNames?: Record<string, string>;
  /** ★ b101 hwinfo `antennaPorts` — what each port covers, the preference order, auto (utils/antennaPortNames.ts). */
  antennaPorts?: unknown;
  /** ★ b101 the radio's frequency (Hz, the hardware's — after any converter) for "preferred here" / "outside its range". */
  antennaFreqHz?: number;
  /** ★ b101 hwinfo `bandInputs` — inputs the hardware picks by frequency (an HF+ Dual Port), shown read-only. */
  antennaBandInputs?: unknown;
  /** ★ b101 hwinfo `antennaSwitch` — a paired switch's state, shown as one chip. */
  antennaSwitchState?: unknown;
  /** ★ b101 this session is the signed-in owner — the switch chip then says what is wrong. */
  antennaOwner?: boolean;
  onAntenna?: (name: string) => void;
  /** RTL-TCP session — footer shows the RTL-TCP icon + label (vs USB for direct). */
  isTcp?:          boolean;
  onAdminLink?:     (path: string, title: string) => void;
  /** ★★★ THE ADMIN PASSWORD BELONGS WHERE THE PAGES IT UNLOCKS ARE. It lived only in the hardware
   *  panel, so an owner looking for the admin page found no way in from here — and unlocking in
   *  the hardware panel had no visible effect on this menu at all (Stuart, 2026-08-13). */
  adminSet?:        boolean;
  adminOk?:         boolean;
  adminRefused?:    boolean;
  /** ★ Why it failed — see the same prop on LocalHardwarePanel. A rejected password and an
   *  unreachable receiver are different problems and must not share a sentence. */
  adminFailReason?: null | 'wrong' | 'unreachable';
  onAdminUnlock?:   (pw: string) => void;
  onResetSettings?: () => void;
  onReplayTour?:    () => void;
  onDisplaySettings?: () => void;
  /** UberSDR server software version (/api/description) — footer right side. */
  serverVersion?:   string | null;
  /** ★★★ Is this a VibeServer, rather than a radio in THIS device? MenuSheet decides "local" from
   *  `!!onLocalHardware`, which was sound when only on-device USB had hardware controls — but a
   *  VibeServer offers them remotely, so the footer branded a Pi across the room as "Local
   *  Hardware — via VibeDSP (native)" (Stuart, 2026-08-12). The parent knows which it is; asking
   *  a callback's existence never could. */
  isVibeServer?:    boolean;
  /** Opens the About VibeSDR overlay (footer left side). */
  onAbout?:         () => void;
  /** Opens the saved-recordings browser. */
  onRecordings?:    () => void;
  /** ★★ PORTABLE WI-FI (2026-10-10): present only on a pocket VibeServer reached on its own network (the server says
   *  so — never through the tunnel). `line` is the link (services/pocketConnection.ts), `weak` the server's verdict. */
  pocketWifi?: { onOwn: boolean; canOwn: boolean; line: string; weak: boolean;
                 nets: { rank: number; ssid: string; on: boolean }[];
                 onChoose: (to: 'own' | 'network' | { rank: number; ssid: string }) => void } | null;

  // Display settings panel props
  vfoNeedle?:         string;
  onVfoNeedle?:       (hex: string) => void;
  /** ★★ V12 VFO B's needle colour — 'auto' (a contrast to A's) or a swatch. Passed only where the server offers
   *  VFO A/B (hwinfo `watch`); absent = no row (a colour for a VFO this radio cannot have is a dead control). */
  vfoNeedleB?:        string;
  onVfoNeedleB?:      (hex: string) => void;
  /** Needle/glow brightness 1–10 (5 = original look). */
  vfoIntensity?:      number;
  onVfoIntensity?:    (v: number) => void;
  /** Frosted backing 0–10 (0 = off) — dims the waterfall behind the needle. */
  vfoFrost?:          number;
  onVfoFrost?:        (v: number) => void;
  /** Instance spectrum backdrop opacity 0–10 (server-supplied image). */
  bgOpacity?:         number;
  onBgOpacity?:       (v: number) => void;
  hasBgImage?:        boolean;
  wfCoarse?:          'auto' | 'manual';
  onWfCoarse?:        (v: 'auto' | 'manual') => void;
  /** UberSDR auto-range symmetric contrast 0–20 (web calibration = 10). */
  autoContrast?:      number;
  onAutoContrast?:    (v: number) => void;
  /** M9PSY 5-tap spatial waterfall smooth. */
  spatialSmooth?:     boolean;
  onSpatialSmooth?:   (v: boolean) => void;
  wfBrightness?:      number;
  onWfBrightness?:    (v: number) => void;
  wfContrast?:        number;
  onWfContrast?:      (v: number) => void;
  wfSharpness?:       number;
  onWfSharpness?:     (v: number) => void;
  specShow?:          boolean;
  onSpecShow?:        (v: boolean) => void;
  specSmoothing?:     number;
  onSpecSmoothing?:   (v: number) => void;
  avgFrames?:         number;
  onAvgFrames?:       (v: number) => void;
  specFloor?:         number;
  onSpecFloor?:       (v: number) => void;
  /** ★★★ VISUAL GAIN — a display-only dB trim over the WHOLE readout: spectrum, S-meter, dBFS and
   *  the squelch line together. Asked for in a GitHub discussion by a listener whose OWRX reads
   *  "S9+ noise floor all the time", so nothing is distinguishable.
   *  ★ It changes nothing that is measured: it lands on both sides of every squelch comparison so
   *    the gate is invariant, SNR is a difference so it cancels, the threshold SENT to the server
   *    has it taken back off, and the audio is server-side and untouched.
   *  ★ Distinct from `Floor` directly above it, which shapes the waterfall's contrast mapping —
   *    this moves the NUMBERS. Two controls that both say "dB" need telling apart, hence the hint. */
  visualGain?:        number;
  onVisualGain?:      (v: number) => void;
  specPeakScale?:     number;
  onSpecPeakScale?:   (v: number) => void;
  peakHold?:          boolean;
  onPeakHold?:        (v: boolean) => void;
  /** ★★ KNOWN-SIGNAL LABELS (utils/knownSignals.ts) — the decoder's name on well-known signals in view. */
  knownLabels?:       boolean;
  onKnownLabels?:     (v: boolean) => void;
  frameRate?:         '10fps' | '20fps' | '30fps';
  onFrameRate?:       (v: '10fps' | '20fps' | '30fps') => void;
  wfScroll?:          WfSpeedSetting;
  onWfScroll?:        (v: WfSpeedSetting) => void;
  /** ★★ V12 2026-10-30 "SPEED UP WHILE TUNING" (the interaction boost), default on. */
  wfBoost?:           boolean;
  onWfBoost?:         (v: boolean) => void;
  /** ★★ V12 2026-10-30 THE DATA CONTROL (LOW · AUTO · FULL — the link mode; wfSpeedCap.ts). Absent = not drawn (an Icom,
   *  OpenWebRX: no rate lever). */
  linkMode?:          'full' | 'adaptive' | 'lowData';
  onLinkMode?:        (m: 'full' | 'adaptive' | 'lowData') => void;
  /** ★ V12: the live rows/s each Waterfall Speed choice gives on this server (wfSpeedCap.speedNumbers); null = unknown. */
  wfSpeedNums?:       Record<WfSpeedSetting, number> | null;
  smoothTune?:        boolean;
  onSmoothTune?:      (v: boolean) => void;
  onIdleSlow?:        (v: boolean) => void;
  onSpecRatio?:       () => void;
}

// ── Constants ─────────────────────────────────────────────────────────────────

// Server-software logos for the menu footer — one per supported backend so the
// user can see what they're connected to (KiwiSDR/OpenWebRX to come).
const SERVER_LOGOS: Record<string, any> = {
  ubersdr: require('../../assets/logo_ubersdr.png'),
  owrx:    require('../../assets/logo_owrx.png'),
  kiwi:    require('../../assets/logo_kiwi.png'),
  // ★ No Web-888 asset ships, so it borrows the Kiwi mark — it runs Kiwi firmware, so this is
  //   nearly right. The ?? fallback below is the UBERSDR logo, which would be plainly wrong:
  //   an unmapped backend must never be branded as a different vendor's product.
  web888:  require('../../assets/logo_kiwi.png'),
  // ★ VibeServer had no logo, so our OWN server fell back to a generic radio glyph
  //   in the very list where every other backend is branded (Stuart, 2026-07-29).
  vibeserver: require('../../assets/logo_vibeserver.png'),
};

// Accessibility skin (reference body.lsv-a11y) — Atkinson Hyperlegible text, larger touch targets.
/** A `#rrggbb` / `rgb()` colour at alpha `a` (the busy / in-use fills are tints of a meaning colour). */
function withAlpha(c: string, a: number): string {
  const h = /^#([0-9a-f]{6})$/i.exec(c);
  if (h) { const n = parseInt(h[1], 16); return `rgba(${n >> 16},${(n >> 8) & 255},${n & 255},${a})`; }
  const m = /^rgba?\(([^)]+)\)$/.exec(c);
  return m ? `rgba(${m[1].split(',').slice(0, 3).join(',')},${a})` : c;
}

/**
 * ★★★ THE MENU'S PALETTE FOLLOWS THE USER'S COLOURS (Stuart, 2026-10-12: "yes colours apply everywhere including
 * directory if possible"). It was a module constant — white text, white borders, gold only for ACTIVE — so the menu
 * stayed white-and-gold whatever the deck was set to. Now, on the default chassis: TEXT (titles, rows, labels, notes)
 * is the TEXT colour, KEYS and their borders / tracks are the CONTROLS colour, MEANINGS stay fixed (focus green,
 * busy amber, the current item green — white on green / teal text — warn / bad / destructive red by the clash rule,
 * decoderTokens `meaningsFor`). ★ On silver / black every role is the literal it was: those menus draw through
 * `onMetal` / PopupKey / PopupFader, which already follow the rule, and the leftovers must not move.
 * Built once per token object (memoised), so a render is a lookup.
 */
const menuCache = new WeakMap<PopupTokens, ReturnType<typeof buildMenuC>>();
function buildMenuC(pt: PopupTokens) {
  const ink = pt.ink;
  const fixed = {
    bg:           'rgba(6,4,2,0.99)',        // a11y #lsv-menu-panel
    btnBg:        'rgba(20,18,14,0.85)',
    // Destructive keys are a MEANING: red on every colour.
    danger:       'rgba(160,30,30,0.80)',
    dangerBorder: 'rgba(220,60,60,0.60)',
    focus:        ink.focus,                 // keyboard/D-pad focus — matches btnFocused
  };
  if (pt.metal) return {
    ...fixed,
    border: 'rgba(255,255,255,0.30)', frame: 'rgba(255,255,255,0.30)', divider: 'rgba(255,255,255,0.12)',
    key: 'rgba(255,255,255,0.92)', track: 'rgba(255,255,255,0.92)', textSoft: 'rgba(255,255,255,0.92)',
    active: 'rgba(255,200,0,0.12)', chipAct: 'rgba(255,200,0,0.12)', text: '#ffffff',
    sectionC: 'rgba(180,190,210,0.80)', sliderLabel: 'rgba(200,210,225,0.90)',
    textDim: 'rgba(255,255,255,0.55)', textFaint: 'rgba(255,255,255,0.45)', note: 'rgba(200,210,225,0.55)',
    // ★ Meanings follow the clash rule on metal too (meaningsFor): busy / warn / bad / current.
    freq: '#ffe566', notice: pt.ink.m.warn, busy: pt.ink.busy, current: pt.ink.selected,
    etiquetteText: 'rgba(255,225,180,0.92)', good: 'rgba(120,235,140,0.90)',
    bad: pt.ink.m.badBold ? pt.ink.m.bad : 'rgba(220,53,69,0.95)', badBold: pt.ink.m.badBold, btnDangerText: '#ff6666',
  };
  return {
    ...fixed,
    border:      ink.keyBorder,     // a key's / chip's / dropdown's border — controls
    frame:       ink.border,        // the sheet's edge, its handle, a search box — controls
    divider:     ink.divider,       // hairlines between rows — text, faint
    key:         ink.key,           // an unselected key's legend, chevron, icon — controls
    // ★ A slider's unfilled track: the controls colour, dim. ALSO the "switched off" sentinel the callers pass as
    //   the FILL (NavSlider compares against it), so caller and slider must read the same token.
    track:       ink.keyBorder,
    active:      ink.keyBgAct,      // a selected key's fill — controls
    chipAct:     pt.gold.selBorder, // a selected chip's border — controls
    text:        ink.text,
    textSoft:    ink.textSoft,
    sectionC:    ink.section,
    sliderLabel: ink.textSoft,
    textDim:     ink.textDim,
    textFaint:   ink.textFaint,
    note:        ink.textDim,
    freq:        pt.gold.value,     // a bookmark's / search result's frequency — a readout, text colour
    notice:      ink.m.warn,        // the aerial / Wi-Fi notes — a caution, the warn meaning (white on amber text)
    busy:        ink.busy,          // in use by someone else — amber meaning (white on amber / neon text)
    current:     ink.selected,      // the SDR you are on — the selected meaning (white on green / teal text)
    etiquetteText: ink.textSoft,
    good:        ink.m.good,        // "imported" — the good meaning
    bad:         ink.m.bad,         // a DSP error — the bad meaning (white BOLD on red text)
    badBold:     ink.m.badBold,
    btnDangerText: pt.danger,
  };
}
function menuC(pt: PopupTokens) {
  let c = menuCache.get(pt);
  if (!c) { c = buildMenuC(pt); menuCache.set(pt, c); }
  return c;
}

const { height: SCREEN_H } = Dimensions.get('window');
const SHEET_H = Math.min(SCREEN_H * 0.88, 700);

// Bookmark scope colours (key shown above the saved list)
const BM_GLOBAL_C = 'rgba(110,200,255,0.95)';  // all instances — cyan
const BM_LOCAL_C  = '#ffe566';                 // this instance — gold


// ── Helpers ───────────────────────────────────────────────────────────────────

function fmtHz(hz: number) {
  return hz >= 1000 ? (hz / 1000).toFixed(1) + ' kHz' : hz + ' Hz';
}

function fmtRecTime(s: number) {
  const h = Math.floor(s / 3600), m = Math.floor((s % 3600) / 60), sec = s % 60;
  return `${h}:${String(m).padStart(2,'0')}:${String(sec).padStart(2,'0')}`;
}

// ── Server-side NR (DSP insert) descriptors — shapes match the server's
//    dsp_filters paramInfo/filterInfo JSON (all values are strings on the wire)
export interface DspParamDesc {
  name:          string;
  type?:         string;   // 'float' | 'int' | 'bool' | free text
  default?:      string;
  min?:          string;
  max?:          string;
  description?:  string;
  runtime_safe?: boolean;
}
export interface DspFilterDesc {
  name:         string;
  description?: string;
  params?:      DspParamDesc[];
}

function fmtParamName(n: string) {
  return n.replace(/_/g, ' ').toUpperCase();
}
function dspStep(min: number, max: number) {
  const r = max - min;
  if (r <= 1)   return 0.01;
  if (r <= 10)  return 0.1;
  if (r <= 100) return 1;
  return Math.pow(10, Math.floor(Math.log10(r)) - 2);
}
function fmtDspVal(v: number, step: number) {
  return v.toFixed(step < 0.1 ? 2 : step < 1 ? 1 : 0);
}

function StepSlider({
  value, min, max, step, format, onChange,
}: {
  value: number; min: number; max: number; step: number;
  format: (v: number) => string; onChange: (v: number) => void;
}) {
  const styles = usePopupStyles(makeStyles);
  const clamp = (v: number) => Math.min(max, Math.max(min, v));
  return (
    <View style={styles.stepSlider}>
      <TouchableOpacity style={styles.stepSliderBtn} hitSlop={8}
        onPress={() => onChange(clamp(value - step))}>
        <Text style={styles.stepSliderBtnTxt}>−</Text>
      </TouchableOpacity>
      <Text style={styles.stepSliderVal}>{format(value)}</Text>
      <TouchableOpacity style={styles.stepSliderBtn} hitSlop={8}
        onPress={() => onChange(clamp(value + step))}>
        <Text style={styles.stepSliderBtnTxt}>+</Text>
      </TouchableOpacity>
    </View>
  );
}

// ── Sub-components ─────────────────────────────────────────────────────────────

function SectionLabel({ label, icon, first }: { label: string; icon?: SectionIconName; first?: boolean }) {
  const styles = usePopupStyles(makeStyles);
  const pt = usePopupTheme();
  const C = menuC(pt);
  return (
    <View style={[styles.sectionBar, first && styles.sectionBarFirst]}>
      <View style={styles.sectionRow}>
        {icon && <SectionIcon name={icon} size={16} color={pt.metal ? pt.label : C.sectionC} />}
        <Text style={styles.sectionLabel}>{label}</Text>
      </View>
    </View>
  );
}

// ── Keyboard navigation (BRIEF-inputs §6, in-panel layer) ─────────────────────
//
// ★ The primitives learn about focus; the 1000-line sheet is not restructured.
// Every Btn registers itself on mount, so the navigable grid is derived from the
// JSX that already exists — mount order IS reading order — and new menu rows are
// automatically navigable without anyone remembering to wire them up.
//
// Rows come from BtnRow via context, which gives the natural 2-D shape: up/down
// moves between rows, left/right within one.
// ★ The machinery itself now lives in PanelNav.tsx — it is shared with StepPicker,
// AudioSheet and ModeSelector, and is what a game controller's D-pad will drive
// (briefs/BRIEF-controls-keyboard-and-gamepad.md). MenuSheet keeps only the wiring.
function BtnRow({ children, col }: { children: React.ReactNode; col?: boolean }) {
  const styles = usePopupStyles(makeStyles);
  return (
    <NavRow>
      <View style={[styles.btnRow, col && styles.btnRowCol]}>{children}</View>
    </NavRow>
  );
}

function Btn({ label, active, danger, onPress, full, style, icon, skipNav, pip, a11y }: {
  /** '' with an `icon` = an icon-only key (give it `a11y`). */
  label: string; active?: boolean; danger?: boolean;
  /** What a screen reader says — required in practice for an icon-only key. */
  a11y?: string;
  onPress?: () => void; full?: boolean; style?: object; icon?: SectionIconName;
  /** Keep OUT of the keyboard focus order — used for buttons that open the receiver's own
   *  pages, where none of our shortcuts apply. See useNavButton. */
  skipNav?: boolean;
  /** Silver / black: the input-selector LED pip. Defaults to "this key has an on/off state"
   *  (`active` given) — a key in an exclusive or toggle group; plain actions pass no `active`. */
  pip?: boolean;
}) {
  const styles = usePopupStyles(makeStyles);
  const pt = usePopupTheme();
  const C = menuC(pt);
  // ★ Scroll-into-view is now MEASURED against the ScrollView's content node
  // (revealIn, inside useNavButton) rather than estimated as `row * 46`, which
  // assumed a uniform row height and was wrong for anything nested or unevenly
  // sized.
  const { focused, viewRef } = useNavButton(onPress, skipNav);
  if (pt.metal) {
    // ★ §10.3: a dome key; selection shows by its LED pip and a lit legend, never a gold fill.
    return (
      <PopupKey ref={viewRef as any} label={label} active={!!active} pip={pip ?? active !== undefined}
        danger={danger} onPress={onPress} focused={focused} height={36} fontSize={12}
        style={[{ minWidth: 58 }, full && styles.btnFull, style]} accessibilityLabel={a11y ?? label}
        icon={icon ? (c: string) => <SectionIcon name={icon} size={label ? 15 : 20} color={c} /> : undefined} />
    );
  }
  return (
    <TouchableOpacity
      ref={viewRef as any}
      style={[styles.btn, active && styles.btnActive, danger && styles.btnDanger, full && styles.btnFull,
              icon && { flexDirection: 'row', gap: 7 }, style,
              focused && styles.btnFocused]}
      onPress={onPress} hitSlop={4} activeOpacity={0.7}
      accessibilityRole="button" accessibilityLabel={a11y ?? label}
    >
      {icon && <SectionIcon name={icon} size={label ? 15 : 20} color={active ? pt.gold.sel : C.key} />}
      {!!label && <Text style={[styles.btnText, active && styles.btnTextActive, danger && styles.btnTextDanger]}>
        {label}
      </Text>}
    </TouchableOpacity>
  );
}

/** ★ b101 ONE AERIAL, ONE LINE: the owner's name (or "Socket A"), its range and status under it, the socket on the right.
 *  Dimmed when it does not cover the dial — still pressable. Locked: shown, inert, the reason in the note under the list.
 *  React text only — the owner's words are never markup. Full width; long names wrap rather than scroll sideways. */
function AerialItem({ row, locked, label, onPress }: { row: AerialRow; locked: boolean; label: string; onPress: () => void }) {
  const styles = usePopupStyles(makeStyles);
  const pt = usePopupTheme();
  const C = menuC(pt);
  const press = locked ? () => {} : onPress;
  const { focused, viewRef } = useNavButton(press);
  const status = aerialStatus(row);
  return (
    <TouchableOpacity ref={viewRef as any} onPress={press} hitSlop={4} activeOpacity={locked ? 1 : 0.7}
      accessibilityRole="button" accessibilityState={{ selected: row.inUse, disabled: locked }}
      accessibilityLabel={`${label}${row.range ? `, ${row.range}` : ''}${status ? `, ${status}` : ''}${locked ? ' — the server owner has locked the aerial' : ''}`}
      style={[styles.btn, styles.btnFull, row.inUse && styles.btnActive, focused && styles.btnFocused,
              { flexDirection: 'row', alignItems: 'center', justifyContent: 'space-between', gap: 10,
                height: undefined, minHeight: 44, paddingVertical: 8, paddingHorizontal: 12, marginBottom: 6 },
              (row.outside || locked) && { opacity: row.inUse ? 0.8 : 0.5 }]}>
      <View style={{ flex: 1, minWidth: 0 }}>
        <Text style={[styles.btnText, row.inUse && styles.btnTextActive, { textAlign: 'left' }]}>{row.name || row.port}</Text>
        {(!!row.range || !!status) && (
          <Text style={{ color: C.notice, fontSize: 11, marginTop: 2 }}>
            {row.range}{row.range && status ? ' · ' : ''}
            <Text style={row.preferredHere ? { color: pt.gold.sel } : undefined}>{status}</Text>
          </Text>
        )}
      </View>
      {!!row.name && <Text style={[styles.btnText, { opacity: 0.8 }]}>{row.port}</Text>}
    </TouchableOpacity>
  );
}

/** The VFO needle swatches — one palette for A and B. */
const VFO_NEEDLE_SWATCHES = [
  {hex:'#ff2020',label:'Red'},    {hex:'#00ff44',label:'Green'},
  {hex:'#4499ff',label:'Blue'},   {hex:'#ffdd00',label:'Yellow'},
  {hex:'#00eeff',label:'Cyan'},   {hex:'#ff8800',label:'Orange'},
  {hex:'#ffffff',label:'White'},  {hex:'#cc44ff',label:'Purple'},
] as const;

function SwatchBtn({ hex, active, onPress, label }: { hex: string; active: boolean; onPress: () => void; label?: string }) {
  const styles = usePopupStyles(makeStyles);
  const C = menuC(usePopupTheme());
  const { focused, viewRef } = useNavButton(onPress);
  return (
    <TouchableOpacity ref={viewRef as any} hitSlop={4}
      style={[styles.swatch, { backgroundColor: hex },
              active && styles.swatchActive,
              // Focus outranks the active ring, or you cannot see where you are on the
              // colour you already have selected.
              focused && { borderColor: C.focus, borderWidth: 3 },
              !!label && styles.swatchLabelled]}
      onPress={onPress}
      accessibilityLabel={label}
    >
      {/* ★ VFO B's AUTO swatch: drawn in the colour AUTO gives now, with the word on it (dark — every auto colour is light). */}
      {!!label && <Text style={styles.swatchLabel}>{label}</Text>}
    </TouchableOpacity>
  );
}

function CmapHeaderBtn({ open, onPress, children }: {
  open: boolean; onPress: () => void; children: React.ReactNode;
}) {
  const styles = usePopupStyles(makeStyles);
  const { focused, viewRef } = useNavButton(onPress);
  return (
    <View ref={viewRef} style={focused ? styles.dropHeaderFocused : undefined}>{children}</View>
  );
}

// ── Keyboard-reachable slider ────────────────────────────────────────────────
// ★ Sliders used to be SKIPPED by keyboard focus entirely — only Btn registered, so
// the caret jumped straight past every slider and they were unreachable, not merely
// awkward. NavSlider registers as a value control: focus lands on it, left/right
// nudges it by one `step`, up/down leaves.
//
// ★ No wrapper View, deliberately. These sliders are laid out with `flex:1` inside
// rows, and wrapping them would change the layout of all twelve. Focus is shown by
// re-tinting the thumb and track instead, which is layout-free — and on a slider the
// thumb IS where the eye already is.
function NavSlider(props: React.ComponentProps<typeof Slider>) {
  const { minimumValue = 0, maximumValue = 1, step, value = 0, onValueChange } = props;
  // A slider with no explicit step still has to move by SOMETHING; a twentieth of
  // the range is a sane nudge and matches how these read on screen.
  const nudge = step && step > 0 ? step : (maximumValue - minimumValue) / 20;
  // ★ ATTACH THE REF. Without it reveal cannot measure the slider and falls back to the old
  // row-height ESTIMATE, which is why a slider landed barely in view at the foot of the sheet
  // while every button centred correctly — the buttons attach theirs and the sliders did not.
  const { focused, adjusting, viewRef } = useNavRange((dir) => {
    const next = Math.max(minimumValue, Math.min(maximumValue, value + dir * nudge));
    if (next !== value) onValueChange?.(next);
  });
  const pt = usePopupTheme();
  const C = menuC(pt);
  if (pt.metal) {
    // ★ §10.3: a slide fader. Its fill is unlit exactly where the slider's track went muted
    //   (the callers' "Off" position), so a switched-off setting still reads as off.
    return (
      <PopupFader innerRef={viewRef as any} value={value} minimumValue={minimumValue} maximumValue={maximumValue}
        step={step} onValueChange={onValueChange} onSlidingComplete={props.onSlidingComplete}
        active={props.minimumTrackTintColor !== C.track} focused={focused} adjusting={adjusting}
        style={[StyleSheet.flatten(props.style) as any, { height: 24 }]} />
    );
  }
  return (
    <Slider
      ref={viewRef as any}
      {...props}
      minimumTrackTintColor={focused ? (adjusting ? NAV_ADJUST : C.focus) : props.minimumTrackTintColor}
      thumbTintColor={focused ? (adjusting ? NAV_ADJUST : C.focus) : props.thumbTintColor}
    />
  );
}

// VFO Lock toggle — padlock-over-spectrum glyph + state label. Disabled (dimmed)
// on local hardware until native panning lands (Phase 2).
function VfoLockBtn({ locked, disabled, onPress, full }: {
  locked: boolean; disabled?: boolean; onPress?: () => void; full?: boolean;
}) {
  const styles = usePopupStyles(makeStyles);
  const pt = usePopupTheme();
  // ★ Registers itself (controller audit group C): it never did, so the pad's highlight walked past VFO lock.
  //   Disabled = not in the order (a dead stop reads as a broken pad).
  const { focused, viewRef } = useNavButton(onPress, disabled);
  if (pt.metal) {
    // A toggle: the pip lights while the VFO is LOCKED (the mockup's "🔒 LOCKED" key).
    return (
      <PopupKey ref={viewRef as any} focused={focused} label={locked ? 'LOCKED' : 'FREE'} active={locked} pip onPress={onPress} disabled={disabled}
        height={34} fontSize={12} style={full ? styles.btnFull : undefined}
        icon={() => <VfoLockIcon size={20} locked={locked} />} />
    );
  }
  return (
    <TouchableOpacity
      ref={viewRef as any}
      style={[styles.btn, { flexDirection: 'row', alignItems: 'center', justifyContent: 'center', gap: 4 }, full && styles.btnFull, disabled && { opacity: 0.4 }, focused && styles.btnFocused]}
      onPress={disabled ? undefined : onPress} disabled={disabled} hitSlop={4} activeOpacity={0.7}
    >
      <VfoLockIcon size={20} locked={locked} />
      <Text style={[styles.btnText, !locked && { color: '#3ddc84' }]}>{locked ? 'LOCKED' : 'FREE'}</Text>
    </TouchableOpacity>
  );
}

function SubLabel({ label, small }: { label: string; small?: boolean }) {
  const styles = usePopupStyles(makeStyles);
  return <Text style={[styles.subLabel, small && styles.subLabelSmall]}>{label}</Text>;
}

// ── CONTROL CUSTOMISATION (faceplates brief §1; Popup mockup `kind: 'custom'`) ────────────────
//
// ★ Every row is an INPUT SELECTOR: a label and a group of keys, exactly one lit. On the default
//   chassis they draw as the menu keys (selection lit in the controls colour, 2026-10-12). On silver/black they are dome keys
//   with a 4 × 4 LED pip (§10.3, PopupShell's PopupKey) — and SelectorKey is the ONLY place this
//   pane draws a key, so the swap lives there, not in the pane. The rows lay out through CtrlRow.

/** One key in a selector row: a legend, or (colour rows) a lit LED dot in that colour. */
function SelectorKey({ label, dot, active, onPress, a11y, width, onFocused }: {
  label?: string; dot?: string; active: boolean; onPress: () => void; a11y?: string;
  /** A fixed width — the scrolling row (KeyScrollRow) sizes every key to its whole label. */
  width?: number;
  /** ★ The highlight arrived here — the sideways-scrolling row brings the key into view (controller audit group H). */
  onFocused?: () => void;
}) {
  const styles = usePopupStyles(makeStyles);
  const pt = usePopupTheme();
  const { focused, viewRef } = useNavButton(onPress);
  const onFocusedRef = useRef(onFocused); onFocusedRef.current = onFocused;
  useEffect(() => { if (focused) onFocusedRef.current?.(); }, [focused]);
  if (pt.metal) {
    // ★★ THE SINGLE SWAP POINT (see the note above): on silver / black every selector key is a
    //   dome key with its LED pip, and a colour key shows its colour as a lit LED dot (§10.3).
    return (
      <PopupKey ref={viewRef as any} label={label} dot={dot} active={active} pip onPress={onPress}
        focused={focused} height={dot ? 30 : 32} fontSize={10} accessibilityLabel={a11y ?? label}
        style={width ? { width, paddingHorizontal: 2 } : { flex: 1, paddingHorizontal: 2 }} />
    );
  }
  return (
    <TouchableOpacity
      ref={viewRef as any}
      style={[styles.btn, styles.selKey, width ? { flex: 0, width } : null, active && styles.btnActive, focused && styles.btnFocused]}
      onPress={onPress} hitSlop={4} activeOpacity={0.7}
      accessibilityRole="button" accessibilityState={{ selected: active }}
      accessibilityLabel={a11y ?? label}
    >
      {dot
        ? <View style={[styles.selDot, { backgroundColor: dot, shadowColor: dot }]} />
        : <Text style={[styles.btnText, styles.selKeyText, active && styles.btnTextActive]}
                numberOfLines={1} adjustsFontSizeToFit minimumFontScale={0.7}>{label}</Text>}
    </TouchableOpacity>
  );
}

function SelectorRow<T extends string>({ label, choices, value, onPick, note }: {
  label: string; choices: PaneChoice<T>[]; value: T; onPick: (v: T) => void;
  /** A subtitle under the keys — what the choice costs you (TRANSPARENCY EFFECTS). */
  note?: string;
}) {
  return (
    <CtrlRow label={label} note={note}>
      <KeyScrollRow choices={choices} value={value} onPick={onPick} />
    </CtrlRow>
  );
}

/**
 * ★★★ A ROW THAT DOES NOT FIT SCROLLS — IT NEVER CUTS THE NAMES (Stuart, 2026-10-03, the SE in Display Zoom:
 * "when there is a row of buttons in the menu but the names arent long enough to see make them scroll left and
 * right with shadows and subtle arrows on either side"). CHASSIS read DEFA…, DISPLAY NI… HY… D…, LIGHT ANGLE
 * L… T… T…: equal flex keys squeezed until the legend was an ellipsis, and a choice you cannot read is a
 * choice you cannot make.
 *  ★★ MEASURED, NEVER BY DEVICE: an invisible twin lays every legend out at its natural width (the key's own
 *     font); the row's width comes from its onLayout. When the keys fit, the row is TODAY's — equal keys,
 *     nothing moves. When they do not, each key takes its whole legend and the row scrolls sideways.
 *  ★ The shadow and the ‹ › appear only on a side that HAS more to reach — an arrow that cannot move is the
 *    same lie as a control that does nothing (DecoderPanel's header run, the same rule). Tapping one nudges.
 *  ★ The chosen key is scrolled into view when the row first scrolls, so the lit choice is never off-screen.
 */
const KEY_GAP = 6;            // styles.btnRow gap
const EDGE = 26;              // the shadow's width
function KeyScrollRow<T extends string>({ choices, value, onPick }: {
  choices: PaneChoice<T>[]; value: T; onPick: (v: T) => void;
}) {
  const styles = usePopupStyles(makeStyles);
  const pt = usePopupTheme();
  const [avail, setAvail] = useState(0);
  const [textW, setTextW] = useState<Record<string, number>>({});
  // The key's own legend type, and what the key adds round it: metal = PopupKey's cap (8 + 8 padding,
  // 1 + 1 border); default = styles.selKey (4 + 4 padding, 1 + 1 border). +4 so a rounding never ellipsises.
  const legend = pt.metal
    ? { fontFamily: POPUP_FONT, fontSize: 10, fontWeight: '700' as const, letterSpacing: 1 }
    : StyleSheet.flatten([styles.btnText, styles.selKeyText]);
  const chrome = pt.metal ? 22 : 14;
  const widths = choices.map(c => (textW[c.label] ?? 0) + chrome);
  const known = choices.every(c => textW[c.label] != null);
  const total = widths.reduce((a, b) => a + b, 0) + KEY_GAP * (choices.length - 1);
  const scroll = known && avail > 0 && total > avail + 0.5;

  const ref = useRef<ScrollView | null>(null);
  const [x, setX] = useState(0);
  const [contentW, setContentW] = useState(0);
  const canL = scroll && x > 1;
  const canR = scroll && x < contentW - avail - 1;
  const nudge = (dir: 1 | -1) => {
    const to = Math.max(0, Math.min(contentW - avail, x + dir * Math.max(80, avail * 0.7)));
    ref.current?.scrollTo({ x: to, animated: true });
  };
  // ★★ …and the HIGHLIGHTED key, as a pad or keyboard walks along (controller audit group H, 2026-10-20): reveal was
  //    vertical only, so the focus walked off the row's edge and out of sight.
  const revealKey = (i: number) => {
    if (!scroll || i < 0) return;
    const left = widths.slice(0, i).reduce((a, b) => a + b + KEY_GAP, 0);
    const right = left + widths[i];
    if (left < x + EDGE) ref.current?.scrollTo({ x: Math.max(0, left - EDGE), animated: true });
    else if (right > x + avail - EDGE) ref.current?.scrollTo({ x: Math.max(0, right - avail + EDGE), animated: true });
  };
  // Bring the lit key into view once the row becomes a scroller (and when the choice moves).
  useEffect(() => {
    if (!scroll) return;
    const i = choices.findIndex(c => c.value === value);
    if (i < 0) return;
    const left = widths.slice(0, i).reduce((a, b) => a + b + KEY_GAP, 0);
    const right = left + widths[i];
    if (left < x || right > x + avail) ref.current?.scrollTo({ x: Math.max(0, right - avail + EDGE), animated: false });
  // eslint-disable-next-line react-hooks/exhaustive-deps
  }, [scroll, value]);

  const shade = pt.metal && !pt.silver ? '0,0,0' : pt.silver ? '60,58,54' : '0,0,0';
  const fade = (side: 'l' | 'r') => (
    <View pointerEvents="box-none" style={[ksr.edge, side === 'l' ? { left: 0 } : { right: 0 }]}>
      <Canvas pointerEvents="none" style={StyleSheet.absoluteFill}>
        <Rect x={0} y={0} width={EDGE} height={60}>
          <LinearGradient start={vec(0, 0)} end={vec(EDGE, 0)}
            colors={side === 'l' ? [`rgba(${shade},0.85)`, `rgba(${shade},0)`] : [`rgba(${shade},0)`, `rgba(${shade},0.85)`]} />
        </Rect>
      </Canvas>
      <TouchableOpacity hitSlop={8} onPress={() => nudge(side === 'l' ? -1 : 1)}
        accessibilityRole="button" accessibilityLabel={side === 'l' ? 'More choices to the left' : 'More choices to the right'}
        style={[ksr.arrow, side === 'l' ? { alignItems: 'flex-start' } : { alignItems: 'flex-end' }]}>
        <Text style={[ksr.arrowTxt, { color: pt.metal ? pt.legend : pt.gold.glyph }]}>{side === 'l' ? '‹' : '›'}</Text>
      </TouchableOpacity>
    </View>
  );

  return (
    <View onLayout={(e) => { const w = Math.floor(e.nativeEvent.layout.width); setAvail(p => (p === w ? p : w)); }}>
      {/* The measuring twin: every legend at its natural width, invisible and out of the layout. */}
      <View pointerEvents="none" style={ksr.twin} importantForAccessibility="no-hide-descendants" accessibilityElementsHidden>
        {choices.map(c => (
          <Text key={c.value} style={[legend, { flexShrink: 0 }]} numberOfLines={1}
            onLayout={(e) => { const w = Math.ceil(e.nativeEvent.layout.width);
                               setTextW(p => (p[c.label] === w ? p : { ...p, [c.label]: w })); }}>
            {c.label}
          </Text>
        ))}
      </View>
      {scroll ? (
        <NavRow>
          <View>
            <ScrollView ref={ref} horizontal showsHorizontalScrollIndicator={false} scrollEventThrottle={16}
              onScroll={(e) => setX(e.nativeEvent.contentOffset.x)}
              onContentSizeChange={(w) => setContentW(w)}
              contentContainerStyle={[styles.btnRow, { flexWrap: 'nowrap' }]}>
              {choices.map((c, i) => (
                <SelectorKey key={c.value} label={c.label} width={widths[i]} active={c.value === value}
                  onPress={() => onPick(c.value)} onFocused={() => revealKey(i)} />
              ))}
            </ScrollView>
            {canL && fade('l')}
            {canR && fade('r')}
          </View>
        </NavRow>
      ) : (
        <BtnRow>
          {choices.map(c => (
            <SelectorKey key={c.value} label={c.label} active={c.value === value} onPress={() => onPick(c.value)} />
          ))}
        </BtnRow>
      )}
    </View>
  );
}
const ksr = StyleSheet.create({
  // ★ Its own wide box: inside the row's width a legend would be measured already cut short.
  twin:     { position: 'absolute', left: 0, top: 0, width: 4000, flexDirection: 'row', opacity: 0 },
  edge:     { position: 'absolute', top: 0, bottom: 0, width: EDGE, overflow: 'hidden' },
  arrow:    { flex: 1, justifyContent: 'center', paddingHorizontal: 2 },
  arrowTxt: { fontSize: 18, fontWeight: '700', opacity: 0.85, marginTop: -2 },
});

/** A pane's ‹ BACK header. Default: today's bar. Silver / black: the mockup's small ‹ dome key
 *  beside the pane's engraved title. */
function BackRow({ title, onPress }: { title: string; onPress: () => void }) {
  const styles = usePopupStyles(makeStyles);
  const pt = usePopupTheme();
  if (pt.metal) {
    return (
      <View style={styles.backRowMetal}>
        <PopupKey label="‹" onPress={onPress} height={30} fontSize={16} style={{ width: 40 }}
          accessibilityLabel="Back" />
        <Text style={[styles.backRowTitle, { flexShrink: 1 }]} numberOfLines={1} adjustsFontSizeToFit minimumFontScale={0.7}>{title}</Text>
      </View>
    );
  }
  /* ★ The title SHRINKS to fit beside BACK, never runs past the box (Stuart, 2026-10-03, the SE in Display Zoom:
   *  "‹ BACKCONTROL CUSTOMISATION" — no gap, and the title out through the right edge). */
  return (
    <TouchableOpacity style={[styles.backRow, { gap: 12 }]} onPress={onPress} activeOpacity={0.7}>
      <Text style={[styles.backRowChevron, { flexShrink: 0 }]}>‹  BACK</Text>
      <Text style={[styles.backRowTitle, { flexShrink: 1, textAlign: 'right' }]} numberOfLines={1}
            adjustsFontSizeToFit minimumFontScale={0.7}>{title}</Text>
    </TouchableOpacity>
  );
}

/** One row of the pane: its label, its keys, and an optional note under them. Default chassis:
 *  label ABOVE the keys, exactly as before (the two inner views reproduce the old gaps). Silver /
 *  black: the mockup's layout — an engraved 96 pt label beside the keys. */
function CtrlRow({ label, note, children }: { label: string; note?: string; children: React.ReactNode }) {
  const styles = usePopupStyles(makeStyles);
  return (
    <View style={styles.ctrlRow}>
      <View style={styles.ctrlLine}>
        <Text style={styles.ctrlLabel}>{label}</Text>
        <View style={styles.ctrlKeys}>{children}</View>
      </View>
      {!!note && <Text style={styles.selNote}>{note}</Text>}
    </View>
  );
}

const FINE_CHOICES = FINE_SENS.map((v) => ({ value: v, label: FINE_SENS_LABEL[v] }));

function ControlCustomisationPane({
  onBack, drumMode, onDrumMode, drumFine, onDrumFine, vfoKeys, onVfoKeys, zoomKeys, onZoomKeys,
  wheelAction, onWheelAction, mediaSkip, onMediaSkip, hapticsEnabled, onHaptics, hapticsHardware,
  ptrFreqOn = true, onPtrFreq,
}: {
  onBack: () => void;
  drumMode: 'normal' | 'precise';           onDrumMode?: (m: 'normal' | 'precise') => void;
  drumFine?: FineSens;                      onDrumFine?: (v: FineSens) => void;
  vfoKeys: boolean;                         onVfoKeys?: (on: boolean) => void;
  zoomKeys: boolean;                        onZoomKeys?: (on: boolean) => void;
  wheelAction: 'zoom' | 'tune';             onWheelAction?: (m: 'zoom' | 'tune') => void;
  ptrFreqOn?: boolean;                      onPtrFreq?: (on: boolean) => void;
  mediaSkip: 'step' | 'bookmark';           onMediaSkip?: (m: 'step' | 'bookmark') => void;
  hapticsEnabled: boolean;                  onHaptics?: (on: boolean) => void;
  hapticsHardware: boolean;
}) {
  const styles = usePopupStyles(makeStyles);
  // ★ App-wide, not per server (FaceplateContext) — the faceplate is the hardware in your hand.
  const { settings: fp, setDisplay, setText, set, setTransparency, autoTransparency: auto,
          maxRefreshHz, frameRateAutoHz, setMotion, tiltDriving, texturesAuto } = useFaceplateSettings();
  // ★ While the DEVICE chose OFF (never once the user has picked), say so — otherwise a new user on
  //   an old phone sees solid panels, the ON key unlit, and no reason why.
  const autoNote = !fp.transparencyExplicit && auto.reason ? AUTO_REASON_NOTE[auto.reason] : null;
  const texts = textChoices(fp.display);
  const ui = useUiScale();
  const portraitScheme = usePortraitScheme(ui.W);
  // ★ Asked once per opening: can this device change its icon? (null until the answer comes back.)
  const [iconOk, setIconOk] = useState<boolean | null>(null);
  useEffect(() => { let live = true; appIconSupported().then(v => { if (live) setIconOk(v); }); return () => { live = false; }; }, []);
  // ★★ 12-11 SLOW STICK = FINE — this device's, and only once a game controller WITH STICKS has been seen here
  const [stickFine, setStickFine] = useState<FineSens>(stickFineSens());
  const [sticks, setSticks] = useState(stickPadSeen());
  useEffect(() => {
    let live = true;
    void loadStickFine().then(() => { if (live) { setStickFine(stickFineSens()); setSticks(stickPadSeen()); } });
    const l = addStickPadSeenListener(() => { if (live) setSticks(true); });
    return () => { live = false; l.remove(); };
  }, []);
  return (
    <View style={styles.subPanel}>
      <BackRow title="CONTROL CUSTOMISATION" onPress={onBack} />

      {/* ── FACEPLATE ── */}
      <SubLabel label="FACEPLATE" />
      <SelectorRow label="CHASSIS" choices={CHASSIS_CHOICES} value={fp.chassis}
        onPick={(v: Chassis) => set({ chassis: v })} />
      {/* ★ Display has side effects (resolver §1): Nixie takes the controls to neon and locks the
          text; leaving it with neon controls puts them on amber. withDisplay() owns all of that. */}
      <SelectorRow label="DISPLAY" choices={DISPLAY_CHOICES} value={fp.display} onPick={setDisplay} />
      <CtrlRow label="CONTROLS">
        <BtnRow>
          {CONTROLS.map(c => (
            <SelectorKey key={c} dot={controlsDot(fp.chassis, c)} a11y={`${COLOUR_NAMES[c]} controls`}
              active={fp.controls === c} onPress={() => set({ controls: c })} />
          ))}
        </BtnRow>
      </CtrlRow>
      {/* ★★ TEXT offers ONLY what the display technology came in (§1) — never white on a VFD —
          and under Nixie it is a note, not a greyed row of keys that do nothing (§2). */}
      <CtrlRow label="TEXT">
        {texts ? (
          <BtnRow>
            {texts.map(t => (
              <SelectorKey key={t} dot={LED[t].core} a11y={`${COLOUR_NAMES[t]} text`}
                active={fp.text === t} onPress={() => setText(t)} />
            ))}
          </BtnRow>
        ) : (
          <Text style={styles.selNote}>{TEXT_LOCKED_NOTE}</Text>
        )}
      </CtrlRow>
      <SelectorRow label="SIGNAL METER" choices={METER_CHOICES} value={fp.meter}
        onPick={(v: SignalMeter) => set({ meter: v })} />
      {/* ★★ ICON & ART (Stuart, 2026-10-04): the app icon and the Now Playing art in the illumination colours.
          The art follows at once; the icon changes only on this pick (iOS confirms each change). Where the
          device cannot change its icon the row is the art alone, and says so.
          ★ Android (2026-10-05): the launcher alias switches when the app leaves the screen, and some launchers
          re-add the icon elsewhere — its note says so. */}
      <CtrlRow label={iconOk ? 'ICON & ART' : 'ART'}
        note={iconOk ? (Platform.OS === 'android' ? ICON_NOTE_ANDROID : ICON_NOTE) : iconOk === false ? ART_ONLY_NOTE : undefined}>
        <BtnRow>
          {ICON_COLOURS.map(c => (
            <SelectorKey key={c} dot={LED[c].core} a11y={`${COLOUR_NAMES[c]} icon and art`}
              active={fp.iconColour === c}
              onPress={() => { set({ iconColour: c }); if (iconOk) void setAppIcon(c); }} />
          ))}
        </BtnRow>
      </CtrlRow>
      {/* ★★ LIGHT ANGLE (lighting brief §4): where the light on the metal comes from — the sheen, the hot-spot,
          the gloss reflection and the screws move together. Only on silver / black (no metal on default:
          a key that did nothing), and only while tilt is not driving the light (faceplate.ts decides). */}
      {lightAngleRowShown(fp.chassis, tiltDriving) && (
        <SelectorRow label="LIGHT ANGLE" choices={LIGHT_ANGLE_CHOICES} value={fp.lightAngle}
          onPick={(v: LightAngle) => set({ lightAngle: v })} />
      )}
      {/* ★★★ ONE switch for every see-through surface — the deck, the decoder boxes, the menus
          (Stuart, 2026-09-30). It replaced the boxes' own Transparent / Solid row. The keys show
          what is ON SCREEN (the device's default until the user picks); a pick is stored as theirs. */}
      <SelectorRow label="TRANSPARENCY EFFECTS" choices={TRANSPARENCY_CHOICES} value={fp.transparency}
        onPick={setTransparency}
        note={autoNote ? `${TRANSPARENCY_NOTE}\n${autoNote}` : TRANSPARENCY_NOTE} />
      {/* ★★ HIGH-RESOLUTION TEXTURES (Stuart, 2026-10-11): the metal faceplates' glows, key lights and drum artwork at
          full or half resolution. Shown with silver / black (where they are). AUTO says what it chose. */}
      {fp.chassis !== 'default' && (
        <SelectorRow label="HIGH-RESOLUTION TEXTURES" choices={TEXTURE_CHOICES} value={fp.textures}
          onPick={(v: Textures) => set({ textures: v })}
          note={`${TEXTURES_NOTE}\nAuto · ${texturesAuto === 'high' ? 'High' : 'Standard'} on this device`} />
      )}
      {/* ★★ FRAME RATE (power audit 2026-10-01; AUTO / 30 Hz 2026-10-12): AUTO / <panel max> / 60 / 30, live, on
          every panel that reports its rate (faceplate.ts frameRateChoices). While AUTO is lit the note says what it
          is running at now, as HIGH-RESOLUTION TEXTURES' AUTO does. */}
      {(() => {
        const rates = frameRateChoices(maxRefreshHz);
        const top = Math.round(maxRefreshHz ?? 60);
        return rates ? (
          <SelectorRow label="FRAME RATE" choices={rates} value={fp.frameRate}
            onPick={(v: FrameRate) => set({ frameRate: v })}
            note={fp.frameRate === 'auto'
              ? `${FRAME_RATE_NOTE}\nAuto · ${frameRateAutoHz > 0 ? frameRateAutoHz : top} Hz on this device now`
              : FRAME_RATE_NOTE} />
        ) : null;
      })()}

      {/* ── TUNING & ZOOM — moved from the menu's CONTROLS section, behaviour unchanged ── */}
      <SubLabel label="TUNING & ZOOM" />
      {/* Drum or HiFi tuner keys, per control. Deliberately two rows rather than one switch:
          mixing them (keys to tune, drum to zoom) is a real preference, and it is also the
          accessibility route — a labelled target for anyone who cannot make a drag gesture. */}
      <SelectorRow label="TUNE" value={vfoKeys ? 'keys' : 'drum'}
        choices={[{ value: 'drum', label: 'DRUM' }, { value: 'keys', label: 'KEYS' }]}
        onPick={(v: string) => onVfoKeys?.(v === 'keys')}
        /* ★ 2026-10-05: in DAB the tuning control is ALWAYS the keys (a drum flick stepped multiplexes
           faster than the server could re-acquire) — said here so this row is not read as ignored. */
        note="In DAB, tuning is always the keys — one press, one multiplex." />
      <SelectorRow label="ZOOM" value={zoomKeys ? 'keys' : 'drum'}
        choices={[{ value: 'drum', label: 'DRUM' }, { value: 'keys', label: 'KEYS' }]}
        onPick={(v: string) => onZoomKeys?.(v === 'keys')} />
      {/* ★★ PORTRAIT CONTROLS (Stuart, 2026-11-08) — a tablet held upright only: anywhere else there is one deck and
          the row would do nothing (AGENTS.md — never a dead control). The choice is kept for THIS window width
          (services/portraitScheme), so split screen or a freeform window gets its own best fit. */}
      {!IS_TV && ui.isTablet && ui.isPortrait && (
        <SelectorRow label="PORTRAIT CONTROLS" value={portraitScheme}
          choices={[{ value: 'wide', label: 'WIDE' }, { value: 'tall', label: 'TALL' }]}
          onPick={(v: PortraitScheme) => setPortraitScheme(ui.W, v)}
          note={'WIDE puts tune and zoom at the screen\u2019s edges, under your thumbs, and leaves more of the waterfall clear. '
              + 'TALL has bigger keys. Kept for this window size \u2014 split screen or a smaller window picks its own best fit.'} />
      )}
      {/* DRUM FEEL is the old DRUMS NORMAL/PRECISE, renamed: the pane now has several drum rows. */}
      <SelectorRow label="DRUM FEEL" value={drumMode}
        choices={[{ value: 'normal', label: 'NORMAL' }, { value: 'precise', label: 'PRECISE' }]}
        onPick={(v: 'normal' | 'precise') => onDrumMode?.(v)} />
      {/* ★★ 12-11 FINE BY SPEED (Stuart): a finger held on the tune drum and crept along steps a tenth of the step. Only
          while the drum tunes (KEYS: there is no drum to creep) and only on a screen whose drum does it (onDrumFine). */}
      {!!onDrumFine && !vfoKeys && (
        <SelectorRow label="SLOW DRUM = FINE" value={drumFine ?? 'medium'} choices={FINE_CHOICES}
          onPick={(v: FineSens) => onDrumFine(v)}
          note={'Keep your finger on the tuning drum and move it very slowly: it tunes in a tenth of the step (50 Hz on a 500 Hz step), a click at a time. A normal drag or a flick tunes as before. HIGH counts more of your movement as slow; OFF never steps fine.'} />
      )}
      {sticks && (
        <SelectorRow label="SLOW STICK = FINE" value={stickFine} choices={FINE_CHOICES}
          onPick={(v: FineSens) => { setStickFineSens(v); setStickFine(v); }}
          note={'A game controller\u2019s left stick turned slowly tunes in a tenth of the step; turned at a normal speed it steps as usual.'} />
      )}
      {/* ★ ONE question for pointing devices, not a layout matrix. The vertical wheel is the only
          input every device has; the OTHER control lands automatically on whatever orthogonal
          axis exists (horizontal wheel, tilt wheel, trackpad left/right). */}
      <SelectorRow label="WHEEL" value={wheelAction}
        choices={[{ value: 'zoom', label: 'ZOOM' }, { value: 'tune', label: 'TUNE' }]}
        onPick={(v: 'zoom' | 'tune') => onWheelAction?.(v)} />
      {/* ★★ b101 FREQUENCY AT POINTER — beside the wheel, as on the web (CONTROLS → MOUSE). Only once a mouse or trackpad
          has been seen here (or on a Mac): a touch has no hover, so on touch alone the row would do nothing. */}
      {!!onPtrFreq && (
        <SelectorRow label="FREQUENCY AT POINTER" value={ptrFreqOn ? 'on' : 'off'}
          choices={[{ value: 'off', label: 'OFF' }, { value: 'on', label: 'ON' }]}
          onPick={(v: string) => onPtrFreq(v === 'on')}
          note="A mouse or trackpad over the waterfall shows the frequency a click there would tune to, and the bookmark under it." />
      )}
      {/* Lock-screen / car-stereo skip buttons: tune by step, or jump bookmarks like the VTS arrows. */}
      <SelectorRow label="MEDIA ⏮⏭" value={mediaSkip}
        choices={[{ value: 'step', label: 'TUNE STEP' }, { value: 'bookmark', label: 'BOOKMARK' }]}
        onPick={(v: 'step' | 'bookmark') => onMediaSkip?.(v)} />

      {/* ── FEEL ── */}
      <SubLabel label="FEEL" />
      {feelRows(hapticsHardware).map(r => r === 'haptics' ? (
        // ★ Its own row now, not a key squeezed onto the drums row: it covers every dome key as
        //   well as the drums (§5). Hidden with no haptic motor — a switch that can do nothing.
        <SelectorRow key={r} label="HAPTICS" value={hapticsEnabled ? 'on' : 'off'}
          choices={[{ value: 'off', label: 'OFF' }, { value: 'on', label: 'ON' }]}
          onPick={(v: string) => onHaptics?.(v === 'on')} />
      ) : r === 'steadyLeds' ? (
        <SelectorRow key={r} label="STEADY LEDS" value={fp.steadyLeds ? 'on' : 'off'}
          choices={[{ value: 'off', label: 'OFF' }, { value: 'on', label: 'ON' }]}
          onPick={(v: string) => set({ steadyLeds: v === 'on' })} />
      ) : (
        // ★★ MOTION EFFECTS (lighting brief §3): follows the OS's Reduce Motion / Remove animations until
        //   picked — the keys show what is ON SCREEN, and a pick is stored as the user's from then on.
        //   OFF forces steady LEDs; steady LEDs never force motion off (someone sensitive to PWM may still
        //   want the light to move).
        <SelectorRow key={r} label="MOTION EFFECTS" choices={MOTION_CHOICES} value={fp.motionEffects}
          onPick={(v: MotionEffects) => setMotion(v)} note={MOTION_NOTE} />
      ))}
    </View>
  );
}

/**
 * iCloud sync: the on/off switch and, more importantly, whether it is WORKING.
 *
 * ★ A sync that has silently stopped is worse than one that never started —
 * the user believes their favourites and bookmarks are covered. So this reports
 * the last error rather than only the happy state, and says nothing at all on a
 * platform where iCloud does not exist rather than showing a dead control.
 */
function ICloudRow() {
  const [s, setS] = useState<SyncStatus>(getSyncStatus());
  const [resetting, setResetting] = useState(false);
  useEffect(() => {
    void loadSyncEnabled();
    return onSyncStatus(setS);
  }, []);
  // ★ Destructive and remote, so it CONFIRMS. Everything else in this menu is a
  // toggle you can flip back; this reaches other devices and cannot be undone.
  const onReset = useCallback(() => {
    appAlert(
      'Replace iCloud with this device?',
      'iCloud is replaced by what is on this iPhone. Nothing here is deleted.\n\n'
      + 'Anything NOT on this iPhone is deleted everywhere — including favourites or '
      + 'bookmarks added on the watch that never reached this device. Your other devices '
      + 'will remove them when they next sync.\n\n'
      + 'Use this to clear entries left behind by an old build or a device you no longer have.',
      [
        { text: 'Cancel', style: 'cancel' },
        { text: 'Replace', style: 'destructive', onPress: () => {
          setResetting(true);
          resetCloudToThisDevice().finally(() => setResetting(false));
        } },
      ],
    );
  }, []);
  if (!s.supported) return null;
  const when = s.lastSyncAt
    ? new Date(s.lastSyncAt).toLocaleTimeString([], { hour: '2-digit', minute: '2-digit' })
    : null;
  return (<>
    <SectionLabel label="iCLOUD SYNC" icon="instance" />
    <BtnRow>
      <Btn label="ON"  active={s.enabled}  onPress={() => { void setSyncEnabled(true); }} />
      <Btn label="OFF" active={!s.enabled} onPress={() => { void setSyncEnabled(false); }} />
    </BtnRow>
    <SubLabel small label={
      !s.enabled          ? 'Off — favourites and bookmarks stay on this device.'
      : s.lastError       ? `⚠ ${s.lastError}`
      : !s.available      ? 'Waiting for iCloud — sign in to iCloud in Settings.'
      : when              ? `Synced ${when}.`
      :                     'Syncing…'
    } />
    {/* Sync MERGES, so anything already in iCloud keeps coming back — including
        entries from a build or a device that is long gone. This is the only way
        to say "throw that away", and it needs a person to mean it. */}
    {s.enabled && (<>
      <BtnRow>
        <Btn label={resetting ? 'REPLACING…' : 'REPLACE iCLOUD WITH THIS DEVICE'}
             onPress={resetting ? () => {} : onReset} />
      </BtnRow>
      <SubLabel small label="Clears leftovers from an old build or a device you no longer have." />
      {/* ★ Evidence, not inference. A resurrecting entry has several possible
          causes that look identical from the outside; this shows which one it
          is — every item on both sides with the key it resolves to and its
          timestamp, plus the tombstones and the deletion snapshot. */}
      <BtnRow>
        <Btn label="SHARE SYNC DIAGNOSTIC" onPress={() => {
          syncDiagnostic()
            .then((text) => Share.share({ message: text }))
            .catch((e) => appAlert('Diagnostic failed', String(e?.message ?? e)));
        }} />
      </BtnRow>
    </>)}
  </>);
}

function OptRow({ children }: { children: React.ReactNode }) {
  const styles = usePopupStyles(makeStyles);
  return <View style={[styles.btnRow, styles.optRow]}>{children}</View>;
}

function SegBtn({ label, active, onPress }: { label: string; active: boolean; onPress: () => void; key?: React.Key }) {
  const styles = usePopupStyles(makeStyles);
  const pt = usePopupTheme();
  if (pt.metal) {
    return <PopupKey label={label} active={active} pip onPress={onPress} height={32} fontSize={11} style={{ minWidth: 54 }} />;
  }
  return (
    <TouchableOpacity style={[styles.btn, active && styles.btnActive]} onPress={onPress} hitSlop={4} activeOpacity={0.7}>
      <Text style={[styles.btnText, active && styles.btnTextActive]}>{label}</Text>
    </TouchableOpacity>
  );
}

// ── Decoder settings (skin v6.3.2 lsv-mp-dec-settings-panel, REAL wiring) ─────
// RTTY: preset/shift/baud/encoding/invert; WEFAX: LPM. Settings live in the
// menu (not the decoder panel); changing one while running re-attaches.

function RttySettingsRows({ s, onChange }: { s: RttySettings; onChange: (s: RttySettings) => void }) {
  const presetKey = Object.entries(RTTY_PRESETS).find(([, p]) =>
    p.shift === s.shift && p.baud === s.baud && p.encoding === s.encoding && p.inverted === s.inverted && !!p.auto === !!s.auto
    && (p.stop ?? 1.5) === (s.stop ?? 1.5) && !p.usos === !s.usos)?.[0] ?? '';
  // ★ The full manual spec (utils/rttySpec.ts). A hand-picked value turns AUTO off; under AUTO nothing manual is lit.
  const set = (patch: Partial<RttySettings>) => onChange({ ...s, ...patch, auto: false });
  const man = !s.auto;
  const ascii = s.encoding === 'ASCII', sitor = s.encoding === 'CCIR476';
  return (
    <>
      <SubLabel label="Preset" />
      <OptRow>{([['auto', 'AUTO'], ['ham', 'HAM'], ['weather', 'WX'], ['sitor-b', 'SITOR-B']] as const).map(([k, l]) => (
        <SegBtn key={k} label={l} active={presetKey === k} onPress={() => onChange({ ...RTTY_PRESETS[k] })} />
      ))}</OptRow>
      <SubLabel label="Shift (Hz)" />
      <OptRow>{RTTY_SHIFTS.map(v => (
        <SegBtn key={v} label={String(v)} active={man && s.shift === v} onPress={() => set({ shift: v })} />
      ))}</OptRow>
      <SubLabel label="Baud" />
      {RTTY_BAUD_ROWS.map((row, i) => (
        <OptRow key={i}>{row.map(v => (
          <SegBtn key={v} label={String(v)} active={man && s.baud === v} onPress={() => set({ baud: v })} />
        ))}</OptRow>
      ))}
      <SubLabel label="Encoding" />
      <OptRow>{(['ITA2', 'ASCII', 'CCIR476'] as const).map(v => (
        <SegBtn key={v} label={RTTY_ENCODING_LABELS[v]} active={man && s.encoding === v}
                onPress={() => set({ encoding: v, ...(v === 'ASCII' && (s.stop ?? 1.5) === 1.5 ? { stop: 1 } : {}) })} />
      ))}</OptRow>
      {ascii && (<>
        <SubLabel label="Data bits" />
        <OptRow>{([7, 8] as const).map(v => (
          <SegBtn key={v} label={String(v)} active={man && (s.dataBits ?? 7) === v} onPress={() => set({ dataBits: v })} />
        ))}</OptRow>
        <SubLabel label="Parity" />
        <OptRow>{RTTY_PARITIES.map(([v, l]) => (
          <SegBtn key={v} label={l} active={man && (s.parity ?? 'N') === v} onPress={() => set({ parity: v })} />
        ))}</OptRow>
      </>)}
      {!sitor && (<>
        <SubLabel label="Stop bits" />
        <OptRow>{rttyStops(s.encoding).map(v => (
          <SegBtn key={v} label={String(v)} active={man && (s.stop ?? (ascii ? 1 : 1.5)) === v} onPress={() => set({ stop: v })} />
        ))}</OptRow>
      </>)}
      <OptRow>
        <Btn label={s.inverted ? 'INVERT: ON' : 'INVERT: OFF'} active={s.inverted}
             onPress={() => set({ inverted: !s.inverted })} />
      </OptRow>
      {s.encoding === 'ITA2' && (
        <OptRow>
          <Btn label={s.usos ? 'UNSHIFT ON SPACE: ON' : 'UNSHIFT ON SPACE: OFF'} active={!!s.usos}
               onPress={() => set({ usos: !s.usos })} />
        </OptRow>
      )}
    </>
  );
}

// ── Main component ─────────────────────────────────────────────────────────────

function MenuSheetBody({
  visible, serverName, serverUrl,
  colormap, dbMin, dbMax, onColormap, onDbMin, onDbMax,
  filterLow, filterHigh, bwEdgeMax = 6000, onFilterLow, onFilterHigh, onFilterBoth,
  nr = false, onNr, nb = false, onNb, recording = false, onRec, recSeconds = 0,
  snrSquelch = -999, onSnrSquelch,
  localSquelch = -100, onLocalSquelch,
  localNR = 0, onLocalNR, notchOn = false, onNotch, eibiEnabled = true, onEibiToggle, kiwiSquelch = 0, onKiwiSquelch,
  fmSquelch  = -999, onFmSquelch, isFmMode = false,
  serverLabel = null, onOwrxSquelch, onOwrxNr, owrxDspDefaults,
  serverDspEnabled = false, serverDspFilter = '', serverDspParams = {},
  dspFilters = [], dspError = null, onServerDsp, onServerDspFilter, onServerDspParam,
  signalMode = 'snr', onSignalMode,
  displayStyle = 'amber', onDisplayStyle,
  drumMode = 'normal', onDrumMode, drumFine, onDrumFine, onCentreVfo, vfoLocked = true, onToggleVfoLock, onHideControls, onKeyHelp, onPadGuide, onControllers,
  mediaSkip = 'step', onMediaSkip,
  onDispReset, onDispSaveServer, onDispSaveGlobal,
  hapticsEnabled = false, onHaptics, hapticsHardware = true,
  vfoKeys = false, zoomKeys = false, onVfoKeys, onZoomKeys,
  wheelAction = 'zoom', onWheelAction,
  ptrFreqOn = true, onPtrFreq,
  vtsName = '', vtsFreq,
  onVtsNext, onVtsPrev,
  profiles = [], activeProfileId, sdrUsage = {}, clientCount = 0, onSelectProfile, serverType = 'ubersdr',
  vibeAdminUrl, vibeSetupUrl,
  dabProgrammes = [], activeDabId, onSelectDab, dabSpeed = 1, onDabSpeed,
  searchBookmarks = [], searchBands = [], onSearchTune,
  userBookmarks = [], currentFreq = 0, currentMode = '',
  onAddBookmark, onDeleteBookmark, onExportBookmarks, onImportBookmarks, onPickImportFile,
  onClose, onBack, onLocalHardware, radioModel, isTcp, onAdminLink,
  antennas, antennaInUse, antennaLocked, antennaNames, antennaPorts, antennaFreqHz, antennaBandInputs, antennaSwitchState, antennaOwner, onAntenna,
  adminSet = false, adminOk = false, adminRefused = false, adminFailReason = null, onAdminUnlock,
  onResetSettings, onReplayTour, onDisplaySettings,
  serverVersion = null, isVibeServer = false, onAbout, onRecordings, pocketWifi = null,
  onZoomIn, onZoomOut, onZoomMin, onZoomMax, onSetDefault, isDefaultInstance = false,
  isFavourite = false, onToggleFavourite,
  decMode = null, decOn = false, onDecToggle,
  spotsKind = null, onSpotsToggle, onSpotsMap,
  rttySettings, onRttySettings,
  wefaxLpm = 120, onWefaxLpm,
  vfoNeedle = '#ffffff', onVfoNeedle, vfoNeedleB = VFO_B_AUTO, onVfoNeedleB,
  vfoIntensity = 5, onVfoIntensity,
  vfoFrost = 0, onVfoFrost,
  bgOpacity = 3, onBgOpacity, hasBgImage = false,
  wfCoarse = 'auto', onWfCoarse,
  autoContrast = 5, onAutoContrast,
  spatialSmooth = true, onSpatialSmooth,
  wfBrightness = WF_BRIGHT_BASE, onWfBrightness,
  wfContrast = 0, onWfContrast,
  wfSharpness = 5, onWfSharpness,
  specShow = true, onSpecShow,
  specSmoothing = 5, onSpecSmoothing,
  avgFrames = 1, onAvgFrames,
  specFloor = 0, onSpecFloor, visualGain = 0, onVisualGain,
  specPeakScale = 10, onSpecPeakScale,
  peakHold = false, onPeakHold,
  knownLabels = true, onKnownLabels,
  frameRate = '20fps', onFrameRate, wfScroll = 'sharp', onWfScroll, wfBoost = true, onWfBoost, wfSpeedNums = null, linkMode = 'adaptive', onLinkMode,
  smoothTune = true, onSmoothTune,
  onSpecRatio,
}: MenuSheetProps) {
  const styles = usePopupStyles(makeStyles);
  const pt = usePopupTheme();
  const C = menuC(pt);

  const translateY = useRef(new Animated.Value(SHEET_H)).current;
  const sheetDrag = useSheetDrag(onClose);   // ★ the grab handle drags it closed (PopupShell useSheetDrag)
  const [cmapOpen, setCmapOpen] = useState(false);
  /** ★ Cleared the moment it is submitted — this gets typed at a club night with people behind
   *  you, the same reason the server screen's box is dots by default. */
  const [menuAdminPw, setMenuAdminPw] = useState('');
  const menuAdminRef = useRef<TextInput | null>(null);
  // ★ By pad: Enter on the box opens the controller keyboard in password mode, ↵ unlocks (decided 10-20).
  const menuAdminPwRef = useRef(menuAdminPw); menuAdminPwRef.current = menuAdminPw;
  const onAdminUnlockRef = useRef(onAdminUnlock); onAdminUnlockRef.current = onAdminUnlock;
  const menuAdminField = usePadField({
    ref: menuAdminRef, mode: 'password', title: 'Admin password',
    getValue: () => menuAdminPwRef.current, setValue: setMenuAdminPw,
    onSubmit: (v) => { if (v) { onAdminUnlockRef.current?.(v); setMenuAdminPw(''); } },
  });

  // Responsive sheet geometry — SHEET_H is a module constant measured in
  // PORTRAIT, so in landscape a bottom-anchored 700pt sheet pokes past the top
  // of the screen (unscrollable) and full-bleed width runs under the Dynamic
  // Island. Recompute per orientation and inset-clear in landscape.
  const { width: winW, height: winH } = useWindowDimensions();
  const sheetInsets = useSafeAreaInsets();
  const isLandscape = winW > winH;
  // Tablets (iPad) have the vertical room for the decoder panel + menu section
  // in landscape; phones don't, so client decoders stay portrait-only there.
  const isTablet = Math.min(winW, winH) >= TABLET_MIN_SIDE;
  const sheetH = Math.min(winH * 0.88, 700);
  // Inner dropdown scroll lists (search results, profile/DAB/colormap) carry a
  // fixed maxHeight that fits portrait but overflows the much shorter landscape
  // sheet, clipping the bottom of the list. Cap them to the live sheet height.
  const dropMaxH = Math.min(300, Math.max(140, Math.round(sheetH - 180)));
  // ★ Portrait is capped too (SHEET_MAX_W) — an iPad in portrait, or a tall Mac window, ran it edge to edge.
  const sheetW = isLandscape
    ? Math.min(520, winW - sheetInsets.left - sheetInsets.right - 24)
    : winW > SHEET_MAX_W ? SHEET_MAX_W : undefined;
  const opaque = useSurfaceOpaque();
  const metalFrame = usePopupFrame(16, true);
  const sheetGeom = sheetW !== undefined
    ? { height: sheetH, width: sheetW, left: (winW - sheetW) / 2,
        right: undefined, borderTopLeftRadius: 16, borderTopRightRadius: 16 }
    : { height: sheetH };
  const backdropOp = useRef(new Animated.Value(0)).current;
  const [profileOpen, setProfileOpen] = useState(false);   // OWRX profile dropdown
  const [dabOpen, setDabOpen] = useState(false);           // OWRX DAB programme dropdown
  const isOwrx = serverType === 'owrx';
  const isKiwi = isKiwiProtocol(serverType);   // Web-888 is a Kiwi for every purpose here
  // Local hardware: no server-side maps/admin/CW-skimmer/STT (those are network
  // server features). FT8/FT4 digital spots are decoded locally, so they stay.
  const isLocal = !!onLocalHardware;
  const [dispSettingsOpen, setDispSettingsOpen] = useState(false);
  /** The CONTROL CUSTOMISATION pane (faceplates brief §1) — replaces the menu content, like
   *  DISPLAY SETTINGS. */
  const [custOpen, setCustOpen] = useState(false);

  // ── Keyboard navigation of the sheet ────────────────────────────────────────
  // Up/down between rows, left/right within a row, Enter to activate. The machinery
  // is shared (PanelNav.tsx); attach `scrollRef` to the ScrollView and the buttons
  // register themselves. Closing the menu itself is NOT handled here — SDRScreen closes
  // panels on Back, and one owner for that rule is what keeps the precedence honest.
  // ★ BACK (Backspace / Escape) = ‹ BACK first. The sub-panels (Display Settings, Bookmarks, the colour-map
  // and profile dropdowns) each have a BACK row, but a keyboard-only user had no way to
  // reach it — you could get INTO a sub-panel and not out. Read through a ref because the
  // pane states are declared further down; the ref is refreshed every render, so the
  // closure never sees a stale one.
  const paneBack = useRef<() => boolean>(() => false);
  const kbInUse = useKeyboardMode();
  const fkaSuspected = useFullKeyboardAccessSuspected();
  const { navCtx, scrollProps, scrollRef, scrollY: scrollYRef } = usePanelNav(visible, {
    onBack: () => paneBack.current(),
    onTimeout: onClose,
  });

  // Palette list alphabetised (it ships in table order); profiles are LEFT in
  // server order on purpose — they're SDR-type ordered and re-sorting risks the
  // user tapping the wrong profile and disturbing an SDR in active use.
  const cmapSorted = useMemo(
    () => paletteNamesByLabel(),   // ★★ 12-02 by its label ('gqrx' reads Blue Flame)
    [],
  );
  // OWRX profiles grouped per SDR (id = `sdrId|profileId`). The SDR name + in-use
  // flag come from /status.json (sdrUsage); profile order is preserved (server
  // order). Each profile label has the SDR-name prefix stripped (the wire name is
  // "{sdrName} {profileName}") so the dropdown reads cleanly under its header.
  const sdrGroups = useMemo(() => {
    const order: string[] = [];
    const byId = new Map<string, { id: string; name: string }[]>();
    for (const p of profiles) {
      const sid = p.id.includes('|') ? p.id.split('|')[0] : p.id;
      if (!byId.has(sid)) { byId.set(sid, []); order.push(sid); }
      byId.get(sid)!.push(p);
    }
    const lcp = (a: string[]) => {
      if (!a.length) return '';
      let pre = a[0];
      for (let i = 1; i < a.length; i++) { let k = 0; while (k < pre.length && k < a[i].length && pre[k] === a[i][k]) k++; pre = pre.slice(0, k); }
      return pre;
    };
    return order.map((sid) => {
      const items = byId.get(sid)!;
      const info = sdrUsage[sid];
      const sdrName = info?.name || lcp(items.map((i) => i.name)).replace(/\s+\S*$/, '').trim() || sid;
      const strip = (n: string) => (sdrName && n.startsWith(sdrName + ' ') ? n.slice(sdrName.length + 1) : n);
      return { sid, sdrName, inUse: !!info?.inUse, activeProfileId: info?.activeProfileId, items: items.map((i) => ({ id: i.id, label: strip(i.name) })) };
    });
  }, [profiles, sdrUsage]);
  // Compact dropdowns: each is a bounded, internally-scrollable box. While one is
  // open the OUTER menu scroll is DISABLED (see scrollEnabled below) so the inner
  // box gets all the gestures — that's what fixes the "outer steals the drag"
  // fight. On open we scroll the inner box to the current row (measureLayout of
  // the active row against the inner ScrollView → content-relative y, works
  // through the per-SDR group wrappers).
  const profScroll = useRef<ScrollView | null>(null);
  const dabScroll  = useRef<ScrollView | null>(null);
  const cmapScroll = useRef<ScrollView | null>(null);
  // content-relative y of each active row (captured via onLayout); the rows are
  // flat children of their ScrollView so onLayout y == scroll offset.
  const profY = useRef<Record<string, number>>({});
  const dabY  = useRef<Record<string, number>>({});
  const cmapY = useRef<Record<string, number>>({});
  // Read the position INSIDE the delay (not before) so onLayout has populated it.
  const openAt = (sv: ScrollView | null, y?: number) => {
    if (sv == null) return;
    setTimeout(() => { if (y != null) sv.scrollTo({ y: Math.max(0, y - 8), animated: false }); }, 60);
  };
  useEffect(() => { if (profileOpen) openAt(profScroll.current, activeProfileId != null ? profY.current[activeProfileId] : undefined); }, [profileOpen, activeProfileId]);
  useEffect(() => { if (dabOpen)     openAt(dabScroll.current,  activeDabId != null ? dabY.current[String(activeDabId)] : undefined); }, [dabOpen, activeDabId]);
  useEffect(() => { if (cmapOpen)    openAt(cmapScroll.current, cmapY.current[colormap]); }, [cmapOpen, colormap]);

  // Bookmarks pane (replaces menu content like DISPLAY SETTINGS)
  const [bookmarksOpen,  setBookmarksOpen]  = useState(false);
  const [bmName,         setBmName]         = useState('');
  const [bmAll,          setBmAll]          = useState(false);
  const [bmImportOpen,   setBmImportOpen]   = useState(false);

  // ★ The colour-map dropdown gets its OWN list nav. Because PanelNav's owner stack is
  // last-in-wins, opening the dropdown automatically takes the arrows away from the menu
  // behind it and gives them back on close — no mode flag, no precedence rule to maintain.
  // Reveal uses the y each row already records via onLayout, so it needs no measurement.
  // ★ When the dropdown OPENS, scroll the menu so the list is actually visible. It expands
  // downward, so opening one near the foot of the sheet left a single row showing with the
  // rest below the fold — you were navigating a list you could not see. (Stuart.)
  const cmapAnchor = useRef<View | null>(null);
  useEffect(() => {
    if (!cmapOpen) return;
    const id = setTimeout(() => revealIn(scrollRef, cmapAnchor, -1, 40, scrollYRef), 80);
    return () => clearTimeout(id);
  }, [cmapOpen]);   // eslint-disable-line react-hooks/exhaustive-deps

  const cmapFocus = useListNav(
    cmapOpen,
    cmapSorted.length,
    (i) => { const n = cmapSorted[i]; if (n) { onColormap(n); setCmapOpen(false); } },
    (i) => {
      const y = cmapY.current[cmapSorted[i]];
      if (y != null) cmapScroll.current?.scrollTo({ y: Math.max(0, y - 40), animated: true });
    },
    undefined,
    // Back leaves the list WITHOUT applying a colour; Enter picks and closes.
    () => setCmapOpen(false),
  );

  // Deepest-first, so Backspace peels one layer at a time rather than jumping to the top.
  paneBack.current = () => {
    if (bmImportOpen)     { setBmImportOpen(false); return true; }
    if (cmapOpen)         { setCmapOpen(false); return true; }
    if (profileOpen)      { setProfileOpen(false); return true; }
    if (dabOpen)          { setDabOpen(false); return true; }
    if (bookmarksOpen)    { setBookmarksOpen(false); return true; }
    if (dispSettingsOpen) { setDispSettingsOpen(false); return true; }
    if (custOpen)         { setCustOpen(false); return true; }
    // Nothing nested open — pass Back on: SDRScreen closes the menu itself.
    return false;
  };

  const [bmImportText,   setBmImportText]   = useState('');
  const [bmImportMsg,    setBmImportMsg]    = useState('');
  useEffect(() => {
    if (!visible) {
      setBookmarksOpen(false); setBmImportOpen(false); setBmImportMsg('');
      // Collapse the dropdowns on close — MenuSheet stays mounted (returns null),
      // so an open dropdown would persist and reopen scrolled to the top instead
      // of the current item (the open-at-current effect only fires on open).
      setProfileOpen(false); setDabOpen(false); setCmapOpen(false);
    }
  }, [visible]);

  // Search bookmarks & band plan (skin lsv-mp-bm-input)
  const [searchQuery, setSearchQuery] = useState('');
  const deferredQuery = useDeferredValue(searchQuery);   // ★ see FreqModal — paint first, scan after
  const searchResults = useMemo(
    () => searchStations(searchBookmarks, searchBands, deferredQuery),
    [searchBookmarks, searchBands, deferredQuery],
  );
  useEffect(() => { if (!visible) setSearchQuery(''); }, [visible]);

  // ★★ True while the sheet springs up — its keys keep a press made mid-rise (RotateFade.tsx SheetRisingCtx).
  const [rising, setRising] = useState(false);
  useEffect(() => {
    if (visible) {
      setRising(true);
      let live = true;
      Animated.parallel([
        Animated.timing(backdropOp, { toValue: 1, duration: 220, useNativeDriver: true }),
        Animated.spring(translateY, { toValue: 0, damping: 22, stiffness: 200, useNativeDriver: true }),
      ]).start(() => { if (live) setRising(false); });
      return () => { live = false; };
    } else {
      Animated.parallel([
        Animated.timing(backdropOp, { toValue: 0, duration: 180, useNativeDriver: true }),
        Animated.timing(translateY, { toValue: SHEET_H, duration: 200, useNativeDriver: true }),
      ]).start();
    }
  }, [visible, backdropOp, translateY]);

  if (!visible) return null;

  return (
    <Modal visible={visible} transparent animationType="none" onRequestClose={onClose}
           supportedOrientations={['portrait', 'landscape', 'landscape-left', 'landscape-right']}>
      <RotateSheet><SheetRisingCtx.Provider value={rising}>
      <View style={StyleSheet.absoluteFill} onTouchStart={noteTouchInteraction}>
        <TouchableWithoutFeedback onPress={onClose}>
          {/* ★★★ Transparency OFF: no dim — a full-screen blend over the live waterfall. The view
              stays (invisible, free to composite) so a tap outside still closes the menu. */}
          {/* ★★ No dim behind the menu either (Stuart, 2026-10-04) — the bottom sheets match: live, undimmed waterfall. */}
          <Animated.View style={[StyleSheet.absoluteFill, { opacity: backdropOp }]} />
        </TouchableWithoutFeedback>

        {/* ★★★ ANDROID: A FRESH SHEET WHEN THE CHASSIS CROSSES METAL ↔ GLASS (G35, 2026-10-11). Picking DEFAULT
            from Silver or Black in CONTROL CUSTOMISATION left this Modal's window drawing solid black — the views
            were all there (uiautomator listed every key), JS was running, scrolling did not wake it, and it
            stayed black until CLOSE: Stuart's "nothing is loading … settled about a minute after". Only that
            direction: the brushed plate (a Skia TextureView) and the metal frame's clip leave together. Metal →
            metal and glass → metal were fine. Remounting the sheet's body on that change draws it clean; the
            pane state (custOpen) lives above it, so the user stays where they were. iOS untouched. */}
        <Animated.View key={Platform.OS === 'android' ? (pt.metal ? 'metal' : 'glass') : undefined}
          style={[styles.sheet, sheetGeom, { transform: [{ translateY: Animated.add(translateY, sheetDrag.y) }] },
                               opaque && !pt.metal && { backgroundColor: SHEET_SOLID }, metalFrame]}>
          {/* ★★★ Transparency OFF: the sheet's own background, alpha 1.0 (its tint over black) — no
              BlurView. ★★ Silver / black (§10.3): the brushed plate, opaque in BOTH settings — both
              BlurViews go (the same performance win as the deck, §3.4). */}
          {!opaque && !pt.metal && <BlurView intensity={55} tint="dark" style={StyleSheet.absoluteFill} />}
          {/* a11y panel is near-opaque (reference bg rgba(6,4,2,0.99)) */}
          {!opaque && !pt.metal && <View style={[StyleSheet.absoluteFill, { backgroundColor: Platform.OS === 'android' ? androidGlass(SHEET_TINT, 0.88) : SHEET_TINT }]} />}
          <PopupPlate />
          <PopupHandle drag={sheetDrag}><View style={styles.handle} /></PopupHandle>

          <NavCtx.Provider value={navCtx}>
            {/* ★★ Shown when iOS Full Keyboard Access appears to be on — it takes the arrows and
                Tab before they reach us, so nothing here can be navigated. It has to sit at the
                TOP and outside the focus order, because the one thing the user cannot do in this
                state is move a highlight to find an explanation. (Tested on device 2026-07-26.) */}
            {fkaSuspected && (
              <View style={styles.fkaNote}>
                <Text style={styles.fkaNoteTitle}>USE W A S D FOR THE ARROW KEYS</Text>
                <Text style={styles.fkaNoteBody}>
                  iOS Full Keyboard Access looks to be switched on. It claims the plain arrow keys
                  for its own navigation, so VibeSDR never sees them.{'\n'}
                  <Text style={styles.fkaNoteKey}>W</Text> <Text style={styles.fkaNoteKey}>A</Text>{' '}
                  <Text style={styles.fkaNoteKey}>S</Text> <Text style={styles.fkaNoteKey}>D</Text> move the
                  highlight instead, <Text style={styles.fkaNoteKey}>{'<'}</Text> <Text style={styles.fkaNoteKey}>{'>'}</Text> tune
                  and <Text style={styles.fkaNoteKey}>-</Text> <Text style={styles.fkaNoteKey}>+</Text> zoom. You do not need
                  to turn anything off.
                </Text>
              </View>
            )}
          <ScrollView {...scrollProps} style={styles.scroll}
            contentContainerStyle={[styles.scrollContent,
              { paddingBottom: sheetInsets.bottom + 16 }]}
            keyboardShouldPersistTaps="handled"
            scrollEnabled={!(profileOpen || dabOpen || cmapOpen)}
            showsVerticalScrollIndicator={false}>

            {/* Display settings is its OWN view — it REPLACES the main menu
                content instead of expanding inline over it (inline blended in
                and was confusing to read). */}
            {!dispSettingsOpen && !bookmarksOpen && !custOpen && (<>

            {/* ── SDR CONTROLS (the radio's own controls submenu) ──
                ★ Not "LOCAL HARDWARE" (Stuart, 2026-10-03): the heading showed over a REMOTE VibeServer's radio
                  too — on every app — and described a phone's USB dongle only. */}
            {onLocalHardware && (<>
              <SectionLabel label="SDR CONTROLS" icon="hardware" first />
              {/* ★ The BUTTON has to name the radio too, not just the panel it opens. The
                  header was fixed and this was not, so the menu still announced an RTL-SDR
                  while the panel behind it said Airspy (Stuart, 2026-07-27). */}
              {/* ★ In a NavRow (controller audit group C): a Btn outside one never registers, so a pad skipped it. */}
              <NavRow>
                <Btn label={`${radioModel || 'Local SDR'} Controls  \u203a`} full onPress={onLocalHardware} />
              </NavRow>
            </>)}

            {/* ── ANTENNA — its own section just under the SDR controls (Stuart, 2026-10-09) ──
                ★ The names the owner gave each aerial; the lit one is what the switch READS BACK. Greyed when the
                  owner has locked it and this session is not the admin — the per-band choices still switch it. */}
            {((!!antennas && antennas.length >= 2 && !!onAntenna) || bandInputsFrom(antennaBandInputs).length >= 2) && (<>
              <SectionLabel label="ANTENNA" icon="hardware" />
              {bandInputsFrom(antennaBandInputs).length >= 2 ? (
                /* ★★ b101 BAND-FIXED INPUTS (an Airspy HF+ Dual Port): the hardware picks by frequency — read-only lines,
                   "HF Antenna: Long wire", the one serving the dial marked. Never a switch. */
                bandInputRows(bandInputsFrom(antennaBandInputs), portNamesFrom(antennaNames), antennaFreqHz ?? 0).map((b) => (
                  <View key={b.name} accessible accessibilityLabel={`${b.title}${b.detail ? `: ${b.detail}` : ''}, ${b.range}${b.inUse ? ', in use here' : ''}`}
                        style={{ paddingVertical: 6, paddingHorizontal: 12, opacity: b.inUse ? 1 : 0.5 }}>
                    <Text style={{ color: C.notice, fontSize: 13 }}>{b.detail ? `${b.title}: ${b.detail}` : b.title}</Text>
                    <Text style={{ color: C.notice, fontSize: 11, opacity: 0.8 }}>{b.range}{b.inUse ? ' · in use here' : ''}</Text>
                  </View>
                ))
              ) : useAerialList(portNamesFrom(antennaNames), antennas) ? (
                /* ★★ b101 named → one aerial per line (the web client draws the same rows: aerialRows). */
                aerialRows(antennas!, portNamesFrom(antennaNames), coverageFrom(antennaPorts), antennaFreqHz ?? 0, antennaInUse)
                  .map((r) => (
                    <NavRow key={r.port}>
                      <AerialItem row={r} locked={!!antennaLocked} label={portLabel(r.port, portNamesFrom(antennaNames))}
                                  onPress={() => onAntenna?.(r.port)} />
                    </NavRow>
                  ))
              ) : (
              <BtnRow>
                {antennas!.map((a) => {
                  // ★ V12 "Discone (RX2)" when the owner named the port; the PORT is still what is sent.
                  const lbl = portLabel(a, portNamesFrom(antennaNames));
                  return (
                  <Btn key={a} label={lbl} active={a === antennaInUse} onPress={antennaLocked ? () => {} : () => onAntenna?.(a)}
                       a11y={antennaLocked ? `${lbl} — the server owner has locked the aerial` : `Switch to ${lbl}`} />
                  );
                })}
              </BtnRow>
              )}
              {/* ★★ b101 a paired antenna switch: one short chip — "Switch connection: OK" / "⚠ Switch connection issue";
                  the detail for the owner (signed in) only. Listeners never see "experimental". */}
              {!!switchChip(antennaSwitchState) && (() => {
                const sc = switchChip(antennaSwitchState)!;
                return (
                  <Text accessibilityLabel={`${sc.text}. ${sc.detail}`}
                        style={{ alignSelf: 'flex-start', color: sc.ok ? C.notice : pt.gold.sel, fontSize: 11, marginTop: 6, marginHorizontal: 4,
                                 borderWidth: 1, borderColor: sc.ok ? C.notice : pt.gold.sel, borderRadius: 10, paddingHorizontal: 8, paddingVertical: 2 }}>
                    {sc.text}{!sc.ok && antennaOwner ? ` — ${sc.detail}` : ''}
                  </Text>
                );
              })()}
              {(antennaLocked || (!!coverageFrom(antennaPorts)?.auto && bandInputsFrom(antennaBandInputs).length < 2)) && (
                <Text style={{ color: C.notice, fontSize: 11, marginTop: 4, marginHorizontal: 4 }}>
                  {[antennaLocked ? 'The server owner has locked the aerial. You can still see which is in use.' : '',
                    coverageFrom(antennaPorts)?.auto ? 'The server switches aerial by itself as you tune.' : '']
                    .filter(Boolean).join(' ')}
                </Text>
              )}
            </>)}

            {/* ── PORTABLE WI-FI (Stuart, 2026-10-10) — a pocket VibeServer, on its own network only ──
                ★ Each saved network BY NAME | Own Wi-Fi (2026-10-11: "Stuey3D's iPhone | Meow! | Own WiFi") — an older
                  server sends no names, and gets NETWORK | OWN WI-FI. The link under it, and the recommendation when the
                  server calls the link weak.
                  With no hotspot of its own set up there is nothing to switch to: the line says so (no dead key). */}
            {!!pocketWifi && (<>
              <SectionLabel label="PORTABLE SERVER WI-FI" icon="hardware" />
              <BtnRow>
                {pocketWifi.nets.length
                  ? pocketWifi.nets.map(n => (
                      <Btn key={n.rank} label={n.ssid.toUpperCase()} active={n.on} a11y={n.ssid}
                           onPress={() => pocketWifi.onChoose({ rank: n.rank, ssid: n.ssid })} />))
                  : <Btn label="NETWORK" active={!pocketWifi.onOwn} onPress={() => pocketWifi.onChoose('network')} />}
                {pocketWifi.canOwn && (
                  <Btn label="OWN WI-FI" active={pocketWifi.onOwn} onPress={() => pocketWifi.onChoose('own')} />
                )}
              </BtnRow>
              {!!pocketWifi.line && (
                <Text style={{ color: C.notice, fontSize: 11, marginTop: 4, marginHorizontal: 4 }}>{pocketWifi.line}</Text>
              )}
              {(pocketWifi.weak || !pocketWifi.canOwn) && (
                <Text style={{ color: C.notice, fontSize: 11, marginTop: 2, marginHorizontal: 4, opacity: 0.8 }}>
                  {!pocketWifi.canOwn ? "Set up this box's own hotspot (setup → Wi-Fi) to be able to switch to it."
                                      : 'Weak link — switching to Own Wi-Fi is recommended.'}
                </Text>
              )}
            </>)}

            {/* PROFILE moved to the FREQUENCY popup: on OWRX a profile IS a frequency
                choice (it's how you pick the band), so it belongs where you change
                frequency — and the menu sheet sitting over the decoder panel made a
                decoding profile look like it produced nothing. See ProfilePicker. */}

            {/* DAB PROGRAMME list + speed control relocated to the DECODER BOX (§4.5/§5.2) —
               it's the "what's on this signal" output, like the other decoders. */}

            {/* NEARBY STATION / VTS skip relocated to FreqModal (§4.1) — it belongs with
               the frequency you're tuning, not in settings. */}


            {/* ── SPECTRUM / WATERFALL ───────────────────────────── */}
            <SectionLabel label="SPECTRUM / WATERFALL" icon="spectrum" />
            {/* Zoom row — flex:1 buttons so they share the width evenly and the
                MAX button never wraps to its own row (the VFO-lock label width
                used to push it over). MIN = full span out, MAX = full zoom in. */}
            <BtnRow>
              <Btn label="MIN"    onPress={onZoomMin} style={{ flex: 1 }} />
              {/* ★ The zoom drum's magnifier, not words: "− ZOOM" broke mid-word on the SE in Display Zoom
                  ("- ZO / OM"); Stuart, 2026-10-03: "that truncated zoom text can be a magnifying glass". */}
              <Btn label="" icon="zoomOut" a11y="Zoom out" onPress={onZoomOut} style={{ flex: 1 }} />
              <Btn label="" icon="zoomIn"  a11y="Zoom in"  onPress={onZoomIn}  style={{ flex: 1 }} />
              <Btn label="MAX"    onPress={onZoomMax} style={{ flex: 1 }} />
            </BtnRow>
            {/* ★ Absent when the screen passes none — an Icom's window is the radio's own (a pan does nothing). */}
            {!!onToggleVfoLock && <BtnRow>
              <VfoLockBtn locked={vfoLocked} onPress={onToggleVfoLock} full />
            </BtnRow>}
            <BtnRow>
              <Btn label="DISPLAY SETTINGS" icon="monitor" full
                onPress={() => setDispSettingsOpen((p: boolean) => !p)} />
            </BtnRow>
            {/* ★★ b101 (Stuart 12-02): KEYBOARD, CONTROLLER GUIDE and CONTROLLERS… moved to CONTROLS below, beside
                CONTROL CUSTOMISATION — they are about the controls, not the spectrum. */}
            <BtnRow>
              <Btn label="▼ HIDE CONTROLS" full onPress={onHideControls} />
            </BtnRow>
            {/* ★ The legacy (com.vibesdr.app) build only: the way back to "VibeSDR has a new home". */}
            {isLegacyPackage && (
              <BtnRow>
                <Btn label="VIBESDR HAS A NEW HOME" full onPress={openLegacyNotice} />
              </BtnRow>
            )}
            </>)}


            {dispSettingsOpen && (
              <View style={styles.subPanel}>

                {/* Back header — this panel replaces the main menu */}
                <BackRow title="DISPLAY SETTINGS" onPress={() => setDispSettingsOpen(false)} />

                {/* Save row */}
                <BtnRow>
                  <Btn label="↺ RESET"       onPress={onDispReset} />
                  <Btn label="💾 THIS SERVER" onPress={onDispSaveServer} />
                  <Btn label="🌐 GLOBAL"      onPress={onDispSaveGlobal} />
                </BtnRow>

                {/* Layout — spectrum/waterfall ratio */}
                <SubLabel label="Layout" />
                <BtnRow>
                  <Btn label="📐 SPECTRUM / WATERFALL RATIO" full
                    onPress={() => onSpecRatio?.()} />
                </BtnRow>

                {/* Colour Map — dropdown over the FULL palette list. (The old
                    pill strip hardcoded names like 'sonar'/'green' that never
                    existed in the tables → silent gqrx fallback.) */}
                <SubLabel label="Colour Map" />
                {/* ★ The OPENER must be registered too. It was a bare TouchableOpacity, so the
                    arrows walked straight past it and there was no keyboard way to open the
                    colour list at all — which read as "it skips the dropdown". */}
                <View ref={cmapAnchor} collapsable={false}>
                <NavRow><CmapHeaderBtn open={cmapOpen} onPress={() => setCmapOpen((o: boolean) => !o)}>
                <TouchableOpacity style={styles.dropHeader}
                  onPress={() => setCmapOpen((o: boolean) => !o)} activeOpacity={0.7}>
                  <Text style={styles.dropHeaderText}>
                    {paletteLabel(colormap)}
                  </Text>
                  <Text style={styles.dropChevron}>{cmapOpen ? '▴' : '▾'}</Text>
                </TouchableOpacity>
                </CmapHeaderBtn></NavRow>
                {cmapOpen && (
                  <ScrollView ref={cmapScroll} style={[styles.dropList, { maxHeight: dropMaxH }]} nestedScrollEnabled
                              /* ★ scroll lane: full-width text rows, each inset 12 pt by dropItem's own padding */
                              keyboardShouldPersistTaps="handled">
                    {cmapSorted.map(name => (
                      <TouchableOpacity key={name}
                        style={[styles.dropItem, name === colormap && styles.dropItemActive,
                                cmapFocus === cmapSorted.indexOf(name) && styles.dropItemFocused]}
                        onLayout={e => { cmapY.current[name] = e.nativeEvent.layout.y; }}
                        onPress={() => { onColormap(name); setCmapOpen(false); }}
                        activeOpacity={0.7}>
                        <Text style={[styles.dropItemText, name === colormap && styles.dropItemTextActive]}>
                          {paletteLabel(name)}
                        </Text>
                      </TouchableOpacity>
                    ))}
                  </ScrollView>
                )}
                </View>

                {/* VFO Needle Colour — colour swatches */}
                <SubLabel label="VFO Needle Colour" />
                {/* ★ The swatches are a ROW of choices, so they register as one NavRow and
                    left/right walks them — they were bare Touchables that focus skipped. */}
                <NavRow><View style={styles.swatchRow}>
                  {VFO_NEEDLE_SWATCHES.map(c => (
                    <SwatchBtn key={c.hex} hex={c.hex} active={vfoNeedle === c.hex}
                               onPress={() => onVfoNeedle?.(c.hex)} />
                  ))}
                </View></NavRow>

                {/* ★★ V12 VFO B's needle colour — beside A's, the same swatches, plus AUTO (the default: a contrast to
                    A's, cyan or amber — what B has always drawn in). Only where the server offers VFO A/B. */}
                {!!onVfoNeedleB && (<>
                  <SubLabel label="VFO B Needle Colour" />
                  <NavRow><View style={styles.swatchRow}>
                    <SwatchBtn hex={autoVfoBColour(vfoNeedle)} active={!/^#[0-9a-f]{6}$/i.test(vfoNeedleB)}
                               label="AUTO" onPress={() => onVfoNeedleB(VFO_B_AUTO)} />
                    {VFO_NEEDLE_SWATCHES.map(c => (
                      <SwatchBtn key={c.hex} hex={c.hex} active={vfoNeedleB === c.hex}
                                 onPress={() => onVfoNeedleB(c.hex)} />
                    ))}
                  </View></NavRow>
                </>)}

                {/* VFO Intensity — needle + glow brightness; bright palettes
                    can swallow the needle whatever colour it is */}
                <View style={styles.bwRow}>
                  <Text style={styles.bwLabel}>VFO GLOW</Text>
                  <NavSlider style={styles.bwSlider}
                    minimumValue={1} maximumValue={10} step={1}
                    value={vfoIntensity}
                    onValueChange={(v: number) => onVfoIntensity?.(v)}
                    minimumTrackTintColor={pt.gold.fill} maximumTrackTintColor={C.track}
                    thumbTintColor={pt.gold.thumb} />
                  <Text style={styles.bwVal}>{vfoIntensity}</Text>
                </View>

                {/* Frosted backing — dims the waterfall across the passband
                    so the needle keeps contrast on bright palettes */}
                <View style={styles.bwRow}>
                  <Text style={styles.bwLabel}>VFO FROST</Text>
                  <NavSlider style={styles.bwSlider}
                    minimumValue={0} maximumValue={10} step={1}
                    value={vfoFrost}
                    onValueChange={(v: number) => onVfoFrost?.(v)}
                    minimumTrackTintColor={vfoFrost > 0 ? pt.gold.fill : C.track}
                    maximumTrackTintColor={C.track}
                    thumbTintColor={pt.gold.thumb} />
                  <Text style={styles.bwVal}>{vfoFrost === 0 ? 'Off' : vfoFrost}</Text>
                </View>

                {/* Instance spectrum backdrop — only shown when the server
                    actually serves one (/api/spectrum-bg-image) */}
                {hasBgImage && (
                  <View style={styles.bwRow}>
                    <Text style={styles.bwLabel}>BACKDROP</Text>
                    <NavSlider style={styles.bwSlider}
                      minimumValue={0} maximumValue={10} step={1}
                      value={bgOpacity}
                      onValueChange={(v: number) => onBgOpacity?.(v)}
                      minimumTrackTintColor={bgOpacity > 0 ? pt.gold.fill : C.track}
                      maximumTrackTintColor={C.track}
                      thumbTintColor={pt.gold.thumb} />
                    <Text style={styles.bwVal}>{bgOpacity === 0 ? 'Off' : bgOpacity}</Text>
                  </View>
                )}

                {/* Waterfall — Coarse */}
                <SubLabel label="Waterfall — Coarse" />
                <BtnRow>
                  <Btn label="AUTO"   active={wfCoarse==='auto'}   onPress={() => onWfCoarse?.('auto')} />
                  <Btn label="MANUAL" active={wfCoarse==='manual'} onPress={() => onWfCoarse?.('manual')} />
                </BtnRow>
                {wfCoarse === 'auto' && (
                  <View style={styles.sliderWrap}>
                    <Text style={styles.sliderLabel}>Auto Range</Text>
                    <NavSlider style={{flex:1}} minimumValue={0} maximumValue={20} step={1}
                      value={autoContrast} onValueChange={onAutoContrast ?? (() => {})}
                      minimumTrackTintColor={pt.gold.fill} maximumTrackTintColor={C.track} thumbTintColor={pt.gold.thumb} />
                    <Text style={styles.sliderVal}>{autoContrast}</Text>
                  </View>
                )}
                {wfCoarse === 'manual' && (
                  <>
                    {/* Manual dB window — floor/ceiling kept ≥5dB apart */}
                    <View style={styles.sliderWrap}>
                      <Text style={styles.sliderLabel}>Floor</Text>
                      <NavSlider style={{flex:1}} minimumValue={-160} maximumValue={-60} step={1}
                        value={Math.min(dbMin, dbMax - 5)}
                        onValueChange={(v: number) => onDbMin?.(Math.min(v, dbMax - 5))}
                        minimumTrackTintColor={pt.gold.fill} maximumTrackTintColor={C.track} thumbTintColor={pt.gold.thumb} />
                      <Text style={styles.sliderVal}>{dbMin} dB</Text>
                    </View>
                    <View style={styles.sliderWrap}>
                      <Text style={styles.sliderLabel}>Ceiling</Text>
                      <NavSlider style={{flex:1}} minimumValue={-100} maximumValue={0} step={1}
                        value={Math.max(dbMax, dbMin + 5)}
                        onValueChange={(v: number) => onDbMax?.(Math.max(v, dbMin + 5))}
                        minimumTrackTintColor={pt.gold.fill} maximumTrackTintColor={C.track} thumbTintColor={pt.gold.thumb} />
                      <Text style={styles.sliderVal}>{dbMax} dB</Text>
                    </View>
                  </>
                )}

                {/* Waterfall — Fine */}
                <SubLabel label="Waterfall — Fine" />
                <View style={styles.sliderWrap}>
                  <Text style={styles.sliderLabel}>Brightness</Text>
                  {/* ★★ 12-02 the slider holds the STORED dB (−15…+25) and reads stored − 5 (−20…+20): the old +5 is the new 0 */}
                  <NavSlider style={{flex:1}} minimumValue={WF_BRIGHT_BASE - 20} maximumValue={WF_BRIGHT_BASE + 20} step={1}
                    value={wfBrightness} onValueChange={onWfBrightness ?? (() => {})}
                    minimumTrackTintColor={pt.gold.fill} maximumTrackTintColor={C.track} thumbTintColor={pt.gold.thumb} />
                  <Text style={styles.sliderVal}>{wfBrightLabel(wfBrightness)} dB</Text>
                </View>
                <View style={styles.sliderWrap}>
                  <Text style={styles.sliderLabel}>Contrast</Text>
                  <NavSlider style={{flex:1}} minimumValue={-10} maximumValue={10} step={1}
                    value={wfContrast} onValueChange={onWfContrast ?? (() => {})}
                    minimumTrackTintColor={pt.gold.fill} maximumTrackTintColor={C.track} thumbTintColor={pt.gold.thumb} />
                  <Text style={styles.sliderVal}>{(wfContrast > 0 ? '+' : '') + wfContrast}</Text>
                </View>
                <View style={styles.sliderWrap}>
                  <Text style={styles.sliderLabel}>Sharpness</Text>
                  <NavSlider style={{flex:1}} minimumValue={0} maximumValue={10} step={1}
                    value={wfSharpness} onValueChange={onWfSharpness ?? (() => {})}
                    minimumTrackTintColor={pt.gold.fill} maximumTrackTintColor={C.track} thumbTintColor={pt.gold.thumb} />
                  <Text style={styles.sliderVal}>{wfSharpness}</Text>
                </View>
                {/* ★ Absent when the screen passes no handler — an Icom's 475-point scope is drawn as it comes. */}
                {!!onSpatialSmooth && <BtnRow>
                  <Btn label="SPATIAL SMOOTH" active={spatialSmooth}
                       onPress={() => onSpatialSmooth?.(!spatialSmooth)} />
                </BtnRow>}

                {/* Spectrum Trace */}
                <SubLabel label="Spectrum Trace" />
                <BtnRow>
                  <Btn label="SHOW" active={specShow}  onPress={() => onSpecShow?.(!specShow)} />
                  <Btn label="HIDE" active={!specShow} onPress={() => onSpecShow?.(false)} />
                </BtnRow>
                {!!onSpecSmoothing && <View style={styles.sliderWrap}>
                  <Text style={styles.sliderLabel}>Smoothing</Text>
                  <NavSlider style={{flex:1}} minimumValue={1} maximumValue={10} step={1}
                    value={specSmoothing} onValueChange={onSpecSmoothing ?? (() => {})}
                    minimumTrackTintColor={pt.gold.fill} maximumTrackTintColor={C.track} thumbTintColor={pt.gold.thumb} />
                  <Text style={styles.sliderVal}>{specSmoothing}</Text>
                </View>}
                <View style={styles.sliderWrap}>
                  <Text style={styles.sliderLabel}>Floor</Text>
                  <NavSlider style={{flex:1}} minimumValue={-20} maximumValue={20} step={1}
                    value={specFloor} onValueChange={onSpecFloor ?? (() => {})}
                    minimumTrackTintColor={pt.gold.fill} maximumTrackTintColor={C.track} thumbTintColor={pt.gold.thumb} />
                  <Text style={styles.sliderVal}>{(specFloor > 0 ? '+' : '') + specFloor} dB</Text>
                </View>
                {/* ★ Below Floor, because they are easily confused and this is the one that moves
                     the READINGS. 1 dB steps, default 0.
                     ★★ ±40 dB, NOT ±20. It shipped at ±20 and that does not reach the case it was
                     built for: the GitHub #23 report is an OWRX sitting at S9+ noise floor all the
                     time, which is about -73 dBm or worse against a sensible -100 — more than 20 dB
                     of trim before the scale is usable at all (Stuart, 2026-09-13: "20db may not be
                     enough"). A range that cannot fix the reported problem is not a fix. */}
                {!!onVisualGain && (
                  <>
                    <View style={styles.sliderWrap}>
                      <Text style={styles.sliderLabel}>Visual Gain</Text>
                      <NavSlider style={{flex:1}} minimumValue={-40} maximumValue={40} step={1}
                        value={visualGain} onValueChange={onVisualGain}
                        minimumTrackTintColor={pt.gold.fill} maximumTrackTintColor={C.track} thumbTintColor={pt.gold.thumb} />
                      <Text style={styles.sliderVal}>{(visualGain > 0 ? '+' : '') + visualGain} dB</Text>
                    </View>
                    <Text style={styles.kbSkipNote}>
                      Trims every level you SEE — spectrum, S-meter and squelch together — as if the
                      radio's gain had moved. Nothing sent to the receiver changes: the squelch still
                      triggers at the level you set, and the audio is unaffected.
                    </Text>
                  </>
                )}
                <View style={styles.sliderWrap}>
                  <Text style={styles.sliderLabel}>Peak Scale</Text>
                  <NavSlider style={{flex:1}} minimumValue={1} maximumValue={30} step={1}
                    value={specPeakScale} onValueChange={onSpecPeakScale ?? (() => {})}
                    minimumTrackTintColor={pt.gold.fill} maximumTrackTintColor={C.track} thumbTintColor={pt.gold.thumb} />
                  <Text style={styles.sliderVal}>{(specPeakScale / 10).toFixed(1)}×</Text>
                </View>
                <BtnRow>
                  <Btn label="PEAK HOLD" active={peakHold} onPress={() => onPeakHold?.(!peakHold)} />
                </BtnRow>

                {/* ★★ KNOWN-SIGNAL LABELS (utils/knownSignals.ts — Stuart, 2026-10-30: "should be a toggle in the display
                    settings"; "this is more for a user to know what decoder to use, the VTS shows the bookmarks"). */}
                {!!onKnownLabels && (<>
                  <SubLabel label="Signal labels" />
                  <BtnRow>
                    <Btn label="SIGNAL LABELS" active={knownLabels} onPress={() => onKnownLabels(!knownLabels)} />
                  </BtnRow>
                  <Text style={styles.kbSkipNote}>
                    Names the decoder for well-known signals in view — RTTY on DWD's 4583 kHz, WEFAX on Northwood's 4610,
                    NAVTEX, DSC, FT8, time signals — and EiBi's utility stations on air now; and by name your own
                    bookmarks, the server's saved ones and, on FM, station names this receiver learnt from RDS. On HF a
                    VibeServer also marks a signal shaped like VARA HF as “VARA HF (proprietary — not decoded)”: identified
                    only, never decoded. Drawn at
                    the foot of the spectrum, or at the top of the waterfall when the spectrum is hidden. Tap a label to
                    tune to it and open its decoder with that signal's settings (a drag still pans). EiBi's broadcast
                    schedule stays in the station strip.
                  </Text>
                </>)}

                {/* ★★★ SCROLL SPEED AS A FIXED FRAME-GENERATION MULTIPLIER. Not a frame rate: the
                    number of rows drawn per RECEIVED frame, held CONSTANT. It maps all waterfall
                    history, so anything that changes it rescales the picture — deriving it from the
                    live data rate is what made the waterfall compress and expand. A constant cannot
                    do that. Speed therefore follows the data rate, which is what SHARP always did. */}
                {/* ★★ V12 MINIMUM · LOW · ECO · NATIVE · [DEFAULT · SMOOTH] — slowest to smoothest (Stuart 2026-10-28; the 2
                    fps MINIMUM 2026-10-30, GitHub #57 — the old 5 fps MINIMUM is now LOW). NATIVE is what was SHARP (stored
                    value still 'sharp'). The two that add interpolated rows sit in an outlined group. DISPLAY ONLY since
                    2026-10-30 (src/assets/wfSpeedCap.ts): rows drawn a second, never what the server sends — that is DATA
                    (LOW · AUTO · FULL, in the SERVER section). Offered on every server. Each key carries its LIVE rows/s. */}
                {!!onWfScroll && (() => {
                  const lbl = (name: string, k: WfSpeedSetting) => wfSpeedNums ? `${name} ${wfSpeedNums[k]}` : name;
                  const key = (name: string, k: WfSpeedSetting) => (
                    <Btn label={lbl(name, k)} active={wfScroll === k} onPress={() => onWfScroll?.(k)}
                      a11y={wfSpeedNums ? `${name}, ${wfSpeedNums[k]} rows a second` : name} style={styles.wfSpeedBtn} />
                  );
                  return (<>
                <SubLabel label="Waterfall Speed" />
                <BtnRow>
                  {key('MINIMUM', 'min2')}
                  {key('LOW', 'low')}
                  {key('ECO', 'eco')}
                  {key('NATIVE', 'sharp')}
                  <View style={styles.wfInterpGroup}>
                    <View style={styles.wfInterpRow}>
                      {key('DEFAULT', 'default')}
                      {key('SMOOTH', 'smooth')}
                    </View>
                    <Text style={styles.wfInterpCap}>interpolated for smoothness</Text>
                  </View>
                </BtnRow>
                <Text style={styles.wfNote}>
                  {'How fast the waterfall scrolls — it does not change what the server sends. Minimum (2 rows a second) is the slowest, for spotting an intermittent signal in the history; Low is 5 and Eco 10. When the server sends faster than the speed, its frames are combined into each row, keeping short bursts. '
                  // ★ 2026-10-29 (Stuart, a 23 fps Kiwi: "ECO 13" beside "10 rows a second"): every choice but Native now
                  //   runs at a rate that divides the screen's refresh — the numbers on the keys are what runs.
                  + 'Every speed but Native runs at a rate that divides the screen\'s refresh (2, 5, 10, 15, 20, 30 or 60 rows a second), filling in rows or combining them evenly. Native is the server\'s own rate, every row a real frame. Default and Smooth add interpolated rows for a smoother scroll.'}
                </Text>
                {/* ★★ V12 2026-10-30 (GitHub #57) — its own control, not one of the speed keys (Stuart's wording). OFF = the
                    interaction boost never raises the row rate: the history stays on screen through a tune or zoom. */}
                {!!onWfBoost && (<>
                <SubLabel label="Speed Up While Tuning" />
                <BtnRow>
                  <Btn label="ON"  active={wfBoost}  onPress={() => onWfBoost(true)} />
                  <Btn label="OFF" active={!wfBoost} onPress={() => onWfBoost(false)} />
                </BtnRow>
                <Text style={styles.wfNote}>Speeds up the waterfall when tuning or zooming to make it feel more responsive. Turn off for signal accuracy, at the cost of it feeling slower.</Text>
                </>)}
                  </>);
                })()}

                {/* ★★★ THE IDLE SAVER IS GONE, AND SO IS ITS SWITCH. It slowed the spectrum after
                    30 s without a touch, which read "nobody is looking" from "nobody is touching" —
                    backwards for a waterfall, the one thing you watch without touching anything
                    (Stuart, 2026-09-24: "if the app is front and centre you'd probably want a
                    faster waterfall anyway"). A switch for a feature that no longer exists is the
                    dead control this project keeps removing, so it goes with it.
                    ★ What remains is the pair that earns its keep: the ADAPTIVE ladder, for a
                      genuinely poor connection, and the BACKGROUND freeze — nothing to render off
                      screen, so nothing to spend battery on. */}

                {/* SIGNAL METER unit — SNR / S-units / dBFS. A DISPLAY choice (it only changes the
                    frequency-pill readout), so it lives with the other display settings — moved here
                    from CONTROLS. Link Management moved OUT to the SERVER section (it's a server control). */}
                {onSignalMode && (<>
                  <SubLabel label="Signal meter" />
                  <BtnRow>
                    {(['snr','smeter','dbfs'] as const).map(sm => (
                      <Btn key={sm} label={sm==='smeter' ? 'S-METER' : sm.toUpperCase()}
                        active={signalMode===sm} onPress={() => onSignalMode?.(sm)} />
                    ))}
                  </BtnRow>
                </>)}

              </View>
            )}

            {custOpen && (
              <ControlCustomisationPane
                onBack={() => setCustOpen(false)}
                drumMode={drumMode} onDrumMode={onDrumMode}
                drumFine={drumFine} onDrumFine={onDrumFine}
                vfoKeys={vfoKeys} onVfoKeys={onVfoKeys}
                zoomKeys={zoomKeys} onZoomKeys={onZoomKeys}
                wheelAction={wheelAction} onWheelAction={onWheelAction}
                ptrFreqOn={ptrFreqOn} onPtrFreq={onPtrFreq}
                mediaSkip={mediaSkip} onMediaSkip={onMediaSkip}
                hapticsEnabled={hapticsEnabled} onHaptics={onHaptics} hapticsHardware={hapticsHardware}
              />
            )}

            {!dispSettingsOpen && !bookmarksOpen && !custOpen && (<>


            {/* SERVER MAPS relocated to ModeSelector (§4.4) — same "what's on this
               signal" family as the decoders. */}

            {/* CLIENT DECODERS + SERVER EXTENSIONS / DECODED SPOTS relocated to ModeSelector
               (§4.3) — a decoder rides on the demod, so it belongs in the demodulator menu. */}

            {/* ── CONTROLS ───────────────────────────────────────── */}
            {/* ★★ ONE KEY. Everything controls-related (the faceplate, the drum/keys choices, the
                wheel, the media keys, haptics) lives in the CONTROL CUSTOMISATION pane below, which
                replaces the menu content like DISPLAY SETTINGS (faceplates brief §1). The SIGNAL
                METER *unit* stays in DISPLAY SETTINGS: it is a display choice, not the faceplate.
                ★ AGENTS.md: the sdrTour `schemes` card and its illustration say where these live —
                  move them with this pane or the tour sends people to a section that is gone. */}
            <SectionLabel label="CONTROLS" icon="controls" />
            <BtnRow>
              <Btn label={'CONTROL CUSTOMISATION  ›'} full
                onPress={() => setCustOpen(true)} />
            </BtnRow>
            <BtnRow>
              <Btn label="⌨ KEYBOARD" full onPress={onKeyHelp} />
            </BtnRow>
            {/* ★★ b101 (Stuart 12-02) these three moved here from Spectrum / Waterfall — AGENTS.md: sdrTour, AboutOverlay
                and the web tutorial say where they are. */}
            {/* ★ The pad drawn with what each control does (2026-10-19). SELECT on the pad opens it too. */}
            <BtnRow>
              <Btn label="CONTROLLER GUIDE" full onPress={onPadGuide} />
            </BtnRow>
            {/* ★★ beta98 CONTROLLERS: map a MIDI controller's wheels, knobs and buttons to anything (ControllersCard). */}
            {onControllers && <BtnRow>
              <Btn label="CONTROLLERS…" full onPress={onControllers} />
            </BtnRow>}

            {/* ── SERVER PAGES — in-app browser view. OWRX bundles map + files
                   gallery (SSTV/WEFAX/Navtex images) + settings, so we link those
                   rather than UberSDR's noise/conditions/listeners pages. ──── */}
            {serverType === 'owrx' ? (<>
              {/* MAP + FILES relocated to the demodulator menu (they're "what's on this
                 signal" content, with the other maps). ADMIN stays — it's server settings. */}
              <SectionLabel label="OPENWEBRX" icon="server" />
              {kbInUse && <Text style={styles.kbSkipNote}>Server pages are skipped on a keyboard — they are the receiver's own, and we cannot guarantee how a keyboard behaves there. Tap to open one.</Text>}
              <BtnRow>
                <Btn label="⚙ ADMIN" full skipNav={kbInUse} onPress={() => onAdminLink?.('/settings', 'Settings')} />
              </BtnRow>
            </>) : (isVibeServer && (adminSet || vibeAdminUrl || vibeSetupUrl)) ? (<>
              {/* ★ A VibeServer's OWN pages. A WebView keeps them automatically in step with the
                    server, which matters while those pages are still moving — rendering them
                    natively would be two implementations drifting apart. */}
              <SectionLabel label="VIBESERVER" icon="admin" />
              {/* ★★ THE WAY IN IS HERE TOO. The section used to appear only once you were ALREADY
                  admin, so the buttons were invisible to the one person who needed them and there
                  was nothing on screen to say a password would reveal them. */}
              {!adminOk && (
                <>
                  {/* ★ Reachable by pad and keyboard (controller audit group C): Enter on the field puts the cursor in it. */}
                  <NavRow>
                  <View style={styles.adminUnlockRow}>
                    <NavSlot style={{ flex: 1 }} onPress={() => menuAdminField.open()}>
                    <TextInput
                      ref={menuAdminRef}
                      value={menuAdminPw}
                      onChangeText={setMenuAdminPw}
                      placeholder="Admin password"
                      placeholderTextColor={pt.metal ? pt.winDim : pt.gold.amberA(0.45)}
                      secureTextEntry autoCapitalize="none" autoCorrect={false}
                      style={styles.adminUnlockInput}
                      onSubmitEditing={() => { if (menuAdminPw) { onAdminUnlock?.(menuAdminPw); setMenuAdminPw(''); } }}
                      {...menuAdminField.fieldProps}
                    />
                    </NavSlot>
                    <NavSlot onPress={() => { if (menuAdminPw) { onAdminUnlock?.(menuAdminPw); setMenuAdminPw(''); } }}>
                    {pt.metal ? (
                      <PopupKey label="UNLOCK" primary disabled={!menuAdminPw} height={36}
                        onPress={() => { onAdminUnlock?.(menuAdminPw); setMenuAdminPw(''); }} />
                    ) : (
                    <TouchableOpacity
                      style={styles.adminUnlockBtn}
                      disabled={!menuAdminPw}
                      onPress={() => { onAdminUnlock?.(menuAdminPw); setMenuAdminPw(''); }}>
                      <Text style={styles.adminUnlockBtnTxt}>UNLOCK</Text>
                    </TouchableOpacity>
                    )}
                    </NavSlot>
                  </View>
                  </NavRow>
                  <Text style={styles.kbSkipNote}>
                    {adminRefused
                      ? (adminFailReason === 'unreachable'
                          ? '\u26A0  Could not reach the receiver to check that password. Try again.'
                          : '\u26A0  That password was not accepted. Check it and try again.')
                      : 'The owner\u2019s password unlocks the admin and setup pages, and the hardware controls.'}
                  </Text>
                </>
              )}
              {/* ★ Unlocked, but no ticket for the pages (they read nothing else) — say so, rather
                  than leave an empty row or a button that opens the landing page instead. */}
              {adminOk && !vibeAdminUrl && !vibeSetupUrl && (
                <Text style={styles.kbSkipNote}>
                  {'The controls are unlocked. The admin and setup pages could not be opened from here — this server did not issue a pass for them.'}
                </Text>
              )}
              {adminOk && (
                <BtnRow>
                  {!!vibeAdminUrl && (
                    <Btn label="ADMIN" skipNav={kbInUse}
                         onPress={() => onAdminLink?.(vibeAdminUrl, 'Admin')} />
                  )}
                  {!!vibeSetupUrl && (
                    <Btn label="SETUP" skipNav={kbInUse}
                         onPress={() => onAdminLink?.(vibeSetupUrl, 'Setup')} />
                  )}
                </BtnRow>
              )}
            </>) : isLocal || isKiwi ? null : (<>
              <SectionLabel label="SERVER ADMIN" icon="admin" />
              {kbInUse && <Text style={styles.kbSkipNote}>Server pages are skipped on a keyboard — they are the receiver's own, and we cannot guarantee how a keyboard behaves there. Tap to open one.</Text>}
              <BtnRow>
                <Btn label="ADMIN"      skipNav={kbInUse} onPress={() => onAdminLink?.('/admin.html', 'Admin')} />
                <Btn label="NOISE"      skipNav={kbInUse} onPress={() => onAdminLink?.('/noisefloor.html', 'Noise Floor')} />
              </BtnRow>
              <BtnRow>
                <Btn label="CONDITIONS" skipNav={kbInUse} onPress={() => onAdminLink?.('/bandconditions.html', 'Band Conditions')} />
                <Btn label="LISTENERS"  skipNav={kbInUse} onPress={() => onAdminLink?.('/session_stats.html', 'Listeners')} />
              </BtnRow>
            </>)}

            {/* TEMPORARY link-controller diagnostic. */}
            <SubLabel small label={`LINK: ${linkDebug.line}`} />

            <ICloudRow />

            {/* ── INSTANCE ───────────────────────────────────────── */}
            <SectionLabel label="SERVER" icon="instance" />
            <Text style={styles.instanceUrl} numberOfLines={1}>{serverName || serverUrl}</Text>
            {/* ★★ V12 2026-10-30 DATA · LOW · AUTO · FULL — what the server sends, back where Link Management was (it is a
                SERVER control). Stuart: "we need a separate data control but dont mention frame rates, just call it low
                auto full" — so no rates in its label or note. LOW = the 5 fps floor; AUTO adapts, never below it; FULL =
                the server's full rate. The speed keys are display only. */}
            {onLinkMode && (<>
              <SubLabel label="Data" />
              <BtnRow>
                <Btn label={DATA_LABEL.low}  active={linkMode==='lowData'}  onPress={() => onLinkMode('lowData')} />
                <Btn label={DATA_LABEL.auto} active={linkMode==='adaptive'} onPress={() => onLinkMode('adaptive')} />
                <Btn label={DATA_LABEL.full} active={linkMode==='full'}     onPress={() => onLinkMode('full')} />
              </BtnRow>
              <Text style={styles.wfNote}>{DATA_NOTE}</Text>
            </>)}
            {/* Back-to-list, Favourite and Set-default moved OUT to the ServersChip
                (top-left of the spectrum) — they're the "which server am I on / how
                do I leave" actions, and burying them here behind a settings-looking
                glyph was exactly what users couldn't find. Reset stays here,
                deliberately away from the quick exit. */}
            <BtnRow col>
              <Btn label="↺ RESET INTERFACE SETTINGS" full danger onPress={onResetSettings} />
            </BtnRow>
            {onRecordings && (
              <BtnRow col>
                <Btn label="⏺ RECORDINGS" full onPress={onRecordings} />
              </BtnRow>
            )}

            {onReplayTour && (
              <BtnRow col>
                <Btn label="❔ REPLAY TUTORIAL" full onPress={onReplayTour} />
              </BtnRow>
            )}

            {/* ── Footer — app version | server type + version. The logo
                identifies WHICH backend this instance runs (UberSDR today;
                KiwiSDR/OpenWebRX later), so it's keyed by server type. ── */}
            <View style={styles.footerRow}>
              {/* ★ About is reachable by pad and keyboard (controller audit group C). */}
              <NavRow>
              <NavSlot onPress={() => onAbout?.()} radius={6}>
              <TouchableOpacity onPress={onAbout} hitSlop={8}>
                <Text style={styles.footerBrand}>VibeSDR v{APP_VERSION}</Text>
                <Text style={styles.footerAboutHint}>ABOUT</Text>
              </TouchableOpacity>
              </NavSlot>
              </NavRow>
              <View style={styles.footerServer}>
                {/* OWRX's logo is a black antenna that vanishes on the dark UI —
                    give it a light chip so it reads. */}
                {isTcp ? (
                  <Image source={require('../../assets/rtltcp.png')}
                    style={[styles.footerLogo, { tintColor: '#cfe3ff' }]} resizeMode="contain" />
                ) : isVibeServer ? (
                  <Image source={SERVER_LOGOS.vibeserver} style={styles.footerLogo} resizeMode="contain" />
                ) : isLocal ? (
                  <View style={styles.footerLogo}>
                    <UsbSdrIcon size={30} color="#cfe3ff" strokeWidth={2.4} />
                  </View>
                ) : (
                  <View style={serverType === 'owrx' ? styles.footerLogoChip : undefined}>
                    <Image source={SERVER_LOGOS[serverType] ?? SERVER_LOGOS.ubersdr} style={styles.footerLogo} resizeMode="contain" />
                  </View>
                )}
                <View>
                  <Text style={styles.footerServerName}>{isTcp ? 'RTL-TCP' : isVibeServer ? 'VibeServer'
                    : isLocal ? 'Local Hardware'
                    : serverLabel ?? (isKiwi ? kiwiFamilyLabel(serverType) : isOwrx ? 'OpenWebRX' : 'UberSDR')}</Text>
                  {/* ★ A VibeServer states its OWN version, which is the number a bug report needs.
                      Silent when the server predates the field — better than a guess. */}
                  {isVibeServer ? (
                    serverVersion
                      ? <Text style={styles.footerServerVer}>v{serverVersion}</Text>
                      : null
                  ) : isLocal ? (
                    <Text style={styles.footerServerVer}>via VibeDSP (native)</Text>
                  ) : serverVersion ? (
                    <Text style={styles.footerServerVer}>v{serverVersion}</Text>
                  ) : null}
                </View>
              </View>
            </View>

            <View style={{ height: 24 }} />
            </>)}
          </ScrollView>
          </NavCtx.Provider>

          {pt.metal ? (
            // A plain action key: no pip (§10.3 "RECORDINGS, MIN/MAX, CLOSE").
            <PopupKey label="CLOSE" onPress={onClose} height={32} hitSlop={8}
              style={{ alignSelf: 'center', width: 110, marginTop: 10, marginBottom: sheetInsets.bottom + 12 }} />
          ) : (
          <TouchableOpacity
            style={[styles.closeBtn, { marginBottom: sheetInsets.bottom + 12 }]}
            onPress={onClose} hitSlop={8}>
            <Text style={styles.closeBtnText}>CLOSE  ✕</Text>
          </TouchableOpacity>
          )}
        </Animated.View>
      </View>
      </SheetRisingCtx.Provider></RotateSheet>
    </Modal>
  );
}

// ── Styles ─────────────────────────────────────────────────────────────────────

/** The sheet's tint over its blur, and the same tint made opaque for Transparency OFF. */
const SHEET_TINT  = 'rgba(6,4,2,0.60)';
const SHEET_SOLID = solidOver(SHEET_TINT);

const makeStyles = (pt: PopupTokens) => { const C = menuC(pt); return StyleSheet.create({
  adminUnlockRow:   { flexDirection: 'row', alignItems: 'center', gap: 8,
                      paddingHorizontal: 12, marginBottom: 6 },
  adminUnlockInput: onMetal(pt, { flex: 1, borderWidth: 1, borderColor: C.frame, borderRadius: 6,
                      paddingHorizontal: 10, paddingVertical: 8, color: pt.gold.amber, fontSize: 14 }, { ...windowStyle(pt), color: pt.readout }),
  // ★ A key: its border in the controls colour (it was the last gold left in this sheet, metal too).
  adminUnlockBtn:   { borderWidth: 1, borderColor: C.border, borderRadius: 6,
                      paddingHorizontal: 12, paddingVertical: 9 },
  adminUnlockBtnTxt:{ color: pt.metal ? pt.gold.amber : C.key, fontSize: 12, letterSpacing: 0.5 },
  sheet: {
    position: 'absolute', bottom: 0, left: 0, right: 0, height: SHEET_H,
    borderTopLeftRadius: 16, borderTopRightRadius: 16,
    overflow: 'hidden', borderTopWidth: 1, borderColor: C.frame,
  },
  handle: {
    alignSelf: 'center', width: 40, height: 4, borderRadius: 2,
    backgroundColor: C.frame, marginTop: 10, marginBottom: 2,
  },
  scroll:        { flex: 1 },
  scrollContent: { paddingHorizontal: 14, paddingTop: 4 },

  sectionBar: onMetal(pt, {
    borderTopWidth: StyleSheet.hairlineWidth, borderTopColor: C.divider,
    paddingTop: 12, paddingBottom: 6, marginTop: 6,
  }, { borderTopColor: pt.rule }),
  sectionBarFirst: { borderTopWidth: 0, marginTop: 2 },
  sectionRow: { flexDirection: 'row', alignItems: 'center', gap: 8 },
  sectionLabel: onMetal(pt, {
    color: C.sectionC, fontFamily: 'Atkinson Hyperlegible', fontSize: 12,
    fontWeight: 'bold', letterSpacing: 2,
  }, { ...engraveText(pt), fontSize: 11, letterSpacing: 2.2 }),

  footerRow: onMetal(pt, {
    flexDirection: 'row', justifyContent: 'space-between', alignItems: 'center',
    borderTopWidth: StyleSheet.hairlineWidth, borderTopColor: C.divider,
    marginTop: 14, paddingTop: 14, paddingHorizontal: 2,
  }, { borderTopColor: pt.rule }),
  footerBrand: onMetal(pt, {
    color: C.text, fontFamily: 'Atkinson Hyperlegible', fontSize: 15,
    fontWeight: 'bold', letterSpacing: 1.5,
  }, engraveText(pt)),
  footerAboutHint: onMetal(pt, {
    color: C.sectionC, fontFamily: 'Atkinson Hyperlegible', fontSize: 10,
    letterSpacing: 2, marginTop: 1,
  }, engraveText(pt, pt.note)),
  footerServer: { flexDirection: 'row', alignItems: 'center', gap: 8 },
  footerLogo:   { width: 30, height: 30 },
  footerLogoChip: { backgroundColor: 'rgba(235,235,235,0.92)', borderRadius: 7, padding: 3 },
  footerServerName: onMetal(pt, {
    color: C.text, fontFamily: 'Atkinson Hyperlegible', fontSize: 13,
    fontWeight: 'bold', letterSpacing: 1, textAlign: 'right',
  }, engraveText(pt)),
  footerServerVer: onMetal(pt, {
    color: C.sliderLabel, fontFamily: 'Atkinson Hyperlegible', fontSize: 11,
    letterSpacing: 1, textAlign: 'right', marginTop: 1,
  }, engraveText(pt, pt.note)),

  btnRow:    { flexDirection: 'row', flexWrap: 'wrap', gap: 6, paddingVertical: 4 },
  btnRowCol: { flexDirection: 'column', gap: 6 },
  /* ★ V12 Waterfall Speed: DEFAULT + SMOOTH outlined together as the INTERPOLATED pair. The sheet's own control-edge
   *  colour (C.frame), so it reads on default / silver / black alike; the caption is the note style, smaller. */
  wfInterpGroup: { borderWidth: 1, borderColor: C.frame, borderRadius: 8, paddingHorizontal: 4, paddingTop: 4, paddingBottom: 2, alignItems: 'center' },
  wfInterpRow:   { flexDirection: 'row', gap: 6 },
  /* Five keys with numbers: narrower than the sheet's default key so they wrap cleanly on an SE in Display Zoom. */
  wfSpeedBtn:    pt.metal ? { minWidth: 0, paddingHorizontal: 8 } : { paddingHorizontal: 10 },
  wfInterpCap:   onMetal(pt, { color: C.note, fontFamily: 'Atkinson Hyperlegible', fontSize: 10, letterSpacing: 0.5, marginTop: 2 }, engraveText(pt, pt.note)),
  optRow:    { paddingTop: 2, paddingBottom: 0 },

  // a11y .lsv-mp-btn: 15px text, 11×16 padding
  btn: {
    backgroundColor: C.btnBg, borderWidth: 1, borderColor: C.border,
    borderRadius: 5, paddingHorizontal: 16, paddingVertical: 11,
    alignItems: 'center', justifyContent: 'center',
  },
  btnActive:     { backgroundColor: C.active, borderColor: pt.gold.selBorder },
  // Keyboard focus ring — deliberately distinct from ACTIVE (which means "this
  // setting is on"). Focus is where the keyboard is, not what is selected.
  btnFocused:    { borderColor: C.focus, borderWidth: 2 },
  // Amber rather than the focus green: this is an explanation of why the green is not moving.
  fkaNote:      onMetal(pt, { borderWidth: 1, borderColor: pt.gold.noticeBorder, borderRadius: 6,
                  backgroundColor: 'rgba(60,40,0,0.5)', padding: 10, marginBottom: 10 }, windowStyle(pt)),
  fkaNoteTitle: { color: pt.gold.notice, fontSize: 11, letterSpacing: 1, marginBottom: 5 },
  fkaNoteBody:  { color: C.textSoft, fontSize: 11, lineHeight: 16 },
  fkaNoteKey:   { color: pt.gold.notice, fontWeight: '700' },
  // Dim and small: an explanation, not a warning — nothing has gone wrong.
  kbSkipNote:    onMetal(pt, { color: C.sectionC, fontSize: 10, lineHeight: 14, paddingHorizontal: 2, paddingBottom: 6, opacity: 0.85 }, { ...engraveText(pt, pt.note), opacity: 1 }),
  dropHeaderFocused: { borderWidth: 2, borderColor: C.focus, borderRadius: 5, margin: -2 },
  // Dropdown rows are a dense list with only a divider, so focus is a background tint —
  // a 2px border would shift every row as focus moved down it.
  dropItemFocused: { backgroundColor: pt.ink.focusBg },
  btnSelected:   { borderColor: pt.gold.selBorder }, // selected but not running (skin)
  btnDanger:     { backgroundColor: C.danger, borderColor: C.dangerBorder },
  btnFull:       { flex: 1, alignSelf: 'stretch' },
  // Colour map dropdown
  dropHeader: onMetal(pt, {
    flexDirection: 'row', justifyContent: 'space-between', alignItems: 'center',
    backgroundColor: C.btnBg, borderWidth: 1, borderColor: C.border,
    borderRadius: 4, paddingHorizontal: 12, paddingVertical: 9, marginVertical: 4,
  }, windowStyle(pt)),
  dropHeaderText: onMetal(pt, { color: C.text, fontFamily: 'Atkinson Hyperlegible', fontSize: 15, fontWeight: 'bold', letterSpacing: 0.5 }, { color: pt.winText }),
  dropChevron:    onMetal(pt, { color: C.key, fontSize: 10 }, { color: pt.winDim }),
  dropList: onMetal(pt, {
    borderWidth: 1, borderColor: C.border, borderRadius: 4, maxHeight: 240,
    marginBottom: 6, overflow: 'hidden', backgroundColor: 'rgba(0,0,0,0.25)',
  }, windowStyle(pt)),
  dropItem: onMetal(pt, {
    paddingHorizontal: 12, paddingVertical: 8,
    borderBottomWidth: StyleSheet.hairlineWidth, borderBottomColor: C.divider,
  }, { borderBottomColor: pt.winRule }),
  dropItemActive:     onMetal(pt, { backgroundColor: C.active }, { backgroundColor: 'rgba(255,255,255,0.08)' }),
  dropItemText:       { color: C.key, fontFamily: 'Atkinson Hyperlegible', fontSize: 15, letterSpacing: 0.5 },
  dropItemTextActive: { color: pt.gold.sel, fontWeight: 'bold' },

  btnText:       { color: C.key, fontFamily: 'Atkinson Hyperlegible', fontSize: 15, fontWeight: 'bold', letterSpacing: 0.5 },
  btnTextActive: { color: pt.gold.sel },
  btnTextDanger: { color: C.btnDangerText },

  profileDrop: { paddingVertical: 6 },
  profileDropHead: {
    flexDirection: 'row', alignItems: 'center', justifyContent: 'space-between',
    paddingHorizontal: 12, paddingVertical: 9, borderRadius: 8,
    borderWidth: 1, borderColor: C.border, backgroundColor: C.btnBg,
  },
  profileDropHeadText: { color: C.text, fontFamily: 'Atkinson Hyperlegible', fontSize: 14, flex: 1 },
  profileDropChevron: { color: C.key, fontSize: 14, marginLeft: 8 },
  profileDropList: {
    marginTop: 4, borderRadius: 8, borderWidth: 1, borderColor: C.border, maxHeight: 300,
    backgroundColor: C.btnBg, overflow: 'hidden',
  },
  profileDropItem: { paddingHorizontal: 12, paddingVertical: 10, borderBottomWidth: StyleSheet.hairlineWidth, borderBottomColor: C.divider },
  profileDropItemSub: { paddingLeft: 22, paddingRight: 12, paddingVertical: 10, borderBottomWidth: StyleSheet.hairlineWidth, borderBottomColor: C.divider },
  profileDropItemText: { color: C.text, fontFamily: 'Atkinson Hyperlegible', fontSize: 14 },
  profileChipTextActive: { color: pt.gold.sel },
  // ★ In use by someone else: the busy MEANING (amber; white on amber / neon text).
  profileItemInUse: { backgroundColor: withAlpha(C.busy, 0.10) },
  profileTextInUse: { color: C.busy },
  sdrHeadRow: { flexDirection: 'row', alignItems: 'center', gap: 8, paddingHorizontal: 12, paddingTop: 11, paddingBottom: 6, backgroundColor: 'rgba(255,255,255,0.04)' },
  sdrHeadText: { flexShrink: 1, color: C.sectionC, fontFamily: 'Atkinson Hyperlegible', fontSize: 12, fontWeight: '700', letterSpacing: 0.4 },
  sdrBadge: { fontFamily: 'Atkinson Hyperlegible', fontSize: 9, fontWeight: '700', letterSpacing: 0.5, overflow: 'hidden', borderRadius: 3, paddingHorizontal: 5, paddingVertical: 2, color: '#0a0a0a' },
  sdrBadgeInUse: { backgroundColor: C.busy },       // amber — busy, switching may disturb (a meaning)
  sdrBadgeCurrent: { backgroundColor: C.current },  // green — this is where you are (white on green / teal text)
  etiquette: { marginBottom: 8, paddingHorizontal: 10, paddingVertical: 8, borderRadius: 6, borderWidth: 1, borderColor: withAlpha(C.busy, 0.45), backgroundColor: withAlpha(C.busy, 0.10) },
  etiquetteText: { color: C.etiquetteText, fontFamily: 'Atkinson Hyperlegible', fontSize: 11.5, lineHeight: 16 },
  etiquetteLead: { color: C.busy, fontWeight: '700' },
  dabSpeedLabel: { color: C.textSoft, fontFamily: 'Atkinson Hyperlegible', fontSize: 11, marginTop: 8, marginBottom: 4 },
  dabSpeedRow: { flexDirection: 'row', gap: 8 },
  dabSpeedChip: {
    flex: 1, alignItems: 'center', paddingVertical: 8, borderRadius: 8,
    borderWidth: 1, borderColor: C.border, backgroundColor: C.btnBg,
  },
  dabSpeedChipActive: { borderColor: C.chipAct },
  dabSpeedChipText: { color: C.key, fontFamily: 'Atkinson Hyperlegible', fontSize: 13 },
  vtsRow: { flexDirection: 'row', alignItems: 'center', gap: 8, paddingVertical: 6 },
  vtsArrow: {
    backgroundColor: C.btnBg, borderWidth: 1, borderColor: C.border,
    borderRadius: 4, paddingHorizontal: 14, paddingVertical: 10,
    alignItems: 'center', justifyContent: 'center',
  },
  vtsArrowText: { color: pt.gold.glyph, fontSize: 18 },
  vtsInfo:  { flex: 1, alignItems: 'center', gap: 3 },
  vtsName:  { color: C.text, fontFamily: 'Atkinson Hyperlegible', fontSize: 14, letterSpacing: 1 },
  vtsFreq:  { color: C.sectionC, fontFamily: 'Atkinson Hyperlegible', fontSize: 11, letterSpacing: 1 },
  searchWrap: { paddingTop: 6, paddingBottom: 2 },
  bmEmpty: {
    color: C.textFaint, fontFamily: 'Atkinson Hyperlegible',
    fontSize: 12, paddingVertical: 6,
  },
  bmRow: {
    flexDirection: 'row', alignItems: 'center', gap: 10,
    paddingVertical: 8,
    borderBottomWidth: StyleSheet.hairlineWidth, borderBottomColor: C.divider,
  },
  bmTune: { flex: 1, flexDirection: 'row', alignItems: 'baseline', gap: 8 },
  bmName: { flexShrink: 1, color: C.text, fontFamily: 'Atkinson Hyperlegible', fontSize: 14 },
  bmKey: {
    flexDirection: 'row', alignItems: 'center', gap: 6,
    paddingBottom: 6,
  },
  bmKeyDot: { width: 9, height: 9, borderRadius: 4.5, flexShrink: 0 },
  bmKeyTxt: {
    color: C.textDim, fontFamily: 'Atkinson Hyperlegible',
    fontSize: 11, marginRight: 10,
  },
  bmFreq: { flexShrink: 0, color: C.freq, fontFamily: 'Atkinson Hyperlegible', fontSize: 12 },
  bmDel:  { color: 'rgba(220,80,80,0.85)', fontSize: 16, paddingHorizontal: 6 },
  bmImportBox: { minHeight: 90, textAlignVertical: 'top', marginTop: 4 },
  bmImportMsg: {
    color: C.good, fontFamily: 'Atkinson Hyperlegible',
    fontSize: 12, paddingVertical: 4,
  },
  searchInput: {
    backgroundColor: 'rgba(255,255,255,0.06)',
    borderWidth: 1, borderColor: C.frame, borderRadius: 8,
    color: C.text, fontFamily: 'Atkinson Hyperlegible', fontSize: 14,
    paddingHorizontal: 12, paddingVertical: 9,
  },
  searchDrop: {
    marginTop: 4, borderWidth: 1, borderColor: C.frame,
    borderRadius: 8, backgroundColor: 'rgba(0,0,0,0.45)', overflow: 'hidden',
  },
  searchScroll: { maxHeight: 240 },
  searchHint: {
    color: C.textFaint, fontFamily: 'Atkinson Hyperlegible',
    fontSize: 11, paddingHorizontal: 10, paddingVertical: 6,
  },
  searchMsg: {
    color: C.textDim, fontFamily: 'Atkinson Hyperlegible',
    fontSize: 13, paddingHorizontal: 10, paddingVertical: 10,
  },
  searchRow: {
    flexDirection: 'row', alignItems: 'center', gap: 8,
    paddingHorizontal: 10, paddingVertical: 9,
    borderTopWidth: StyleSheet.hairlineWidth, borderTopColor: C.divider,
  },
  searchFreq: {
    color: C.freq, fontFamily: 'Atkinson Hyperlegible', fontSize: 12,
    width: 92,
  },
  searchMode: {
    color: C.textDim, fontFamily: 'Atkinson Hyperlegible',
    fontSize: 11, width: 42,
  },
  searchName: {
    flex: 1, color: C.text, fontFamily: 'Atkinson Hyperlegible', fontSize: 13,
  },
  searchRpt: { fontSize: 11 },

  sliderRow:   { paddingVertical: 4, gap: 4 },
  sliderLabel: onMetal(pt, { color: C.sliderLabel, fontFamily: 'Atkinson Hyperlegible', fontSize: 13, letterSpacing: 1, width: 90, flexShrink: 0 }, { ...engraveText(pt), fontSize: 11 }),
  bwRow:    { flexDirection: 'row', alignItems: 'center', gap: 6, paddingVertical: 2 },
  bwMirrorRow:  { flexDirection: 'row', alignItems: 'center', gap: 4, paddingVertical: 2 },
  bwHalfSlider: { flex: 1, height: 32 },
  bwEdgeVal:    { color: pt.gold.value, fontFamily: 'Atkinson Hyperlegible', fontSize: 10, minWidth: 44, textAlign: 'center' },
  bwLabel:  onMetal(pt, { color: C.sectionC, fontFamily: 'Atkinson Hyperlegible', fontSize: 11, letterSpacing: 1, width: 32 }, engraveText(pt)),
  bwSlider: { flex: 1, height: 32 },
  bwVal:    onMetal(pt, { color: pt.gold.value, fontFamily: 'Atkinson Hyperlegible', fontSize: 11, minWidth: 68, textAlign: 'right' }, engraveText(pt, pt.value)),
  sliderWrap:  { flexDirection: 'row', alignItems: 'center', gap: 8, flex: 1 },
  sliderVal:   onMetal(pt, { color: C.text, fontFamily: 'Atkinson Hyperlegible', fontSize: 14, minWidth: 72, textAlign: 'right' }, { ...engraveText(pt, pt.value), fontWeight: '700', fontSize: 12 }),

  stepSlider: { flexDirection: 'row', alignItems: 'center', gap: 8, paddingVertical: 4 },
  stepSliderBtn: {
    backgroundColor: C.btnBg, borderWidth: 1, borderColor: C.border,
    borderRadius: 4, width: 32, height: 32, alignItems: 'center', justifyContent: 'center',
  },
  stepSliderBtnTxt: { color: pt.gold.glyph, fontSize: 18, fontWeight: 'bold', lineHeight: 22 },
  stepSliderVal: { color: pt.gold.value, fontFamily: 'Atkinson Hyperlegible', fontSize: 12, flex: 1, textAlign: 'center' },

  subPanel: onMetal(pt, {
    backgroundColor: 'rgba(255,255,255,0.04)', borderRadius: 6,
    borderWidth: StyleSheet.hairlineWidth, borderColor: C.divider,
    padding: 10, marginBottom: 4,
  }, { backgroundColor: 'transparent', borderColor: pt.rule }),
  subLabel:      onMetal(pt, { color: C.sectionC, fontFamily: 'Atkinson Hyperlegible', fontSize: 12, letterSpacing: 1, paddingTop: 8, paddingBottom: 3 }, engraveText(pt)),
  subLabelSmall: onMetal(pt, { fontSize: 10, opacity: 0.5 }, { opacity: 1, color: pt.note }),

  // Display-settings back header
  backRow: {
    flexDirection: 'row', alignItems: 'center', justifyContent: 'space-between',
    backgroundColor: C.btnBg, borderWidth: 1, borderColor: C.border,
    borderRadius: 5, paddingHorizontal: 14, paddingVertical: 11, marginBottom: 8,
  },
  backRowChevron: { color: pt.gold.glyph, fontFamily: 'Atkinson Hyperlegible', fontSize: 15, fontWeight: 'bold' },
  backRowTitle:   onMetal(pt, { color: C.text, fontFamily: 'Atkinson Hyperlegible', fontSize: 15, fontWeight: 'bold', letterSpacing: 1 }, { ...engraveText(pt), fontSize: 12, letterSpacing: 2.2 }),

  recTimer: { flexDirection: 'row', alignItems: 'center', gap: 8, paddingVertical: 4 },
  recDot:   { width: 8, height: 8, borderRadius: 4, backgroundColor: '#cc2222' },
  recTime:  { color: pt.gold.readout, fontFamily: 'Atkinson Hyperlegible', fontSize: 13 },
  // ★ An error is the BAD meaning — white BOLD on red text (meaningsFor), so it never reads as ordinary text.
  dspError: { color: C.bad, ...(C.badBold ? { fontWeight: '700' as const } : null), fontFamily: 'Atkinson Hyperlegible', fontSize: 13, paddingBottom: 6 },

  ctrlRow:   { paddingVertical: 4, gap: 4 },
  ctrlLabel: onMetal(pt, { color: C.sectionC, fontFamily: 'Atkinson Hyperlegible', fontSize: 10, letterSpacing: 1.5 }, { ...engraveText(pt), width: 96, lineHeight: 12, letterSpacing: 1.4 }),
  // CONTROL CUSTOMISATION selector keys — share the row evenly (six colour keys, or TRANSPARENCY
  // ON / OFF) so no key wraps onto a line of its own on an SE.
  selKey:     { flex: 1, paddingHorizontal: 4, minHeight: 44 },
  selKeyText: { fontSize: 13 },
  // A lit LED: the colour, with its own glow (iOS shadow; Android draws the dot without the halo).
  selDot:     { width: 12, height: 12, borderRadius: 6, shadowOpacity: 0.9, shadowRadius: 4,
                shadowOffset: { width: 0, height: 0 } },
  selNote:    onMetal(pt, { color: C.sectionC, fontFamily: 'Atkinson Hyperlegible', fontSize: 12, fontStyle: 'italic',
                paddingVertical: 10, paddingHorizontal: 2 }, engraveText(pt, pt.note)),

  swatchRow:  { flexDirection: 'row', flexWrap: 'wrap', gap: 12, paddingVertical: 4 },
  swatch:     { width: 32, height: 32, borderRadius: 16, borderWidth: 3, borderColor: 'transparent' },
  swatchLabelled: { width: 52, alignItems: 'center', justifyContent: 'center' },
  swatchLabel: { fontSize: 9, fontWeight: '700', letterSpacing: 0.5, color: '#101010' },
  swatchActive: onMetal(pt, { borderColor: '#fff' }, { borderColor: pt.legendLit }),
  cmapStrip:          { gap: 6, flexDirection: 'row', paddingBottom: 4 },
  cmapPill:           { backgroundColor: C.btnBg, borderWidth: 1, borderColor: C.border, borderRadius: 4, paddingHorizontal: 8, paddingVertical: 3 },
  cmapPillActive:     { backgroundColor: C.active, borderColor: pt.gold.sel },
  cmapPillText:       { color: C.key, fontFamily: 'Atkinson Hyperlegible', fontSize: 11 },
  cmapPillTextActive: { color: pt.gold.sel },

  instanceUrl: onMetal(pt, { color: C.textFaint, fontFamily: 'Atkinson Hyperlegible', fontSize: 11, paddingBottom: 4 }, engraveText(pt, pt.note)),

  closeBtn: {
    margin: 12, alignSelf: 'center', backgroundColor: C.btnBg,
    borderWidth: 1, borderColor: C.border, borderRadius: 6,
    paddingHorizontal: 24, paddingVertical: 8,
  },
  closeBtnText: { color: pt.gold.close, fontFamily: 'Atkinson Hyperlegible', fontSize: 12, fontWeight: 'bold', letterSpacing: 1 },
  backRowMetal: { flexDirection: 'row', alignItems: 'center', gap: 10, marginBottom: 8 },
  ctrlLine: onMetal(pt, { gap: 4 }, { flexDirection: 'row', alignItems: 'center', gap: 8 }),
  ctrlKeys: onMetal(pt, {}, { flex: 1 }),
  wfNote: onMetal(pt, { color: C.note, fontFamily: 'Atkinson Hyperlegible', fontSize: 11, lineHeight: 15, paddingHorizontal: 4, marginTop: 4 }, engraveText(pt, pt.note)),
}); };

/** ★★ NOTHING RUNS WHILE THE SHEET IS SHUT. The body has 22 hooks and ~250 lines of setup that
 *  used to execute on EVERY parent render — five a second with the RDS analyser open — before
 *  its own `if (!visible) return null`. Hooks cannot sit below an early return, so the return
 *  moved up a level. */
export default function MenuSheet(props: MenuSheetProps) {
  if (!props.visible) return null;
  return <MenuSheetBody {...props} />;
}
