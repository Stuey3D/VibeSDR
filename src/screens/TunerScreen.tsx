import { useEffect, useRef, useState, useCallback, useMemo } from 'react';
import { AppState, View, Text, TouchableOpacity, ScrollView, Image, ActivityIndicator, StyleSheet, Modal, Pressable, NativeEventEmitter, NativeModules, Alert, Platform, useWindowDimensions, Animated, Dimensions } from 'react-native';
import { LOGO_DECODE } from '../constants/logoDecode';
import * as FileSystem from 'expo-file-system/legacy';
import { noteRecordingServer } from '../services/recordingsIndex';
import RecordingsOverlay from '../components/RecordingsOverlay';
import AudioSheet from '../components/AudioSheet';
import { SafeAreaView, useSafeAreaInsets } from 'react-native-safe-area-context';
import AsyncStorage from '@react-native-async-storage/async-storage';
import { useRecordBuffer, bufferedSecondsOf } from '../hooks/useRecordBuffer';
import { noteAudioEvent } from '../services/audioPathLog';
import StepPicker from '../components/StepPicker';
import { useIsFocused } from '@react-navigation/native';
import { shortcutsSuppressed, useKeyboardMode, useRepeatingKeys, NAV_REPEAT_KEYS, ALL_REPEAT_KEYS, useNavFocus, useOverlay, useOverlayOpen, overlayOpenNow } from '../components/PanelNav';
import { useScreenHighlight, screenNavRef } from '../components/ScreenNav';
import { SCREEN_PRIORITY, keyDirOf, addPadFineListener, openPadGuide } from '../utils/hardwareKeys';
import { v4 as uuidv4 } from 'uuid';
import type { NativeStackScreenProps } from '@react-navigation/native-stack';
import { RootStackParamList, splashBridge } from '../../App';
import { useCoachmarkTour, tourRef } from '../components/Coachmark';
import { createBackend } from '../services/backendFactory';
import type { SDRBackend, FmdxState, FmdxServerInfo } from '../services/SDRBackend';
import { resolveStationLogo } from '../services/stationLogoCache';
import { getFavourites, toggleFavourite } from '../services/favourites';
import { isoToFlag, ituToIso, validIso } from '../services/rdsCountry';
import { useTheme, type ThemeTokens } from '../contexts/ThemeContext';
import ControlsBar, { createMeterBus, setNrBadgeText, setEnBadge } from '../components/ControlsBar';
import { VibePowerModule } from '../components/AudioPlayer';
import { watchProvider } from '../services/watchProvider';
import ChatDrawer, { type ChatMessage, useHiddenChatUsers } from '../components/ChatDrawer';
import VTSBar, { type VtsNotifData } from '../components/VTSBar';
import { useFaceplate } from '../contexts/FaceplateContext';
import RdsMark from '../components/RdsMark';
import { useMeasuredStereo } from '../hooks/useMeasuredStereo';
import { carrierOk } from '../utils/tefStereo';
import AnnunciatorLegend from '../components/AnnunciatorLegend';
import AdvRdsReadout, { ProgArt, RdsSignal } from '../components/AdvRdsReadout';
import TefServerBox from '../components/TefServerBox';
import HifiAnalyser from '../components/HifiAnalyser';
import type { Health, HealthLevel } from '../components/HealthPill';
import { rgba } from '../constants/faceplate';
import FreqModal from '../components/FreqModal';
import FmdxDial, { type DialStation } from '../components/FmdxDial';
import { dialKeyFor, pruneDial, stampUndatedDial } from '../services/dialSync';
import { fmdxDirectoryEntry, fetchFmdxIndexHtml, parseBwLimit } from '../services/fmdxDirectory';
import {
  fmdxAmReach, learnAm, fmdxBandOf, amBandRange, amSteps, amDefaultStep, clampToReach, fmtFmdxFreq, parseFmdxIndex,
  FMDX_AM_TOP, fmdxTuneResHz, type FmdxBand, type HzRange,
} from '../utils/fmdxBands';
import { type DrumFinger } from '../components/DrumWheel';
import { DrumFine, tunerFineStep } from '../utils/fineBySpeed';
import { fineThump, fineOffTick, useFineLatch } from '../components/fineIndicator';   // ★★ 12-12 FINE: a double tap on the drum
import { loadActiveEibiCached } from '../services/eibi';
import { deriveItuRegion, type ServerBookmark } from '../services/stations';
import { usePersonalBookmarks } from '../hooks/usePersonalBookmarks';
import { bookmarkDefaultName } from '../utils/bookmarkName';
import { requestSync } from '../services/cloudSync';
import { fmdxLayout, LOGO_BOX_COMPACT } from '../constants/fmdxLayout';
import { useReservedRegions, deckClearance } from '../hooks/useReservedRegions';
import { isFoldedFrontWindow, UiWindowOverride } from '../hooks/useUiScale';
import { rowClearance } from '../utils/duoGeometry';
import { useDeckReach, REACH_SHARE } from '../components/DeckReach';
import { FMDX_TUNE_LO, FMDX_TUNE_HI, FMDX_DIAL_VIEW_LO, FMDX_DIAL_VIEW_HI } from '../constants/fmBand';
import { appAlert } from '../components/AppAlert';
import { checkTlsAfterFailure } from '../services/tlsTrust';
import { tlsTarget } from '../utils/tlsPin';
import { canListenSecond, claimNative, releaseNative, dualSupported, foregroundEnded, leaveForeground, listenSecond, noteBackend,
         noteStatus, parkBackend, returnParams, roleOnMount, screenGone, setSideMuted, stopBackground, swapToBackground,
         takeParked, useDualShape, dualScreenOf } from '../services/dualServer';
import { dualEligible, secondServerHint } from '../services/dualMix';
import DualServerCard from '../components/DualServerCard';
import { psAsName, psDisplay, psPlaceholder } from '../utils/psPlaceholder';   // ★ "* RDS * (No Station Name)" (12-03)
// ★★ b103 a VibeServer-hosted TEF6686 on this screen (route.params.vibeTef)
import { VibeTefAdapter, type VibeTefInfo } from '../services/VibeTefAdapter';
import { nrStrengthOfLevel } from '../services/vfoAB';
import { nrPercentOfStrength, tefNrBadge } from '../constants/nrBadge';
import { fmdxReadoutRows, progArtFit, tefMediaCol, tefDeckMeter, tefBwKeys, tefCurBw, TEF_DEEMPH, tefAgcLabels } from '../utils/tefVibe';
import { barPos } from '../constants/sigMeterModel';
import { formatReading, type MeterUnit } from '../constants/meters';
import { mergeServerDial, serverDialFrom, tefFmSteps } from '../utils/tefVibe';
import LocalAudioPlayer from '../components/LocalAudioPlayer';
import GalleryOverlay from '../components/GalleryOverlay';
import DxLogOverlay from '../components/DxLogOverlay';
import { openAirSeaScreen } from './AirSeaScreen';
import { airSeaOffer, type AirSeaOffer } from '../services/airSeaViewer';
import { galleryOffer } from '../services/galleryOffer';
import { withReadAuth } from '../services/vibeAuth';
import { parseTefBand, tefBandBars, tefBandFootnote, tefBandInView, tefLiveEma, tefBandForView, tefBandKeep, TEF_KEEP_SETTLE_MS, type TefBand } from '../utils/tefBand';
import { tefDialList, tefDxStatusText, type TefDxEntry } from '../utils/tefDial';
import { TEF_LOOK_KEY, TEF_LOOK_LEGACY_BAR_KEY, TEF_LOOK_DEFAULT, TEF_BAR_DEFAULT, TEF_NEEDLE_DEFAULT, parseTefLook, serialiseTefLook, hexToRgbStr, type TefLook, type TefDxShow } from '../utils/tefLook';
import { dialHeightFor } from '../utils/tefDialLayout';
import { FmdxSnrAverager, snrWorthSending } from '../utils/fmdxNr';
import type { DialItem } from '../utils/tefDialLayout';
import TefLookSheet from '../components/TefLookSheet';
import ServersChip from '../components/ServersChip';
import { useServersChipAutoTuck } from '../components/useServersChipAutoTuck';
import { EDGE_TAB_W, EDGE_TAB_H } from '../components/edgeChipGeometry';
import { setDefaultInstance, getDefaultInstance, clearDefaultInstance } from '../services/defaultInstance';
import { getColorLUT } from '../assets/colormapUtils';
import { fetchBookmarks } from '../services/stations';
import { IS_TV, IS_APPLE_TV } from '../utils/tv';
import { fetchOccupancy } from '../services/sdrTypes';
import AntennaBandNotice from '../components/AntennaBandNotice';
import { parseAntennaBands, hasAntennaBands, type AntennaBands } from '../utils/antennaBands';
import { RadioDnsProgWatcher, type ProgInfo } from '../services/radioDnsProg';
import { countryForCoord } from '../services/countryLookup';

// FM-DX Webserver tuner screen (v7). Single shared hardware tuner: server-side
// demod + RDS, native MP3 audio. No waterfall — station/RDS panels fill the top,
// and the app's real control island (single VFO drum, no bandwidth) sits at the
// bottom so it reads as native VibeSDR. Chat is first-class (shared tuning).

type Props = NativeStackScreenProps<RootStackParamList, 'Tuner'>;

/** What the WATCH gets. One builder, so the live frame and the hello reply can
 *  never drift apart. `dBf` is FM-DX's own unit — the watch prints whatever string
 *  we hand it and so can never disagree with the phone about the signal. */
function watchFmdxPayload(s: FmdxState, level: number, rx: string,
                         antennas: { id: number; name: string }[] = []) {
  const iso = ituToIso(s.tx?.itu) || s.countryIso;
  return {
    eq: !!(s as any).eq,
    ims: !!(s as any).ims,
    ant: (s as any).ant ?? 0,
    antennas,
    freq: s.freqHz,
    ps: s.ps ?? '',
    rt: s.rt ?? '',
    pi: s.pi ?? '',
    sig: s.sig,
    users: s.users ?? 0,
    stereo: !!s.stereo,
    tx: s.tx?.tx ?? '',
    city: s.tx?.city ?? '',
    dist: Math.round(s.tx?.dist ?? 0),      // km from the SERVER's QTH, not ours
    rx,                                     // ...which is HERE. A distance needs an origin.
    pty: PTY[s.pty] ?? '',
    flag: validIso(iso) ? isoToFlag(iso) : '',
    meter: `${Math.round(s.sig)} dBf`,
    level,
  };
}

const PTY = [
  'None', 'News', 'Current Affairs', 'Information', 'Sport', 'Education', 'Drama',
  'Culture', 'Science', 'Varied', 'Pop Music', 'Rock Music', 'Easy Listening',
  'Light Classical', 'Serious Classical', 'Other Music', 'Weather', 'Finance',
  'Children', 'Social Affairs', 'Religion', 'Phone In', 'Travel', 'Leisure',
  'Jazz Music', 'Country Music', 'National Music', 'Oldies Music', 'Folk Music',
  'Documentary', 'Alarm Test', 'Alarm',
];

const FM_HI = FMDX_TUNE_HI;
/** Storage key for the per-server extended-band toggle and the learned floor. */
const extKeyFor = (base: string) => `fmdx_ext:${base}`;
/** ★★ Storage key for the AM range this server has been SEEN on (utils/fmdxBands.ts rule 2 — discussion #80). */
const amKeyFor = (base: string) => `fmdx_am:${base}`;
/** Narrowest dial zoom per band: FM's 2 MHz as ever; ~7 MW channels; 200 kHz of SW. */
/** ★★ 12-12 the header row this screen had until 12-12 (46 pt) — see sizeH. */
const HEADER_RECLAIMED = 46;
const MIN_SPAN: Record<FmdxBand, number> = { fm: 2_000_000, mw: 60_000, sw: 200_000 };
/** Best country for flag/logo: transmitter ITU (reliable) → RDS country_iso
 *  (only if a real code, not 'UN'/blank). Returns ISO alpha-2 or ''. */
function countryOf(st: FmdxState | null): string {
  return ituToIso(st?.tx?.itu) || (validIso(st?.countryIso) ? st!.countryIso!.trim().toUpperCase() : '');
}
// FM step ladder (Hz) — server accepts any kHz via T<kHz>, so we lock the STEP
// button to broadcast-FM-sensible values (1 kHz DX → 1 MHz coarse).
// ★ 50 kHz added 2026-07-30: it is the normal spacing across much of Europe (Italy especially), it
//   was the one common raster the ladder skipped, and the watch offers it — the two must agree.
const FM_STEPS = [1_000, 10_000, 50_000, 100_000, 1_000_000];
// VFO drum feel — ported from SDRScreen's velocity-adaptive tuning.
const DRUM_VFO_SENS = 22, VFO_FINE_MULT = 4, VFO_VEL_FINE = 40, VFO_VEL_FAST = 350;
const pad2 = (n: number) => String(n).padStart(2, '0');
/** Slide a dial window (span kept) so `f` is inside it and it stays inside `r` — the FM dial's rule, for MW / SW. */
function slideInto(v: HzRange, f: number, r: HzRange): HzRange {
  if (v.lo >= r.lo && v.hi <= r.hi && f >= v.lo && f <= v.hi) return v;
  const sp = Math.min(r.hi - r.lo, Math.max(1, v.hi - v.lo));
  let lo = f - sp / 2, hi = lo + sp;
  if (lo < r.lo) { lo = r.lo; hi = lo + sp; }
  if (hi > r.hi) { hi = r.hi; lo = hi - sp; }
  return { lo, hi };
}
const zulu = () => { const d = new Date(); return `${pad2(d.getUTCHours())}${pad2(d.getUTCMinutes())}z`; };

// Shared-tuner notice: remind ONCE PER APP RUN (listen session), not once per
// install and not on every server (re)connect. A module-level flag resets on a
// cold start, so each session the user is reminded a single time.
let fmdxNoticeShownThisSession = false;

/** ★★★ 103-2 the listener's NR / Adaptive / Electric Notch on a VibeServer TEF — {nr: level 0–20 (= % ÷ 5), auto, mains, hz}. */
const TEF_DSP_KEY = 'lsv_tef_listen_dsp';
/** The DX Log turns over only while nobody listens: every five minutes is plenty (the web's rate, tefDialLazy). */
const TEF_BAND_FETCH_MS = 5 * 60_000;

export default function TunerScreen({ route, navigation }: Props) {
  const focusC = useNavFocus();   // ★ focus ring: white on green controls (Stuart, 2026-10-12)
  const { baseUrl, instanceName } = route.params;
  /** ★★ b103 A VIBESERVER-HOSTED TEF6686 (SDRScreen hands it here on hwinfo radio.driver "tef"): the same screen, fed by
   *  the VibeServer connection (VibeTefAdapter) and its Opus audio (LocalAudioPlayer) instead of FM-DX's /text + MP3.
   *  Undefined for every FM-DX server — then nothing below changes. */
  const vt = route.params.vibeTef;
  /** What this device files per-receiver data under (the dial's names, AM sightings): the RADIO on a VibeServer. */
  const storeBase = vt ? vt.radioBase : baseUrl;
  /* ★★ V12 TWO SERVERS AT ONCE — FM-DX TAKES PART TOO (Stuart, 2026-10-30: "FM-DX is probably the easiest to do all we
   *  need to do is add the option in the back button to connect a 2nd server"). Its MP3 is decoded natively into the MAIN
   *  player and only there, so an FM-DX side always has the main player: as server 2 it takes it and server 1 moves to
   *  the second voice FIRST (dualMix.attachSecond → dualServer.moveToAux) — decided on this FIRST RENDER, before any
   *  effect starts FM-DX's audio. Two FM-DX servers cannot pair (canPair): the second ends the first, as before. */
  const dualParams = useMemo(() => ({ ...route.params, serverType: 'fmdx' as const }), [route.params]);
  // ★ b103 a VibeServer TEF takes no part in a pairing (its audio is the VibeServer pump, not FM-DX's MP3 player).
  const [dualSideId] = useState<string | null>(() => (vt ? null : roleOnMount(dualParams as never, uuidv4)));
  /** ★ The listener this screen is — a side coming BACK (a swap, the server list's ‹ Back) is the same one, and adopts
   *  the adapter still playing (dualServer.takeParked), never a second session on the shared tuner. */
  const sessionUuid = useMemo(() => dualSideId
    // ★★★ 103-3 a VibeServer TEF keeps the session SDRScreen opened (see its hand-over): one listener, never two
    ?? (vt?.session || null)
    ?? (typeof route.params.dualSide === 'string' && route.params.dualSide ? route.params.dualSide : null)
    ?? uuidv4(), [baseUrl]);   // eslint-disable-line react-hooks/exhaustive-deps
  const dualShape = useDualShape();
  const dualMyId = !vt && dualSupported && dualEligible(dualParams) ? sessionUuid : null;
  const dualIdRef = useRef<string | null>(null);
  dualIdRef.current = dualMyId;
  /** ★ How a recording made here is filed in Recordings: the server's name, else its host. */
  const recServerName = instanceName || String(baseUrl ?? '').replace(/^\w+:\/\//, '').replace(/\/.*$/, '');
  const { theme: baseTheme } = useTheme();
  const insets = useSafeAreaInsets();
  /* ★★★ THE FM-DX SCREEN FOLLOWS THE COLOUR SCHEME (Stuart, 2026-10-02, a blue VCR deck under a green and
   *  yellow screen). On silver / black it takes the faceplate's DISPLAY text colour — the same resolved
   *  colour the VTS and the deck's readouts light in, neon under Nixie (resolveTextColour) — for its text,
   *  chips and borders, and the dial's scale. The default chassis keeps today's theme exactly (§13.1).
   *  ★ Meaning colours stay: the favourite heart, the red errors and paused banner, the dial's red pointer. */
  const fp = useFaceplate();
  const skinned = fp.settings.chassis !== 'default';
  const theme = useMemo<ThemeTokens>(() => {
    if (!skinned) return baseTheme;
    const tx = fp.text;
    return {
      ...baseTheme,
      freqColor: tx.hot, btnText: tx.hot, btnActiveText: tx.core, snrColor: tx.core,
      sectionColor: rgba(tx.rgb, 0.75), unitColor: rgba(tx.rgb, 0.62),
      btnBorder: rgba(tx.rgb, 0.35), btnActiveBdr: rgba(tx.rgb, 0.8), btnActiveBg: rgba(tx.rgb, 0.14),
      barBorder: rgba(tx.rgb, 0.25),
    };
  }, [baseTheme, skinned, fp.text]);
  const dialInk = skinned ? fp.text.rgb : undefined;
  const styles = useMemo(() => makeStyles(theme), [theme]);

  const backendRef = useRef<SDRBackend | null>(null);
  const pausedRef = useRef(false);   // power-saving pause — freezes the meter + SNR
  // The /text stream pushes state many times a second (signal meter etc.). A full
  // React re-render per frame pegs the JS thread → iOS kills the app for exceeding
  // its background-CPU limit. So the live meter is driven imperatively (meterBus,
  // no re-render) and the React state (panels/dial) is committed at ~5 Hz only.
  const latestStRef = useRef<FmdxState | null>(null);
  const stThrottleRef = useRef<ReturnType<typeof setTimeout> | null>(null);
  const destroyed = useRef(false);

  const [st, setSt] = useState<FmdxState | null>(null);
  const [connected, setConnected] = useState(false);
  /* ★★★ 103-2 (Stuart 12-07: "where we reused the FM-DX screen in the app some of our specific options such as the NR is
   *  missing"): a VibeServer TEF's AUDIO gets the web's NOISE rows — NR (the web's percent, level = % ÷ 5), ADAPTIVE, and
   *  the ELECTRIC NOTCH. On a TEF the server sends plain audio and the listener's own device runs these (flags kClientFx /
   *  kStereoOk, NR LINKED on the two ears); the client picks the route (clientNrMode.ts). One remembered choice for every
   *  TEF (TEF_DSP_KEY). ★★ 12-10 an FM-DX server: the same NR + Adaptive, run on this device on its MP3 audio (below). */
  const [tefNr, setTefNr] = useState(0);
  const [tefNrAuto, setTefNrAuto] = useState(false);
  const [tefMains, setTefMains] = useState<{ on: boolean; hz: 50 | 60 }>({ on: false, hz: 50 });
  /** ★★ 12-14 AUTO NOTCH on a VibeServer TEF's AM (the web's AUTO NOTCH row on a TEF): the listener's own, run on this device
   *  (the TEF's frames say no server notch ran — local_sdr_shim.cpp, no kServerNotch); the client notch runs on MONO audio
   *  only (clientNrMode clientShouldRunNotch), so on FM stereo it would do nothing and is not offered there (AGENTS.md). */
  const [tefNotch, setTefNotch] = useState(false);
  const tefDspLoaded = useRef(false);
  useEffect(() => {
    AsyncStorage.getItem(TEF_DSP_KEY).then((v) => {
      try {
        const o = v ? JSON.parse(v) : null;
        if (o && typeof o.nr === 'number') setTefNr(Math.max(0, Math.min(20, o.nr)));
        if (o && typeof o.auto === 'boolean') setTefNrAuto(o.auto);
        if (o && typeof o.mains === 'boolean') setTefMains({ on: o.mains, hz: o.hz === 60 ? 60 : 50 });
        if (o && typeof o.notch === 'boolean') setTefNotch(o.notch);
      } catch {}
      tefDspLoaded.current = true;
    }).catch(() => { tefDspLoaded.current = true; });
  }, []);
  /** ★ GitHub #52: bumped when the person trusts this server's certificate, to connect again. */
  const [tlsEpoch, setTlsEpoch] = useState(0);
  const [paused, setPaused] = useState(false);   // power-saving pause (media controls) → disconnected
  const [error, setError] = useState<string | null>(null);
  const [logo, setLogo] = useState<string | null>(null);
  /** ★★ 12-12 the logo's own width / height (0 = not known yet): its box is fitted to it — no letterbox bands */
  const [logoAr, setLogoAr] = useState(0);
  useEffect(() => { setLogoAr(0); }, [logo]);
  const lastLogoName = useRef<string>('');

  // Client-learned dial map: every RDS name we decode is pinned to its frequency
  // on the vintage dial, persisted per server. Accumulate in a ref, flush to state
  // + storage debounced.
  const [dialStations, setDialStations] = useState<DialStation[]>([]);
  /** ★ What the dial DRAWS: a pinned placeholder PS labelled ("* RDS * (No Station Name)", 12-03); the stored names stay raw. */
  /* ★★ b103 A VIBESERVER TEF: THE SERVER'S OWN STATION LIST ON THE DIAL (Stuart 12-06). The server learns every station
   *  its TEF hears from RDS (bmLearn — the same store the web page's dial reads, GET /bookmarks) and the owner's saved
   *  ones; that list names the dial, and wins a frequency over a name this device learned there (tefVibe.mergeServerDial).
   *  Fetched on connect, and again — at most every 2 minutes — when a station is heard that the list has not got yet
   *  (the server has just learned it). Never polled on a timer: the list can be hundreds of KB (stations.ts ETag note). */
  const [serverDial, setServerDial] = useState<DialStation[]>([]);
  const serverDialAt = useRef(0);
  const refreshServerDial = useCallback(() => {
    if (!vt) return;
    serverDialAt.current = Date.now();
    fetchBookmarks(vt.radioBase, vt.authSuffix ?? '')
      .then((list) => { if (!destroyed.current) setServerDial(serverDialFrom(list)); })
      .catch(() => {});
  }, [vt?.radioBase, vt?.authSuffix]);   // eslint-disable-line react-hooks/exhaustive-deps
  const dialMerged = useMemo(() => (vt ? mergeServerDial(serverDial, dialStations) : dialStations), [vt, serverDial, dialStations]);
  const dialShown = useMemo(() => dialMerged.map((d) => (psPlaceholder(d.name) && d.name.trim() ? { ...d, name: psDisplay(d.name) } : d)),
                            [dialMerged]);
  const dialMapRef = useRef<Map<number, DialStation>>(new Map());
  const dialFlushTimer = useRef<ReturnType<typeof setTimeout> | null>(null);
  const DIAL_KEY = dialKeyFor(storeBase);
  // How stale a lastHeard has to get before a re-hear is worth a write. Without
  // this every RDS frame while parked on a station would rewrite the whole dial.
  const TOUCH_MS = 3600_000;
  const learnStation = useCallback((freqHz: number, name: string, pi?: string) => {
    const n = name.trim();
    if (n.length < 2) return;                          // wait for a real PS lock
    const now = Date.now();
    const prev = dialMapRef.current.get(freqHz);
    // ★ A NEW STATION TAKES THE SLOT. Same frequency, different PI is a
    // different broadcaster — replace it, don't merge, or the dial keeps
    // showing whoever used to be there.
    const displaced = !!(prev && prev.pi && pi && prev.pi !== pi);
    // ★ An encoder-default PS ("* RDS *", 12-03) never replaces a real name already pinned for the same station.
    if (prev && !displaced && psPlaceholder(n) && !psPlaceholder(prev.name)) return;
    const unchanged = !!prev && !displaced && prev.name === n && (!pi || prev.pi === pi);
    if (unchanged && now - (prev!.lastHeard ?? 0) < TOUCH_MS) return;  // no spam while parked
    dialMapRef.current.set(freqHz, { freqHz, name: n, lastHeard: now, pi: pi || prev?.pi });
    // Update the dial LIVE as you tune; persist to storage debounced.
    const arr = pruneDial([...dialMapRef.current.values()]);
    dialMapRef.current = new Map(arr.map((s) => [s.freqHz, s]));
    setDialStations(arr);
    if (dialFlushTimer.current) clearTimeout(dialFlushTimer.current);
    dialFlushTimer.current = setTimeout(() => {
      AsyncStorage.setItem(DIAL_KEY, JSON.stringify(arr)).catch(() => {});
      requestSync();
    }, 800);
  }, [DIAL_KEY]);

  // Tuning: displayFreq is what the pill/drum show; while dragging we update it
  // locally and only COMMIT (tune the shared radio) on settle so a drum spin
  // doesn't spam retunes for everyone. When not dragging, the server frame drives it.
  const [displayFreq, setDisplayFreq] = useState(95_000_000);
  const [step, setStep] = useState(100_000);
  /** Mirror of `step` for callbacks that outlive a render (the watch handlers are
   *  attached once). */
  const stepRef = useRef(step);
  /** The iPhone's real SYSTEM volume (0…1). The watch sends DELTAS against it — never
   *  an absolute — because the phone owns the value and the wrist only nudges it. */
  const sysVolRef = useRef(1);
  useEffect(() => { stepRef.current = step; }, [step]);
  /** Where the RECEIVER is (from /static_data). Every txInfo distance is measured
   *  from here, so the watch needs it to make "46 km" mean anything. */
  const rxNameRef = useRef('');
  const [freqModalOpen, setFreqModalOpen] = useState(false);

  // ── Band extent ─────────────────────────────────────────────────────────────
  // ★ THE DIAL GROWS ONLY ON A CONFIRMED TUNE — never on an attempted one.
  //
  // The dial reads 87.5–108 as it always has, which is the right scale for very
  // nearly every server: a 44 MHz dial would squash the band all the listening
  // happens in to make room for frequencies most receivers never visit. It
  // stretches down only to where this radio has been SEEN to tune.
  //
  // "Seen", not "asked". An out-of-range T<kHz> is dropped by the server in
  // silence (server/index.js) and our display snaps back a second or so later —
  // so growing on the attempt would leave a nudge towards 71 MHz with a
  // permanently stretched dial and nothing down there. Only the server's own
  // reported frequency counts as proof.
  //
  // Tuning itself is NOT clamped at 87.5 — that clamp is what put a server parked
  // on 84 MHz out of reach. It is clamped to the receiver's 64 MHz sweep instead;
  // anything the owner disallows simply doesn't take, and we say so.
  const [confirmedLo, setConfirmedLo] = useState(FMDX_DIAL_VIEW_LO);
  const confirmedLoRef = useRef(confirmedLo);
  /** Dial floor: 1 MHz of headroom below the lowest confirmed frequency, so the
   *  proven edge isn't jammed against the dial's end and there is somewhere to
   *  tune next. Never above the standard band's own 87.5. */
  const evidenceFloor = confirmedLo >= FMDX_DIAL_VIEW_LO ? null
             : Math.max(FMDX_TUNE_LO, Math.floor((confirmedLo - 1_000_000) / 1_000_000) * 1_000_000);

  // ★★★ THE SERVER DOES DECLARE ITS RANGE — just not to us. `server/fmdx_list.js`
  // posts a `bwLimit` string ("65 - 108 MHz") to the fm-dx.org directory, which
  // this app already fetches and, until now, threw away. Confirmed by the
  // webserver's author: "they do announce it, but only on maps, i might have to
  // add something in the API tho" (2026-07-28).
  //
  // ★ This is strictly better than growing on confirmation, and it covers the one
  // case confirmation CANNOT: a server that limits tuning refuses out-of-range
  // commands in silence, so it can never prove its own floor by being tuned to.
  // Matched by host, so a manually typed URL that happens to be listed benefits
  // too; anything unlisted returns null and falls back to the learned path.
  /* ★★★ WHAT THE SERVER SAYS ABOUT ITS LIMIT AND DEVICE (discussion #80 — utils/fmdxBands.ts). The directory row first
   *  (bwLimit '' = no limit; `tuner` = the device); for a server it does not list, the server's own index page, which
   *  renders the same two facts. Neither reachable → the limit stays UNKNOWN, which offers nothing on device alone. */
  const [limitInfo, setLimitInfo] = useState<{ known: boolean; limit: HzRange | null; device: string }>(
    { known: false, limit: null, device: '' });
  /* ★★ b103 A VIBESERVER TEF: what the server says that FM-DX never does (VibeTefAdapter) — its reach, whether the
   *  receiver's settings are the owner's here, whether it keeps a DX log. */
  const [tefInfo, setTefInfo] = useState<VibeTefInfo | null>(null);
  const tefLocked = !!tefInfo?.settingsLocked;
  useEffect(() => {
    // ★★ A VibeServer TEF announces its reach itself (hwinfo ranges): THAT is the limit — the TEF device's AM and FM,
    //    exactly (utils/fmdxBands.ts rule 1). No fm-dx.org directory, no index page to read.
    if (vt) {
      if (tefInfo?.reach) setLimitInfo({ known: true, limit: tefInfo.reach, device: 'tef' });
      return;
    }
    let live = true;
    (async () => {
      const d = await fmdxDirectoryEntry(baseUrl);
      if (!live) return;
      if (d) {
        const lim = d.bwLimit ? parseBwLimit(d.bwLimit) : null;
        setLimitInfo({ known: !d.bwLimit || !!lim, limit: lim, device: d.tuner || '' });
        return;
      }
      const page = parseFmdxIndex(await fetchFmdxIndexHtml(baseUrl));
      if (live && page) setLimitInfo({ known: true, limit: page.limit, device: page.device });
    })().catch(() => {});
    return () => { live = false; };
  }, [baseUrl, tefInfo?.reach?.lo, tefInfo?.reach?.hi]);   // eslint-disable-line react-hooks/exhaustive-deps
  /** The FM part of the owner's limit (a limit of 0.144–108 is 64–108 on the FM dial, not an 'EXTENDED 0.1' chip). */
  const declared = limitInfo.limit && limitInfo.limit.hi > FMDX_TUNE_LO
    ? { lo: Math.max(limitInfo.limit.lo, FMDX_TUNE_LO), hi: limitInfo.limit.hi } : null;

  // A declaration sets the dial outright — including NARROWING it, which is right:
  // a server limited to 100–108 should show 100–108, not 20 MHz it will refuse.
  // Evidence still wins if it is lower, because a stale declaration must not lock
  // out a frequency the radio has actually been seen to reach.
  /** How far the radio can actually reach — declaration or evidence. NOT what the dial shows. */
  const fmLoFull = declared ? Math.min(declared.lo, evidenceFloor ?? declared.lo)
                            : (evidenceFloor ?? FMDX_DIAL_VIEW_LO);
  const fmHi = declared ? Math.max(declared.hi, FMDX_DIAL_VIEW_HI) : FM_HI;
  /** Is there anything below 87.5 to offer at all? */
  const extendedAvail = fmLoFull < FMDX_DIAL_VIEW_LO;
  // ★★★ "TAP FOR 87.5" DID NOTHING ON A SERVER THAT DECLARES ITS RANGE (shipped in 10.0.1).
  // The tap called resetReach(), which forgets the LEARNED floor — but a DECLARED range comes
  // from the fm-dx directory's bwLimit and is not learned, so fmLo was recomputed straight back
  // to declared.lo and the chip sat there promising something it could not do. Stuart's own
  // screenshot shows it: "EXTENDED · 65.8–108 · TAP FOR 87.5", and 65.8 can only be a declaration.
  // ★★ So the dial's VIEW is now its own state, separate from what the radio can REACH. Collapsing
  // is a display choice; it must not forget evidence and must not clamp tuning — the note above
  // records why tuning is deliberately not clamped at 87.5.
  // ★ And it is a TOGGLE, not a one-way reset: a chip that hides the extension has to offer it
  // back, or the only way to see 65.8 again would be to find the storage key.
  const [dialCollapsed, setDialCollapsed] = useState(false);
  const fmLo = dialCollapsed ? FMDX_DIAL_VIEW_LO : fmLoFull;
  const extended = fmLo < FMDX_DIAL_VIEW_LO;
  /** Clamp to what the RADIO can reach, not to what the dial happens to show —
   *  the dial can only learn to grow if we let the tune out of the band first.
   *  ★ With a declared range we clamp to THAT instead: there is no point letting
   *  the user tune into a region the owner has told us will be dropped. */
  const bandRef = useRef({ lo: FMDX_TUNE_LO, hi: FM_HI });
  bandRef.current = { lo: declared ? fmLoFull : FMDX_TUNE_LO, hi: fmHi };
  /* ★★★ MW / SW (discussion #80): the AM range offered on this server — or null, and then NO band controls at all.
   *  The rule and its evidence are in utils/fmdxBands.ts; the LEARNED half is kept here per server. */
  const AM_KEY = amKeyFor(storeBase);
  const [amLearned, setAmLearned] = useState<HzRange | null>(null);
  const amLearnedRef = useRef<HzRange | null>(null);
  const [liveAm, setLiveAm] = useState(false);
  useEffect(() => {
    AsyncStorage.getItem(AM_KEY).then((raw) => {
      if (destroyed.current || !raw) return;
      const j = JSON.parse(raw);
      const lo = Number(j?.lo), hi = Number(j?.hi);
      if (lo > 0 && hi >= lo && hi < FMDX_AM_TOP) {
        const r = learnAm(learnAm(amLearnedRef.current, lo), hi);
        amLearnedRef.current = r;
        setAmLearned(r);
      }
    }).catch(() => {});
  }, [AM_KEY]);
  /** The server ITSELF reported an AM frequency: proof it tunes there. Remembered, and offered from now on. */
  const noteAm = useCallback((hz: number) => {
    if (!(hz > 0) || hz >= FMDX_AM_TOP) return;
    setLiveAm(true);
    const next = learnAm(amLearnedRef.current, hz);
    if (next === amLearnedRef.current || !next) return;
    amLearnedRef.current = next;
    setAmLearned(next);
    AsyncStorage.setItem(AM_KEY, JSON.stringify({ lo: next.lo, hi: next.hi, at: Date.now() })).catch(() => {});
  }, [AM_KEY]);
  const amReach = useMemo(() => fmdxAmReach({
    limitKnown: limitInfo.known, limit: limitInfo.limit, device: limitInfo.device, learned: amLearned, liveAm,
  }), [limitInfo, amLearned, liveAm]);
  const amRange = amReach?.range ?? null;
  const amRef = useRef<HzRange | null>(null);
  amRef.current = amRange;
  /** Inside what this server can tune — FM, or AM where it is offered. */
  const inReach = useCallback((hz: number) =>
    (hz >= bandRef.current.lo && hz <= bandRef.current.hi)
    || (!!amRef.current && hz >= amRef.current.lo && hz <= amRef.current.hi), []);
  const clampFm = useCallback((hz: number) => clampToReach(hz, bandRef.current, amRef.current), []);
  const EXT_KEY = extKeyFor(storeBase);
  useEffect(() => {
    AsyncStorage.getItem(EXT_KEY).then((raw) => {
      if (destroyed.current || !raw) return;
      const lo = Number(JSON.parse(raw)?.confirmedLo);
      if (Number.isFinite(lo)) {
        const clamped = Math.min(FMDX_DIAL_VIEW_LO, Math.max(FMDX_TUNE_LO, lo));
        confirmedLoRef.current = clamped;
        setConfirmedLo(clamped);
      }
    }).catch(() => {});
  }, [EXT_KEY]);
  /** Record a frequency the server ITSELF reported. Below 87.5 that is proof this
   *  radio tunes there, and the dial stretches to match — once, and remembered. */
  const confirmReach = useCallback((hz: number) => {
    // ★ AM is not "below the FM band" — it is its own dial (noteAm), and must not stretch this one to 64 MHz.
    if (!(hz > 0) || hz < FMDX_AM_TOP || hz >= confirmedLoRef.current) return;
    const lo = Math.max(FMDX_TUNE_LO, hz);
    confirmedLoRef.current = lo;
    setConfirmedLo(lo);
    AsyncStorage.setItem(EXT_KEY, JSON.stringify({ confirmedLo: lo })).catch(() => {});
  }, [EXT_KEY]);
  // ★ resetReach() lived here — "forget what we learned". Gone with the chip that called it:
  //   collapsing the dial does the job the user actually wanted (see 87.5 again) and is
  //   REVERSIBLE, where forgetting threw away evidence the radio had genuinely proven and could
  //   only be re-earned by tuning back down there. Nothing else called it.

  const [dialView, setDialView] = useState({ lo: FMDX_DIAL_VIEW_LO, hi: FMDX_DIAL_VIEW_HI });

  // Keep the tuned frequency inside the dial window. Widening the band means the
  // window can now sit somewhere the radio isn't; slide it (span preserved)
  // rather than snapping the zoom the user chose.
  useEffect(() => {
    if (displayFreq <= 0 || displayFreq < FMDX_AM_TOP) return;   // ★ an AM frequency is on its own dial (amViews)
    setDialView((v) => {
      const inBand = v.lo >= fmLo && v.hi <= fmHi;
      if (inBand && displayFreq >= v.lo && displayFreq <= v.hi) return v;
      const sp = Math.min(fmHi - fmLo, Math.max(1, v.hi - v.lo));
      let lo = displayFreq - sp / 2, hi = lo + sp;
      if (lo < fmLo) { lo = fmLo; hi = lo + sp; }
      if (hi > fmHi) { hi = fmHi; lo = hi - sp; }
      return { lo, hi };
    });
  }, [displayFreq, fmLo, fmHi]);
  const [bottomH, setBottomH] = useState(0);   // measured island height (the deck alone; its lift is deckBottom) → padding + VTS position
  const [vtsH, setVtsH] = useState(0);         // the VTS strip's own height (VTSBar onHeight)
  // ★★ THE SCROLL AREA'S OWN SIZE — the window, not the device (fmdxLayout.ts). It is the ScrollView's frame
  // (flex: 1), which does not depend on its content, so the growth below cannot feed back into it.
  const [scrollBox, setScrollBox] = useState({ w: 0, h: 0 });
  const scrollRef = useRef<ScrollView>(null);
  /* ★★ 12-10 THE SERVERS CHIP sits BELOW THE DIAL (Stuart: it must never clip or cover the dial, its names or pointers) — at
   *  the dial's foot in the scroll's own coordinates, riding the scroll (native driver: no re-render per frame). */
  const scrollY = useRef(new Animated.Value(0)).current;
  const [scrollTop, setScrollTop] = useState(0);
  const [rdsOut, setRdsOut] = useState(false);   // ★★ 12-11 the RDS side card on a short, wide window: tucked by default
  const [dialBottom, setDialBottom] = useState(0);
  const chipTuck = useServersChipAutoTuck();
  const stationCardY = useRef(0);   // ★ the station card's y in the scroll content, so the tour can bring it into view
  const [forcedMono, setForcedMono] = useState(false);
  // ★★ 12-14 the Stereo switch follows the SERVER's mono (FM-DX stForced — another listener may have set it; it holds for all)
  const srvMono = st?.monoForced;
  useEffect(() => { if (typeof srvMono === 'boolean') setForcedMono(srvMono); }, [srvMono]);
  const [demodOpen, setDemodOpen] = useState(false);
  const [stepOpen, setStepOpen] = useState(false);

  // ★★ THE SAME CONTROLS AS THE REST OF THE APP. FM-DX hardcoded the drums, so a user who had
  // chosen the tuner keys got drums back on this one backend — Stuart: "controls being the
  // same as the rest". Read from the same two keys SDRScreen persists, so the choice follows
  // the user rather than the screen they happen to be on.
  const [vfoKeys, setVfoKeys]   = useState(false);
  const [zoomKeys, setZoomKeys] = useState(false);
  useEffect(() => {
    AsyncStorage.getItem('lsv_vfo_keys').then((v: string | null) => { if (v === '1') setVfoKeys(true); }).catch(() => {});
    AsyncStorage.getItem('lsv_zoom_keys').then((v: string | null) => { if (v === '1') setZoomKeys(true); }).catch(() => {});
  }, []);
  /** Drums ↔ keys, from the MENU (the cog — TefLookSheet's TUNE WITH row; the header's button until 12-12). This screen has
   *  no MenuSheet, so without this the setting is readable here and not changeable.
   *
   *  ★ It moves BOTH controls together, where SDRScreen's menu keeps them
   *  independent ("VFO keys + zoom drum" is a real combination). One
   *  button cannot express two settings, and on a screen whose "zoom" is just the
   *  dial's span, moving them as a pair is what the button plainly says it does.
   *  The mixed combination is still reachable from the SDR screen's menu. */
  const toggleKeys = useCallback(() => {
    const on = !vfoKeys;
    setVfoKeys(on);
    setZoomKeys(on);
    AsyncStorage.setItem('lsv_vfo_keys',  on ? '1' : '0').catch(() => {});
    AsyncStorage.setItem('lsv_zoom_keys', on ? '1' : '0').catch(() => {});
  }, [vfoKeys]);   // S — reuses StepPicker, so it is
                                                     // navigable by keyboard for free
  const [isRecording, setIsRecording] = useState(false);
  const [recSeconds, setRecSeconds] = useState(0);
  const recTimerRef = useRef<ReturnType<typeof setInterval> | null>(null);
  const [recordingsOpen, setRecordingsOpen] = useState(false);
  const [audioSheetOpen, setAudioSheetOpen] = useState(false);
  // iOS: defer the native share sheet to the AudioSheet's onDismiss (see SDRScreen).
  const pendingRecShare = useRef<string | null>(null);
  const [serverInfo, setServerInfo] = useState<FmdxServerInfo | null>(null);
  const serverInfoRef = useRef<FmdxServerInfo | null>(null);   // for the watch payload (static per server)
  const [showNotice, setShowNotice] = useState(false);   // first-connect shared-tuner notice

  // ── MW / SW (GitHub discussion #80, Stuart 12-06) ─────────────────────────────
  // ★★ The band is wherever the radio IS (the server switches FM ↔ AM itself below 30 MHz); the dial can be turned to
  //    another band to LOOK (viewBand) without moving the shared tuner — only a tap on it, a bookmark or a typed
  //    frequency tunes. Every band keeps its own step: FM's ladder, MW 9 or 10 kHz by the receiver's ITU region (its
  //    /static_data longitude), SW 5 kHz — the steps the webserver's own client uses (web/js/api.js).
  const curBand: FmdxBand = fmdxBandOf(displayFreq);
  const curBandRef = useRef(curBand);
  curBandRef.current = curBand;
  const region = deriveItuRegion(serverInfo?.lon);
  const regionRef = useRef(region);
  regionRef.current = region;
  // ★ b103 a VibeServer TEF lands on 10 kHz and up on FM (tefVibe.tefFmSteps) — no 1 kHz key that tunes nowhere.
  const bandSteps = curBand === 'fm' ? (vt ? tefFmSteps(FM_STEPS) : FM_STEPS) : amSteps(curBand);
  const bandStepRef = useRef<Partial<Record<FmdxBand, number>>>({});
  /** The STEP choice, remembered for the band it was made on. */
  const chooseStep = useCallback((sHz: number) => { bandStepRef.current[curBandRef.current] = sHz; setStep(sHz); }, []);
  useEffect(() => {
    setStep(bandStepRef.current[curBand] ?? (curBand === 'fm' ? 100_000 : amDefaultStep(curBand, region)));
  }, [curBand, region]);
  const mwRange = useMemo(() => amBandRange('mw', amRange), [amRange]);
  const swRange = useMemo(() => amBandRange('sw', amRange), [amRange]);
  const bandRangeOf = (b: 'mw' | 'sw') => (b === 'mw' ? mwRange : swRange);
  const [viewBand, setViewBand] = useState<FmdxBand>('fm');
  const viewBandRef = useRef(viewBand);
  viewBandRef.current = viewBand;
  useEffect(() => { setViewBand(curBand); }, [curBand]);
  // A band that stops being offered (a limit arrived) is not left on show.
  useEffect(() => {
    if ((viewBand === 'mw' && !mwRange) || (viewBand === 'sw' && !swRange)) setViewBand('fm');
  }, [viewBand, !!mwRange, !!swRange]);   // eslint-disable-line react-hooks/exhaustive-deps
  /** Each AM dial's own zoom window. */
  const [amViews, setAmViews] = useState<Partial<Record<'mw' | 'sw', HzRange>>>({});
  useEffect(() => {
    if (curBand === 'fm' || !(displayFreq > 0)) return;
    const r = curBand === 'mw' ? mwRange : swRange;
    if (!r) return;
    setAmViews((m) => {
      // ★ First sight of SW: a 2 MHz window round the radio, not 25 MHz of schedule.
      const v = m[curBand] ?? (curBand === 'sw' ? slideInto({ lo: r.lo, hi: r.lo + 2_000_000 }, displayFreq, r) : r);
      const next = slideInto(v, displayFreq, r);
      return m[curBand] === next ? m : { ...m, [curBand]: next };
    });
  }, [displayFreq, curBand, mwRange?.lo, mwRange?.hi, swRange?.lo, swRange?.hi]);   // eslint-disable-line react-hooks/exhaustive-deps

  // ── Bookmarks + EiBi (discussion #80: "with SW/MW bookmarks and EiBi … in the dial view as there won't be any RDS
  //    stations to learn") ───────────────────────────────────────────────────────
  // ★ YOUR bookmarks, the app's one store, on this device — "this server" or "all servers" exactly as everywhere else.
  //   Nothing is saved ON the FM-DX server (it has no bookmarks), so the card is given no server-save handler.
  const pb = usePersonalBookmarks(baseUrl);
  // ★ EiBi ONLY IF IT IS ALREADY ON THE DEVICE (loadActiveEibiCached never downloads), and only where AM is offered.
  const [eibiAll, setEibiAll] = useState<ServerBookmark[]>([]);
  const [eibiOn, setEibiOn] = useState(true);
  useEffect(() => {
    AsyncStorage.getItem('lsv_eibi_enabled').then((v) => { if (v === '0') setEibiOn(false); }).catch(() => {});
  }, []);
  const onEibiToggle = useCallback((on: boolean) => {
    setEibiOn(on);
    AsyncStorage.setItem('lsv_eibi_enabled', on ? '1' : '0').catch(() => {});
  }, []);
  const amOffered = !!amRange;
  useEffect(() => {
    if (!amOffered) { setEibiAll([]); return; }
    let live = true;
    const load = () => { loadActiveEibiCached().then((b) => { if (live) setEibiAll(b); }).catch(() => {}); };
    load();
    const iv = setInterval(load, 10 * 60_000);   // the schedule rolls on
    return () => { live = false; clearInterval(iv); };
  }, [amOffered]);
  const eibiInReach = useMemo(() => (amRange
    ? eibiAll.filter((b) => b.frequency >= amRange.lo && b.frequency <= amRange.hi) : []), [eibiAll, amRange]);
  /** Yours that this server can tune — a bookmark it cannot reach would be a row that does nothing. */
  const myBookmarks = useMemo(() => pb.visible.filter((b) => inReach(b.frequency)),
    [pb.visible, inReach, amRange, fmLoFull, fmHi]);   // eslint-disable-line react-hooks/exhaustive-deps
  /** What the dial WRITES: on FM the RDS names it has learned, plus your bookmarks where it has none; on MW / SW (no RDS)
   *  your bookmarks, then EiBi's stations on air now — one name a channel, yours first. */
  const dialList = useMemo<DialStation[]>(() => {
    if (viewBand === 'fm') {
      const extra = myBookmarks
        .filter((b) => b.frequency >= FMDX_AM_TOP && !dialShown.some((d) => Math.abs(d.freqHz - b.frequency) < 50_000))
        .map((b) => ({ freqHz: b.frequency, name: b.name, src: 'user' as const }));
      return extra.length ? [...dialShown, ...extra] : dialShown;
    }
    const r = bandRangeOf(viewBand);
    if (!r) return [];
    const seen = new Set<number>();
    const out: DialStation[] = [];
    const push = (hz: number, name: string, src: 'user' | 'eibi') => {
      const k = Math.round(hz / 1000);
      if (hz < r.lo || hz > r.hi || !name || seen.has(k)) return;
      seen.add(k);
      out.push({ freqHz: hz, name, src });
    };
    for (const b of myBookmarks) push(b.frequency, b.name, 'user');
    if (eibiOn) for (const b of eibiInReach) push(b.frequency, b.name, 'eibi');
    return out;
  }, [viewBand, dialShown, myBookmarks, eibiOn, eibiInReach, mwRange?.lo, mwRange?.hi, swRange?.lo, swRange?.hi]);   // eslint-disable-line react-hooks/exhaustive-deps
  /** The RDS names this dial has learned, as the card's "ON THIS SERVER" list (tagged HEARD). */
  const heardBookmarks = useMemo<ServerBookmark[]>(() => dialMerged.map((d) => ({
    name: psDisplay(d.name) || d.name, frequency: d.freqHz, mode: 'wfm', source: 'server' as const, manual: false,
  })), [dialMerged]);
  /** The card's SEARCH: yours, what this dial has heard, and EiBi on MW / SW when it is on the device. */
  const searchList = useMemo<ServerBookmark[]>(() => {
    const mine: ServerBookmark[] = myBookmarks.map((b) => ({
      name: b.name, frequency: b.frequency, mode: b.mode, group: b.group ?? undefined,
      comment: b.comment ?? undefined, source: 'user' as const,
    }));
    const seen = new Set(mine.map((b) => `${b.name}|${b.frequency}`));
    return [
      ...mine,
      ...heardBookmarks.filter((b) => !seen.has(`${b.name}|${b.frequency}`)),
      ...(eibiOn ? eibiInReach : []).filter((b) => !seen.has(`${b.name}|${b.frequency}`)),
    ];
  }, [myBookmarks, heardBookmarks, eibiOn, eibiInReach]);
  const curMode = curBand === 'fm' ? 'wfm' : 'am';

  // Meter bus — carries the signal fill AND the 3-bar server-connection link
  // quality (derived from /text frame arrival, since FM-DX has no FFT frames).
  const meterBus = useMemo(() => createMeterBus(), []);
  const lastFrameAt = useRef(Date.now());
  const lastSigNorm = useRef(0);
  /** The last dBf reading — the LED / analogue meters and the mode box read `dbfs` off the bus, so the
   *  1 s link watchdog must restate it, not zero it (it used to drop the needle to 0 dBf every second). */
  const lastSig = useRef(0);
  /** ★★ 12-14 a VibeServer TEF's deck frame (S-units + Adaptive NR's SNR — the web's): the bar map, the SNR and whether
   *  there is a reading at all (link down → blank), restated by the watchdog like lastSig. FM-DX: null (dBf, as before). */
  const lastTefMeter = useRef<{ map: 'level'; snr: number; known: boolean } | null>(null);
  const dragFreqRef = useRef<number | null>(null);
  const commitTimer = useRef<ReturnType<typeof setTimeout> | null>(null);
  const vfoPendingHz = useRef(0);
  const vfoVel = useRef({ t: 0, v: 0 });   // EMA thumb speed, px/s
  /* ★★ 12-12 FINE ON THE DRUM = a DOUBLE TAP (as the waterfall screen's) — the screen's one FINE state (fineRun below). */
  const drumFine = useRef(new DrumFine());
  /* ★★ 12-12 THE FINE KEY (Stuart: "the Fine button is missing in the app … between the tune buttons") — the waterfall
   *  screen's and the web's (main.ts fineArm, #mFineKey): under the glyph between the ‹ › tune keys, it makes them (and
   *  < > on a keyboard) step the FINE step for FINE_KEY_MS after the last fine press; tap again to end it. ★★ 12-12 ONE
   *  state with the drum's double tap (utils/fineBySpeed FineLatch). */
  const { on: fineOn, untilRef: fineUntilRef, run: fineRun } = useFineLatch();
  // After we command a tune, the server keeps streaming the OLD freq for a beat
  // before it retunes. Hold our target and ignore mismatching frames until it
  // converges (or a grace timeout — a locked/spectator server never will), so
  // the display doesn't bounce back to the old frequency.
  const targetFreqRef = useRef<number | null>(null);
  const convergeTimer = useRef<ReturnType<typeof setTimeout> | null>(null);
  /** One-line explanation of a refused tune, shown under the dial until the next one. */
  const [bandNote, setBandNote] = useState<string | null>(null);
  const armTarget = useCallback((f: number) => {
    setBandNote(null);
    targetFreqRef.current = f;
    if (convergeTimer.current) clearTimeout(convergeTimer.current);
    convergeTimer.current = setTimeout(() => {
      const missed = targetFreqRef.current;
      targetFreqRef.current = null;
      // Never converged, and the display is about to snap back to where the radio
      // really is. Out of band that means the owner's tuning limit dropped the
      // command in silence — worth saying, because a snap-back with no explanation
      // reads as a bug. In band it means nothing reliable (a locked or spectator
      // server refuses everything), so we say nothing. Either way the DIAL does
      // not move: it grows on confirmation only.
      if (missed == null || missed >= FMDX_DIAL_VIEW_LO) return;
      // ★ AM: the firmware or the aerial may simply not go there — no blame on the owner we cannot back up.
      setBandNote(missed < FMDX_AM_TOP
        ? `This server did not tune to ${fmtFmdxFreq(missed)}`
        : `This server refused ${(missed / 1e6).toFixed(1)} MHz — its owner limits tuning`);
    }, 3000);
  }, []);

  // Chat
  const [chatOpen, setChatOpen] = useState(false);
  const [chatUnread, setChatUnread] = useState(false);
  const [chatMessages, setChatMessages] = useState<ChatMessage[]>([]);
  const [myCallsign, setMyCallsign] = useState<string | null>(null);
  const myCallsignRef = useRef<string | null>(null);
  const chatOpenRef = useRef(false);
  const msgId = useRef(0);
  const lastNpTitle = useRef('');   // dedupe lock-screen now-playing pushes
  useEffect(() => { myCallsignRef.current = myCallsign; }, [myCallsign]);
  useEffect(() => { chatOpenRef.current = chatOpen; }, [chatOpen]);
  /** ★★★ HIDE THIS USER (2026-10-05, src/services/chatHide.ts) — for this FM-DX connection only. */
  const { hidden: chatHidden, hiddenRef: chatHiddenRef, hide: hideChatUser, showAll: showChatHidden } =
    useHiddenChatUsers(baseUrl);

  const CALLSIGN_KEY = `lsv_chat_callsign:${baseUrl}`;
  const dismissNotice = useCallback(() => { setShowNotice(false); fmdxNoticeShownThisSession = true; }, []);

  // ── Connect / teardown ──────────────────────────────────────────────────────
  useEffect(() => {
    destroyed.current = false;
    AsyncStorage.getItem(CALLSIGN_KEY).then((cs) => { if (!destroyed.current && cs) setMyCallsign(cs); });
    // The shared-tuner notice must be SEEN, not merely fired.
    //
    // The watch can boot this screen HEADLESSLY (phone asleep in a pocket), and the
    // notice was shown on mount and immediately marked as shown-this-session — so it
    // was used up with nobody looking, and the user never got the one warning that
    // says "retuning this server moves the frequency for everyone else on it". A
    // notice nobody sees is worse than no notice, because we then believe they've had
    // it. Wait until the app is actually IN FRONT OF THEM.
    let noticeSub: { remove(): void } | null = null;
    if (!fmdxNoticeShownThisSession) {
      if (AppState.currentState === 'active') {
        fmdxNoticeShownThisSession = true;
        setShowNotice(true);
      } else {
        noticeSub = AppState.addEventListener('change', (st) => {
          if (st !== 'active' || fmdxNoticeShownThisSession || destroyed.current) return;
          fmdxNoticeShownThisSession = true;
          setShowNotice(true);
          noticeSub?.remove();
          noticeSub = null;
        });
      }
    }
    AsyncStorage.getItem(DIAL_KEY).then((raw) => {
      if (destroyed.current || !raw) return;
      try {
        // ★ MIGRATION FIRST, THEN EXPIRY. Entries written before `lastHeard`
        // existed have none, and a naive expiry pass would read that as
        // "unheard since 1970" and wipe a dial someone spent hours filling.
        const arr = pruneDial(stampUndatedDial(JSON.parse(raw)));
        dialMapRef.current = new Map(arr.map((s) => [s.freqHz, s]));
        setDialStations(arr);
      } catch {}
    });

    const uuid = sessionUuid;
    /* ★★ GitHub #52: a first connection over https that failed may have failed on the certificate (a server with its
     *  own self-signed pair). Asked ONCE per attempt; trusted → connect again; declined → say so; not a certificate
     *  problem → the error exactly as before. */
    let everConnected = false, tlsAsked = false;
    const failed = (m: string) => {
      if (destroyed.current) return;
      if (everConnected || tlsAsked || !tlsTarget(baseUrl)) { setError(m); return; }
      tlsAsked = true;
      checkTlsAfterFailure(baseUrl).then((o) => {
        if (destroyed.current) return;
        if (o === 'trusted') setTlsEpoch((n) => n + 1);
        else setError(o === 'none' ? m : "This server's certificate is not trusted on this device");
      }).catch(() => setError(m));
    };
    // ★★ V12: coming back to an FM-DX server the pairing kept playing — adopt its adapter (sockets and native audio as
    //    they are); its reports come here from now on (FmdxAdapter.rebindCallbacks re-announces the connection).
    const parked = takeParked(dualIdRef.current);
    const cbs: Parameters<typeof createBackend>[3] = {
      onSpectrum: () => {},
      onStatus:   () => {},
      onError:    (m) => failed(m),
      // ★★ 12-10 a VibeServer TEF: the SERVER box (the web's #srvHealth + #rxTimeLeft) — FM-DX sends neither
      onHealth: (h) => {
        if (destroyed.current) return;
        const lv = (n: number) => (Math.max(0, Math.min(3, Math.round(n) || 0)) as HealthLevel);
        const ps = (n: number | undefined) => (typeof n === 'number' && Number.isFinite(n) ? Math.max(0, Math.min(3, n)) : undefined);
        setHealth({
          cpu: lv(h.cpu), ram: lv(h.ram), cpuPos: ps(h.cpuPos), ramPos: ps(h.ramPos),
          temp: { kind: h.temp.kind, level: lv(h.temp.level), pos: ps(h.temp.pos) },
          bat: h.bat.present ? { present: true, pct: h.bat.pct, charging: h.bat.charging, level: lv(h.bat.level ?? 0) } : { present: false },
          behind: h.behind, usb: lv(h.usb ?? 0), notes: h.notes,
        });
      },
      onSessionWarning: (secs: number) => {
        if (destroyed.current) return;
        setSessionEndsAt(secs < 0 ? null : Date.now() + secs * 1000);
      },
      onConnect:  () => { if (!destroyed.current) { everConnected = true; setConnected(true); setError(null); } },
      onDisconnect: () => { if (!destroyed.current) setConnected(false); },
      onServerLost: () => failed('Server stopped responding'),
      onFmdxInfo: (info) => {
        if (destroyed.current) return;
        setServerInfo(info);
        serverInfoRef.current = info;
        rxNameRef.current = info.tunerName ?? '';
      },
      onFmdxState: (s) => {
        if (destroyed.current) return;
        // Commit to React state at ~5 Hz (trailing) — NOT per frame. The dial +
        // panels don't need 20–30 Hz; the live meter is imperative (below).
        latestStRef.current = s;
        if (!stThrottleRef.current) {
          stThrottleRef.current = setTimeout(() => {
            stThrottleRef.current = null;
            if (!destroyed.current && latestStRef.current) setSt(latestStRef.current);
          }, 200);
        }
        // Data flowing → link good; feed the signal fill too.
        lastFrameAt.current = Date.now();
        /* ★★ 12-14 A VIBESERVER TEF READS AS THE WEB'S DOES (main.ts icomSignal, TEF branch): S-units on the IARU scale
         *  (VHF S9 on FM, HF on AM — utils/tefVibe.ts tefDeckMeter), SNR = the server's Adaptive-NR estimate (nrSnr), and a
         *  BLANK meter while the receiver's link is down or there is no level yet. The dBf reading stays FM-DX's: that unit
         *  came with this screen from FM-DX (v7), where it is the server's own; the web never showed dBf for a TEF. */
        const tm = s.tef ? tefDeckMeter(s.sig, s.freqHz >= FMDX_AM_TOP, s.tef.link, s.tef.nrSnr) : null;
        const sn = tm ? (tm.known ? barPos('level', tm.hfDb) : 0) : Math.min(1, Math.max(0, s.sig / 70));
        lastSigNorm.current = sn;
        lastSig.current = tm ? (tm.known ? tm.hfDb : 0) : s.sig;
        lastTefMeter.current = tm ? { map: 'level', snr: Number.isFinite(tm.snr) ? tm.snr : 0, known: tm.known } : null;
        meterBus.emit(tm
          ? { barMap: 'level', level: sn, peak: sn, snr: lastTefMeter.current!.snr, dbfs: lastSig.current, active: tm.known, link: 3 }
          : { barMap: 'dbf', level: sn, peak: sn, snr: 0, dbfs: s.sig, active: true, link: 3 });
        // The wrist gets the same frame. Throttled inside the provider (4/sec) —
        // RDS RadioText changes constantly and WCSession queues rather than drops.
        // `dBf` is FM-DX's own unit; the watch prints whatever string we send, so
        // it can never disagree with us about the signal.
        watchProvider.sendFmdx(watchFmdxPayload(s, sn, rxNameRef.current, serverInfoRef.current?.antennas ?? []));
        if (s.rds && s.ps) learnStation(s.freqHz, s.ps, s.pi);  // pin RDS name (+PI) to the dial
        // Lock-screen card: "STATION · 89.2" (freq beside the RDS name), or just
        // the frequency until RDS locks. Deduped so we don't spam the card.
        // ★ AM (discussion #80): "999 kHz" / "6.070 MHz", never "1.0 MHz".
        const am = s.freqHz < FMDX_AM_TOP;
        const mhz = am ? fmtFmdxFreq(s.freqHz) : (s.freqHz / 1e6).toFixed(1);
        const psName = psDisplay(s.ps);   // ★ a placeholder PS labelled (12-03)
        const npTitle = psName ? `${psName} · ${mhz}` : am ? mhz : `${mhz} MHz`;
        if (npTitle !== lastNpTitle.current) {
          lastNpTitle.current = npTitle;
          VibePowerModule?.setNowPlaying?.(npTitle, instanceName ?? 'FM-DX');
        }
        // ★ THE ONE PLACE THE DIAL IS ALLOWED TO GROW. s.freqHz is where the radio
        // actually is — a frequency it has been seen to reach, whether we asked for
        // it (a confirmed tune) or found it parked there (the 84 MHz server that
        // started this). An out-of-range command never gets this far: the server
        // drops it and keeps reporting the old frequency.
        confirmReach(s.freqHz);
        noteAm(s.freqHz);   // ★★ seen on MW / SW → offered from now on (utils/fmdxBands.ts rule 2)
        if (dragFreqRef.current != null) return;          // dragging — drum owns the display
        const target = targetFreqRef.current;
        if (target != null) {
          if (s.freqHz === target) {                       // server caught up
            targetFreqRef.current = null;
            if (convergeTimer.current) clearTimeout(convergeTimer.current);
            setDisplayFreq(s.freqHz);
          }
          // else: still the stale old freq — hold the target, don't bounce
        } else {
          setDisplayFreq(s.freqHz);                        // idle — server drives
        }
      },
      onChatMessage: (name, text) => {
        if (destroyed.current) return;
        const own = name === myCallsignRef.current;
        setChatMessages((prev) => [...prev.slice(-99), {
          id: `m${msgId.current++}`, type: own ? 'own' : 'other', user: name, text, ts: zulu(),
        }]);
        // ★ A hidden sender's line is kept (Show brings it back) but must not light the unread pulse.
        if (!chatOpenRef.current && !own && !chatHiddenRef.current.has(name)) setChatUnread(true);
      },
    };
    // ★★ b103 a VibeServer TEF: the VibeServer connection to its radio, reporting in FM-DX's shape (VibeTefAdapter).
    const backend = parked ?? (vt
      ? new VibeTefAdapter(vt.radioBase, uuid, cbs, (i) => { if (!destroyed.current) setTefInfo(i); }, vt.authSuffix ?? '', vt.password)
      : createBackend('fmdx', baseUrl, uuid, cbs));
    backendRef.current = backend;
    noteBackend(dualIdRef.current, backend);
    // ★ The main player is FM-DX's from here on — say whose, so a screen that goes away later cannot stop it.
    if (dualIdRef.current) claimNative(dualIdRef.current);
    if (parked) parked.rebindCallbacks?.(cbs);
    else backend.connect().catch((e) => failed(String(e?.message ?? e)));
    // FM-DX lock-screen card: neutral FM artwork + server name (the native side
    // also disables skip + owns reconnect for the shared tuner).
    VibePowerModule?.setInstanceName?.(instanceName ?? 'FM-DX');
    // ★★ 12-12 a VibeServer-hosted TEF carries the VIBESERVER mark (Stuart: the card showed FM-DX's) — FM-DX only for FM-DX
    (VibePowerModule as any)?.setArtwork?.(vt ? 'vibeserver' : 'fmdx');

    return () => {
      destroyed.current = true;
      noticeSub?.remove();
      if (commitTimer.current) clearTimeout(commitTimer.current);
      if (convergeTimer.current) clearTimeout(convergeTimer.current);
      if (dialFlushTimer.current) clearTimeout(dialFlushTimer.current);
      if (stThrottleRef.current) clearTimeout(stThrottleRef.current);
      // ★★ V12: going to the background in a pairing — the pairing keeps the adapter (and the audio) playing.
      if (!parkBackend(dualIdRef.current, backendRef.current)) {
        if (dualIdRef.current) releaseNative(dualIdRef.current);
        backendRef.current?.destroy();
      }
      backendRef.current = null;
    };
  }, [baseUrl, tlsEpoch]);

  // ── Connection-link watchdog: degrade the 3-bar meter when /text frames go
  //    stale (green → yellow → red → down), independent of a single frame. ──
  useEffect(() => {
    const id = setInterval(() => {
      if (pausedRef.current) {   // paused for power saving — meter flat, SNR frozen
        meterBus.emit({ barMap: 'dbf', level: 0, peak: 0, snr: 0, dbfs: 0, active: false, link: 0 });
        return;
      }
      const gap = Date.now() - lastFrameAt.current;
      const link: 0 | 1 | 2 | 3 = gap < 2000 ? 3 : gap < 4000 ? 2 : gap < 8000 ? 1 : 0;
      const sn = link > 0 ? lastSigNorm.current : 0;
      const tm = lastTefMeter.current;   // ★★ 12-14 a VibeServer TEF: its own map / SNR, blank with no reading
      meterBus.emit(tm
        ? { barMap: tm.map, level: sn, peak: sn, snr: link > 0 ? tm.snr : 0, dbfs: link > 0 ? lastSig.current : 0, active: link > 0 && tm.known, link }
        : { barMap: 'dbf', level: sn, peak: sn, snr: 0, dbfs: link > 0 ? lastSig.current : 0, active: link > 0, link });
    }, 1000);
    return () => clearInterval(id);
  }, [meterBus]);

  // ── Power-saving pause (lock-screen pause / AirPods out / Bluetooth off) ──────
  //    Native emits VibeMuted + stops the /audio stream; we drop the /text + /chat
  //    control sockets too so the whole FM-DX session disconnects (no background
  //    battery drain, SNR freezes) — a true disconnect like UberSDR, not a mute.
  //    ▶ (VibeMuted false) reopens everything.
  useEffect(() => {
    const emitter = new NativeEventEmitter(NativeModules.VibePowerModule);
    const sub = emitter.addListener('VibeMuted', (e: { muted: boolean }) => {
      pausedRef.current = !!e.muted;
      setPaused(!!e.muted);
      const b = backendRef.current as any;
      if (e.muted) {
        b?.pauseForPower?.();
        meterBus.emit({ barMap: 'dbf', level: 0, peak: 0, snr: 0, dbfs: 0, active: false, link: 0 });
      } else {
        b?.resumeFromPower?.();
      }
    });
    // The iPhone's SYSTEM volume — mirrored to the wrist so its meter shows the truth
    // rather than a knob of its own. See VibePowerModule's volume section.
    const subVol = emitter.addListener('VibeVolume', (e: { volume: number }) => {
      sysVolRef.current = e.volume;
      watchProvider.setVolume(e.volume);
    });
    (NativeModules.VibePowerModule as { getSystemVolume?: () => Promise<number> })
      ?.getSystemVolume?.()
      .then((v) => { sysVolRef.current = v; watchProvider.setVolume(v); })
      .catch(() => {});
    return () => { sub.remove(); subVol.remove(); };
  }, [meterBus]);

  // ── Station logo (radio-browser, EXACT-name match only so we never show the
  //    wrong station's logo). Use the transmitter's full station name — far
  //    better than the truncated RDS PS. Monogram when there's no confident hit. ──
  const logoName = st?.tx?.tx?.trim() || psAsName(st?.ps);   // ★ never a logo search for "* RDS *" (12-03)
  const logoIso = countryOf(st);
  /* ★★★ 12-11 A VIBESERVER TEF ASKS THE SERVER FIRST, as the web page does (Stuart: "the logo is not the RadioDNS one
   *  either although RadioDNS is working" — Heart 96.6 drew radio-browser's red-heart icon beside the web's own SPI
   *  square). The page's order (main.ts: /vibeserver/stationlogo, then the name ladder): the server works the ECC out
   *  itself ("00" = you work it out), which the app's own RadioDNS lookup could not with no country, so it fell to the
   *  name search. Same rule as the page's 12-09 one too: on a TEF, a logo only for a SURE PI (no '?') and only that
   *  PI's — a weak non-RDS station never wears the last station's logo. FM-DX: as before (it has no such route). */
  const vtPi = vt ? (st?.piSure && st?.pi && st.pi !== '0000' ? st.pi : '') : null;
  useEffect(() => {
    const key = `${logoName}|${logoIso}|${vtPi ?? ''}`;
    if (vt && !vtPi) { lastLogoName.current = key; setLogo(null); return; }
    if ((!logoName && !vtPi) || key === lastLogoName.current) return;
    lastLogoName.current = key;
    setLogo(null);
    const hz = Math.round(st?.freqHz || 0);
    const door = vt ? vt.radioBase.replace(/\/+$/, '') : '';
    const askServer = vt && vtPi && hz > 0 ? async (): Promise<string | null> => {
      try {
        const r = await fetch(withReadAuth(`${door}/vibeserver/stationlogo?pi=${vtPi}&ecc=00&freq=${hz}`, vt.authSuffix ?? ''), { cache: 'no-store' } as any);
        if (!r.ok) return null;
        const u = String((await r.json())?.logo ?? '');
        return u.startsWith('https://') ? u : null;
      } catch { return null; }
    } : undefined;
    // ★ Frequency too — RadioDNS keys on the BEARER (PI + ECC + frequency), and the FM-DX tuner
    //   has it to hand. Same identity-first lookup the local-hardware screen uses.
    resolveStationLogo({
      pi: vt ? vtPi || undefined : st?.pi, name: logoName, iso: logoIso || undefined, freqHz: st?.freqHz || undefined, server: askServer,
    }).then((url) => {
      if (!destroyed.current && lastLogoName.current === key) setLogo(url);
    // ★ An UNHANDLED REJECTION here is a crash risk in RN, not a missing picture. The resolver
    //   catches internally today, so this guards the next edit to it rather than a live fault.
    }).catch(() => {});
  }, [logoName, logoIso, st?.freqHz, vtPi]);   // eslint-disable-line react-hooks/exhaustive-deps

  // Inlay the resolved station logo on the lock-screen artwork.
  useEffect(() => { (VibePowerModule as any)?.setStationLogo?.(logo ?? ''); }, [logo]);

  // …and send the SAME image to the watch, as bytes. The phone has already resolved
  // it to a local file, so the wrist shows exactly what the phone shows rather than
  // fetching a URL it has no network path to. Empty = no logo, and the watch then
  // falls back to the app icon (glass over nothing reads as a broken grey box).
  useEffect(() => {
    let cancelled = false;
    if (!logo) { watchProvider.sendLogo(''); return; }
    FileSystem.readAsStringAsync(logo, { encoding: FileSystem.EncodingType.Base64 })
      .then((b64) => { if (!cancelled) watchProvider.sendLogo(b64); })
      .catch(() => { if (!cancelled) watchProvider.sendLogo(''); });
    return () => { cancelled = true; };
  }, [logo]);

  // ── Favourite this instance ────────────────────────────────────────────────
  //    The SDR screen offers this from its menu sheet; FM-DX has no menu, so the
  //    heart lives in the SERVERS chip's menu (the header until 12-12) — otherwise a good receiver you found mid-session
  //    can only be favourited by going back and hunting for it in the picker.
  //
  //    serverType MUST be 'fmdx'. FM-DX isn't sniffable by detectServerType, and the
  //    picker trusts the stored type — an untyped favourite would be re-detected and
  //    mis-opened as an UberSDR waterfall (see InstancePickerScreen.connectFav).
  const [isFavourite, setIsFavourite] = useState(false);
  useEffect(() => {
    getFavourites()
      .then((favs) => setIsFavourite(favs.some((f) => f.url === baseUrl)))
      .catch(() => {});
  }, [baseUrl]);

  // ★ 12-10 the SERVERS chip's SET DEFAULT row (the waterfall screen's own toggle)
  const [isDefault, setIsDefault] = useState(false);
  useEffect(() => {
    getDefaultInstance().then((d) => setIsDefault(!!d && d.url === baseUrl)).catch(() => {});
  }, [baseUrl]);
  const onSetDefault = useCallback(() => {
    if (isDefault) {
      clearDefaultInstance().then(() => { setIsDefault(false); appAlert('Default Cleared', 'No default server is set.'); }).catch(() => {});
    } else {
      setDefaultInstance({ name: instanceName ?? baseUrl, url: baseUrl })
        .then(() => { setIsDefault(true); appAlert('Default Set', `${instanceName ?? baseUrl} is now your default server.`); }).catch(() => {});
    }
  }, [baseUrl, instanceName, isDefault, vt]);

  const onToggleFavourite = useCallback(() => {
    getFavourites()
      .then((favs) => toggleFavourite(
        // ★ b103 a VibeServer TEF is favourited as the VibeServer it is (it opens here again from its hwinfo).
        { name: instanceName ?? baseUrl, url: baseUrl, serverType: vt ? 'vibeserver' : 'fmdx' }, favs))
      .then((next) => setIsFavourite(next.some((f) => f.url === baseUrl)))
      .catch(() => {});
  }, [baseUrl, instanceName]);

  // The wrist draws the SAME dial, from the same memory.
  useEffect(() => { watchProvider.sendStations(dialMerged); }, [dialMerged]);
  // ★★ b103 the server's station list: on connect, and when a station it has not listed yet is on air (see serverDial).
  useEffect(() => { if (vt && connected) refreshServerDial(); }, [vt, connected, refreshServerDial]);
  useEffect(() => {
    if (!vt || !st?.ps?.trim() || st.freqHz < FMDX_AM_TOP) return;
    if (serverDial.some((d) => Math.abs(d.freqHz - st.freqHz) <= 5_000)) return;
    if (Date.now() - serverDialAt.current < 120_000) return;
    const t = setTimeout(refreshServerDial, 15_000);   // ★ give the server time to settle the name it just learned
    return () => clearTimeout(t);
  }, [vt, st?.ps, st?.freqHz, serverDial, refreshServerDial]);
  // ★★ b103 the TEF's forced mono is the SERVER's (it may be the owner's choice): the Stereo key shows it.
  const tefMono = vt ? (st as { mono?: boolean } | null)?.mono : undefined;
  useEffect(() => { if (typeof tefMono === 'boolean') setForcedMono(tefMono); }, [tefMono]);
  // ★★ b103 a server refusal (ask before tuning, an owner-only setting) is said, then goes — the connection is fine.
  useEffect(() => {
    if (!vt || !error || !connected) return;
    const t = setTimeout(() => setError(null), 6000);
    return () => clearTimeout(t);
  }, [vt, error, connected]);
  // ★★ b103 the owner changed this radio to something that is not a TEF: back to the receiver screen for it.
  useEffect(() => {
    if (!vt || !tefInfo?.notTef) return;
    navigation.replace('SDR', {
      baseUrl: vt.radioBase, instanceName, viewMode: route.params.viewMode, serverType: 'vibeserver', isLocal: true,
      localHost: vt.host, localPort: vt.port, authSuffix: vt.authSuffix, password: vt.password,
    });
  }, [tefInfo?.notTef]);   // eslint-disable-line react-hooks/exhaustive-deps
  /* ★★ b103 THE SERVER'S GALLERY / MAP / DX LOG KEYS (Stuart 12-06: "buttons somewhere for GALLERY / MAP / DX LOG where
   *  applicable"). Each drawn only where the server has something behind it — AGENTS.md, no dead controls — by the same
   *  tests the receiver screen uses: galleryOffer (anything in the gallery), airSeaOffer (aircraft, ships, sondes, VOR or
   *  a feed — the standalone AIR & SEA map, no radio taken), and hwinfo `dxLog` for the DX log. Asked once per connection,
   *  never polled. They open the app's own gallery overlay, AIR & SEA screen and DX-log overlay. */
  const [galleryAvail, setGalleryAvail] = useState(false);
  const [mapOffer, setMapOffer] = useState<AirSeaOffer | null>(null);
  const [galleryOpen, setGalleryOpen] = useState(false);
  const [dxLogOpen, setDxLogOpen] = useState(false);
  useEffect(() => {
    if (!vt || !connected) return;
    let live = true;
    const door = baseUrl.replace(/\/+$/, '');
    const get = async (path: string): Promise<any | null> => {
      try { const r = await fetch(withReadAuth(`${door}${path}`, vt.authSuffix ?? ''), { cache: 'no-store' } as any); return r.ok ? await r.json() : null; }
      catch { return null; }
    };
    void galleryOffer(get).then((o) => { if (live) setGalleryAvail(!!o?.show); }).catch(() => {});
    if (!IS_TV) void airSeaOffer(get).then((o) => { if (live) setMapOffer(o?.show ? o : null); }).catch(() => {});
    return () => { live = false; };
  }, [vt, connected, baseUrl]);   // eslint-disable-line react-hooks/exhaustive-deps
  /* ★★ b103 THE AERIAL, as the receiver screen shows it for every VibeServer radio: the owner's aerial line (`antenna` —
   *  the door's "↑ …" under the radio) and its ranges / filters notice (AntennaBandNotice, "Outside this antenna's
   *  range"). From the radio's own /vibeserver.json (fetchOccupancy), once per connection — as SDRScreen reads it. */
  const [aerial, setAerial] = useState('');
  const [health, setHealth] = useState<Health | null>(null);
  const [sessionEndsAt, setSessionEndsAt] = useState<number | null>(null);
  const [limitSoft, setLimitSoft] = useState(false);
  const [antBands, setAntBands] = useState<AntennaBands | null>(null);
  useEffect(() => {
    if (!vt || !connected) return;
    let live = true;
    fetchOccupancy(vt.radioBase.replace(/\/+$/, '')).then((o) => {
      if (!live) return;
      setAerial(o?.antenna ?? '');
      setLimitSoft(!!o?.limitSoft);
      const b = parseAntennaBands(o?.antennaRanges, o?.antennaFilters);
      setAntBands(hasAntennaBands(b) ? b : null);
    }).catch(() => {});
    return () => { live = false; };
  }, [vt, connected]);
  const dxLogAvail = !!vt && !!tefInfo?.dxLog;
  /* ★★ 12-08 THE BAND SNAPSHOT under the FM dial (src/utils/tefBand.ts): the server sends it inside the DX Log's dial answer
   *  (GET /vibeserver/dxlog.json?dial=1 → tefBand), so it exists only where the DX Log does. Fetched every five minutes while
   *  this screen is up; the tuned channel's bar follows the live level between fetches. */
  const [tefBand, setTefBand] = useState<TefBand | null>(null);
  /* ★★ 12-10 …and the DX Log's own entries ride the same answer — the dial's (L) / (DX n|age) tags, its catches and its
   *  pointers (the web's tefDxRun: `?local=1&limit=500` — the server's default is DX only, so no (L) would ever show). */
  const [tefDx, setTefDx] = useState<{ entries: TefDxEntry[]; bootstrap: boolean; ends: number; now: number; at: number } | null>(null);
  const dxFetchRef = useRef<{ last: number; load: (() => void) | null }>({ last: 0, load: null });
  useEffect(() => {
    setTefBand(null); setTefDx(null);
    if (!vt || !dxLogAvail) return;
    let dead = false;
    const door = vt.radioBase.replace(/\/+$/, '');
    const load = async () => {
      dxFetchRef.current.last = Date.now();
      try {
        const r = await fetch(withReadAuth(`${door}/vibeserver/dxlog.json?local=1&limit=500`, vt.authSuffix ?? ''), { cache: 'no-store' } as any);
        if (dead || !r.ok) return;
        const j = await r.json() as { entries?: TefDxEntry[]; bootstrap?: boolean; bootstrapEnds?: number; now?: number };
        if (dead) return;
        const at = Date.now();
        setTefBand(parseTefBand(j, at));
        setTefDx({ entries: Array.isArray(j.entries) ? j.entries.slice(0, 500) : [], bootstrap: !!j.bootstrap,
                   ends: Number(j.bootstrapEnds) || 0, now: Number(j.now) || 0, at });
      } catch { /* offline — the next round */ }
    };
    dxFetchRef.current.load = () => { void load(); };
    void load();
    const t = setInterval(() => { void load(); }, TEF_BAND_FETCH_MS);
    return () => { dead = true; clearInterval(t); dxFetchRef.current.load = null; };
  }, [vt, dxLogAvail]);   // eslint-disable-line react-hooks/exhaustive-deps
  /* ★ 12-08 (web tefLearnSeen) the server files a listener's catch after ~20 s of a held PI: ask again ~30 s after settling on a
   *  station with a PI, so its tag appears then — never more than once a minute (the 11-24 Workers storm). */
  useEffect(() => {
    if (!vt || !dxLogAvail || !st?.pi) return;
    const t = setTimeout(() => {
      const f = dxFetchRef.current;
      if (f.load && Date.now() - f.last >= 60_000) f.load();
    }, 30_000);
    return () => clearTimeout(t);
  }, [vt, dxLogAvail, st?.pi, Math.round((st?.freqHz ?? 0) / 1e4)]);   // eslint-disable-line react-hooks/exhaustive-deps
  /* ★★ 12-10 THE LISTENER'S LOOK (Stuart 12-08: TEF looks are the listener's choice) — the web's DISPLAY rows, on this device.
   *  The 12-08 bar colour key is read once into it. */
  const [look, setLook] = useState<TefLook>(TEF_LOOK_DEFAULT);
  useEffect(() => {
    AsyncStorage.multiGet([TEF_LOOK_KEY, TEF_LOOK_LEGACY_BAR_KEY])
      .then(([[, j], [, bar]]) => { if (!destroyed.current) setLook(parseTefLook(j, bar)); }).catch(() => {});
  }, []);
  const onLook = useCallback((l: TefLook) => { setLook(l); AsyncStorage.setItem(TEF_LOOK_KEY, serialiseTefLook(l)).catch(() => {}); }, []);
  const onDxShow = useCallback((v: TefDxShow) => setLook((l) => {
    const n = { ...l, dxShow: v }; AsyncStorage.setItem(TEF_LOOK_KEY, serialiseTefLook(n)).catch(() => {}); return n;
  }), []);
  const [lookOpen, setLookOpen] = useState(false);
  /** the waterfall's palette (the bars' 'pal' mode) — the receiver screen's choice, read from its saved display prefs */
  const [paletteName, setPaletteName] = useState('Jet');
  useEffect(() => {
    AsyncStorage.getItem('lsv_display_prefs').then((j) => {
      try { const p = j ? JSON.parse(j) : null; if (p && typeof p.colormap === 'string') setPaletteName(p.colormap); } catch { /* default */ }
    }).catch(() => {});
  }, []);
  const barLut = useMemo(() => (look.barMode === 'pal' ? getColorLUT(paletteName) : null), [look.barMode, paletteName]);
  /** the analyser's segments are always the palette (the web's segColour) */
  const anaLut = useMemo(() => getColorLUT(paletteName), [paletteName]);
  // ★ the footnote counts minutes: a tick a minute while bars show
  const [tefBandClock, setTefBandClock] = useState(0);
  useEffect(() => {
    if (!tefBand && !tefDx) return;
    const t = setInterval(() => setTefBandClock((n) => n + 1), 60_000);
    return () => clearInterval(t);
  }, [tefBand, tefDx]);
  const liveBarRef = useRef<{ khz: number; dbf: number; since: number } | null>(null);
  const tefBandView = useMemo(() => {
    const khz = Math.round(displayFreq / 1e3);
    const now = Date.now();
    /* ★★ 12-14 the web's tefUi.ts drawDial, both halves: (1) a SETTLED live reading is KEPT on the chart when the dial moves
     *  on (tefBandKeep — the server's 3 s rule; the page's copy is only fetched every 5 minutes, so without it the bar left
     *  with the tune and came back minutes later — Stuart 12-08); (2) the strip IN VIEW is drawn — OIRT / extended / the
     *  main band (tefBandForView), not always the main band. */
    const prev = liveBarRef.current;
    if (tefBand && prev && prev.khz !== khz && now - prev.since >= TEF_KEEP_SETTLE_MS) tefBandKeep(tefBand, prev.khz, prev.dbf, now);
    const sig = st?.sig;
    liveBarRef.current = curBand === 'fm' && typeof sig === 'number' && isFinite(sig) && sig > -90
      ? (prev && prev.khz === khz ? { khz, dbf: tefLiveEma(prev.dbf, sig), since: prev.since } : { khz, dbf: sig, since: now })
      : null;
    const part = tefBandForView(tefBand, dialView.lo, dialView.hi);
    if (!part || curBand !== 'fm' || !tefBandInView(part, dialView.lo, dialView.hi)) return null;
    const lb = liveBarRef.current;
    const bars = tefBandBars(part, dialView.lo, dialView.hi, now, lb ? { hz: lb.khz * 1e3, dbf: lb.dbf } : null);
    if (!bars.length) return null;
    const clock = (d: Date) => d.toLocaleTimeString([], { hour: '2-digit', minute: '2-digit' });
    return { bars, foot: tefBandFootnote(part, now, clock) };
  }, [tefBand, curBand, dialView.lo, dialView.hi, displayFreq, st?.sig, tefBandClock]);
  /* ★★ 12-10 THE DIAL'S NAMES, the web's way (src/utils/tefDial.ts — one copy with the web): on a VibeServer TEF's FM the
   *  server's list (SERVER / RDS icons), this device's bookmarks (YOU) and the DX Log's verdicts and catches; elsewhere the
   *  names this screen already gathers, each with its source. Rebuilt each minute (the DX ages in the tags keep up). */
  const dialItems = useMemo<DialItem[]>(() => {
    if (vt && viewBand === 'fm') {
      const near = (hz: number) => serverDial.some((d) => Math.abs(d.freqHz - hz) <= 5_000);
      const srv = [
        ...serverDial.map((d) => ({ frequency: d.freqHz, name: psDisplay(d.name) || d.name, manual: d.manual })),
        ...dialStations.filter((d) => !near(d.freqHz)).map((d) => ({ frequency: d.freqHz, name: psDisplay(d.name) || d.name, manual: false })),
      ];
      const mine = myBookmarks.filter((b) => b.frequency >= 64e6).map((b) => ({ frequency: b.frequency, name: b.name }));
      return tefDialList(srv, mine, [], () => false, tefDx?.entries ?? [], new Date())
        .map((x) => ({ hz: x.hz, name: x.name, tag: x.tag, src: x.src }));
    }
    return dialList.map((d) => ({ hz: d.freqHz, name: d.name, src: d.src ?? 'rds' }));
  }, [vt, viewBand, serverDial, dialStations, myBookmarks, tefDx, dialList, tefBandClock]);   // eslint-disable-line react-hooks/exhaustive-deps
  const dxStatus = useMemo(() => (tefDx ? tefDxStatusText(tefDx, Date.now()) : ''), [tefDx, tefBandClock]);
  /** the dial grows to the rows its names want (the web's dialFit) — never shrinks while this screen is up AT ONE WIDTH.
   *  ★★ 12-11 a new width starts again from what the names want there: narrowed to phone size the names stacked ~20 rows
   *  deep, and widened back the dial kept that height — a screenful of dead space over the RDS (Stuart). */
  const dialWRef = useRef(0);
  const [dialFit, setDialFit] = useState({ w: 0, r: 1 });
  const onWantRows = useCallback((n: number) => setDialFit((p) => (p.w === dialWRef.current ? (n > p.r ? { w: p.w, r: n } : p)
                                                                                           : { w: dialWRef.current, r: n })), []);
  const dialRows = dialFit.r;
  /** ★ 12-08 web: the station logo shrinks while a RadioDNS programme image shows under it */
  const [progArt, setProgArt] = useState(false);
  /* ★★ 12-12 RadioDNS PROGRAMME INFO ON AN FM-DX SERVER, looked up in the app (services/radioDnsProg.ts — the SPI
   *  schedule; a VibeServer TEF's comes from its server as st.prog). Stuart: "these both send us the PI code so should be
   *  able to get the radiovis lookup done." Only for a SURE PI, seen twice, on FM; cleared at once on a retune. The ECC:
   *  the one sent, else the transmitter's country (tx.itu / country_iso), else the receiver's (its qth). */
  const [fmdxProg, setFmdxProg] = useState<ProgInfo | null>(null);
  const progWatch = useRef<RadioDnsProgWatcher | null>(null);
  useEffect(() => {
    if (vt) return;
    const w = new RadioDnsProgWatcher((p) => { if (!destroyed.current) setFmdxProg(p); });
    progWatch.current = w;
    return () => { w.stop(); progWatch.current = null; };
  }, [vt]);   // eslint-disable-line react-hooks/exhaustive-deps
  const rxIsoFmdx = useMemo(() => {
    try { return serverInfo?.lat != null && serverInfo?.lon != null ? (countryForCoord(serverInfo.lat, serverInfo.lon) || '').toUpperCase() : ''; }
    catch { return ''; }
  }, [serverInfo?.lat, serverInfo?.lon]);
  useEffect(() => {
    const w = progWatch.current;
    if (!w) return;
    if (!st || !(st.freqHz >= FMDX_AM_TOP)) { w.update(null); return; }
    w.update({ pi: st.pi, sure: st.piSure, ecc: st.ecc, stationIso: countryOf(st), receiverIso: rxIsoFmdx, freqHz: st.freqHz });
  }, [st, rxIsoFmdx]);
  const lookRgb = (hex: string | null) => (hex ? hexToRgbStr(hex) ?? undefined : undefined);
  const serverKeys = !!vt && (galleryAvail || !!mapOffer || dxLogAvail);
  const openTefMap = useCallback(() => {
    if (!vt) return;
    openAirSeaScreen(navigation as never, { baseUrl, name: instanceName ?? '', authSuffix: vt.authSuffix ?? '', tab: mapOffer?.tab });
  }, [vt, navigation, baseUrl, instanceName, mapOffer?.tab]);

  // ── Apple Watch: FM-DX is its own screen on the wrist (no spectrum to show). ──
  //    The crown is DISARMED there by default — this server has ONE receiver and
  //    retuning it moves the frequency for EVERY listener, so tuning must be a
  //    deliberate act, not a wrist twitch. The watch owns that latch; by the time a
  //    tune command reaches us the user has already armed it.
  useEffect(() => {
    const token = watchProvider.claim('fmdx');
    // A mounted tuner screen is a live session — see the same note in SDRScreen. Without
    // this, a stale 'pick'/'setup' from a watch-driven boot never gets retracted when the
    // user connects on the phone, and the wrist reports "choose a server" over a radio
    // that is plainly playing.
    watchProvider.setPhoneStatus('ready');
    watchProvider.attach({
      onTuneDelta: (delta: number, armed: boolean) => {
        // A SHARED tuner: retuning moves the frequency for EVERY listener on this
        // server. The watch disarms its crown by default for exactly that reason —
        // but that gate must not live in the watch's UI alone, or any other watch
        // screen (or a stale one, after a navigation bug) can tune the receiver out
        // from under everyone. The phone REQUIRES the assertion.
        if (!armed) return;
        if (!delta) return;
        const cur = latestStRef.current?.freqHz ?? 0;
        const st0 = stepRef.current;
        if (!(cur > 0) || !(st0 > 0)) return;
        // Snap to the step grid first, like the phone's own drum: a detent should
        // land on a channel, not offset the current fraction.
        const base = delta > 0 ? Math.floor(cur / st0) : Math.ceil(cur / st0);
        const f = (base + delta) * st0;
        armTarget(f);
        backendRef.current?.tune(f);
      },
      onTuneHz: (hz: number) => {
        if (hz > 0) { armTarget(hz); backendRef.current?.tune(hz); }
      },
      onMode: () => {},          // FM-DX is WFM only — no demod choice to make
      onStep: (hz: number) => { if (hz > 0) chooseStep(hz); },
      onZoomDelta: () => {},     // no spectrum, nothing to zoom
      // ── Thin-remote FM-DX server controls (the watch relayed the tap) ──
      onFmdxEq:      (on) => (backendRef.current as any)?.setEq?.(on),
      onFmdxIms:     (on) => (backendRef.current as any)?.setIms?.(on),
      onFmdxAntenna: (id) => (backendRef.current as any)?.setAntenna?.(id),
      // Volume is the SYSTEM's, not the backend's — FM-DX audio comes out of the same
      // speaker as everything else, so the wrist controls it here exactly as it does on
      // the SDR screen. (Unlike tuning, this disturbs nobody: a shared tuner is shared,
      // but the loudness in YOUR ear is yours.)
      onVolumeDelta: (delta: number) => {
        if (!delta) return;
        const next = Math.max(0, Math.min(1, sysVolRef.current + delta / 16));
        sysVolRef.current = next;
        (NativeModules.VibePowerModule as { setSystemVolume?: (v: number) => void })
          ?.setSystemVolume?.(next);
      },
      onMute: (muted: boolean) => {
        (NativeModules.VibePowerModule as { setMuted?: (m: boolean) => void })
          ?.setMuted?.(muted);
        watchProvider.setMuted(muted);
      },
      onReachableChange: () => {},
      onHello: () => {
        const s0 = latestStRef.current;
        if (s0) {
          watchProvider.sendFmdx(
            watchFmdxPayload(s0, Math.min(1, Math.max(0, s0.sig / 70)),
                             rxNameRef.current, serverInfoRef.current?.antennas ?? []),
          );
        }
      },
    });
    return () => { watchProvider.release(token); watchProvider.detach(); };
  }, [armTarget]);

  // ── Drum tuning: velocity-adaptive accumulator, snapped to the step grid,
  //    committed once on settle (shared tuner — don't spam retunes). ───────────
  // ★ Declared here, well above the keyboard block, because the handlers it publishes are
  // defined between the two — a ref has to exist before anything assigns to it.
  const kbRefs = useRef({
    openChat: (() => {}) as () => void,
    stepTune: (() => {}) as (d: 1 | -1) => void,
    dialZoom: (() => {}) as (px: number) => void,
  });

  const commitTune = useCallback(() => {
    const f = dragFreqRef.current;
    dragFreqRef.current = null;
    if (f != null) { armTarget(f); backendRef.current?.tune(f); }
  }, [armTarget]);

  /**
   * One tuning step from the keyboard.
   *
   * ★ Not routed through onVfoDelta: that converts DRAG PIXELS with a velocity curve, which a
   * key press has none of. This snaps to the step grid and moves exactly one step, which is
   * what a discrete press should do.
   *
   * ★★ It reuses the same 220ms settle-commit as the drum, and that matters here more than
   * anywhere else in the app: FM-DX is ONE RADIO SHARED BY EVERYONE, so holding an arrow must
   * retune the shared tuner once when you stop, not once per repeat. The debounce is the
   * etiquette. (See the note above commitTune.)
   */
  const stepTune = useCallback((dir: 1 | -1) => {
    const cur = dragFreqRef.current ?? displayFreq;
    /* ★★ 12-12 the FINE key latched: a tenth of the step, rounded up to what the receiver tunes (tunerFineStep — the web's
     *  fineStepHz on a TEF), on that fine grid; each fine press re-arms its clock. */
    const fs = fineUntilRef.current > Date.now() ? tunerFineStep(step, fmdxTuneResHz(fmdxBandOf(cur))) : 0;
    if (fs > 0) fineRun((l, n) => l.keep(n));
    const sHz = fs > 0 ? fs : step;
    const snapped = Math.round(cur / sHz) * sHz;
    const newHz = clampFm(snapped + dir * sHz);
    if (newHz === cur) return;
    dragFreqRef.current = newHz;
    setDisplayFreq(newHz);
    if (commitTimer.current) clearTimeout(commitTimer.current);
    commitTimer.current = setTimeout(commitTune, 220);
  }, [displayFreq, step, commitTune, fineRun]);
  /** ★★ 12-12 the FINE step here (0 = none: FM 10 kHz, AM 1 kHz — a key that would do nothing is not drawn). */
  const tefFineHz = tunerFineStep(step, fmdxTuneResHz(fmdxBandOf(displayFreq)));
  const fineOffered = tefFineHz > 0;
  const fineKey = useMemo(() => ({ on: fineOn, onPress: () => fineRun((l, n) => l.key(n)) }), [fineOn, fineRun]);
  useEffect(() => { if (!fineOffered && fineUntilRef.current) fineRun((l) => l.off()); }, [fineOffered, fineRun]);
  // ★★ 12-12 FINE ENDS on a new step, or a jump no fine step made (a bookmark, a typed frequency, a band) — as the waterfall screen's
  const fineStepSeen = useRef(step);
  useEffect(() => {
    if (fineStepSeen.current === step) return;
    fineStepSeen.current = step;
    if (fineUntilRef.current) fineRun((l) => l.off());
  }, [step, fineRun]);
  const fineFreqSeen = useRef(displayFreq);
  useEffect(() => {
    const was = fineFreqSeen.current;
    fineFreqSeen.current = displayFreq;
    if (fineUntilRef.current > Date.now() && Math.abs(displayFreq - was) > 2 * step) fineRun((l) => l.off());
  }, [displayFreq, step, fineRun]);
  // ★★ 12-12 SELECT on a pad = FINE here too (Stuart: "Select has been reserved for fine tuning … on all controls") — a
  //   TOGGLE of the one FINE state. Where this step has no finer one SELECT still opens the controller guide (the
  //   screen's other way to it went with the binding).
  const fineOfferedRef = useRef(fineOffered); fineOfferedRef.current = fineOffered;
  useEffect(() => {
    const l = addPadFineListener(() => {
      if (!navigation.isFocused()) return;   // ★ the screen underneath (if any) is not the one in your hands
      if (fineOfferedRef.current) fineRun((x, n) => x.latch(!x.on(n)));
      else openPadGuide();
    });
    return () => l.remove();
  }, [fineRun]);

  const onVfoDelta = useCallback((pxDelta: number, finger?: DrumFinger) => {
    // ★★ 12-12 the thumb on / off the drum: a drum-owned FINE stays on while it is there, ends DRUM_FINE_LIFT_MS after the lift
    if (finger?.down) { fineRun((l, n) => l.touchDown(n)); return 0; }
    if (finger?.lift) { fineRun((l, n) => l.lift(n)); return 0; }
    const s = step;
    const fs = tunerFineStep(s, fmdxTuneResHz(fmdxBandOf(dragFreqRef.current ?? displayFreq)));
    /* ★★ 12-12 A DOUBLE TAP toggles FINE (the FINE key's state): on — the thump, the key lit, FINE ↔ the fine step on the step
     *  button, latched across lifts; another double tap — off (a light tick). Not where this step has no finer step. */
    if (finger?.doubleTap) {
      if (fineUntilRef.current > Date.now()) { fineRun((l) => l.off()); fineOffTick(); return 0; }
      if (!(fs > 0)) return 0;
      fineThump(); fineRun((l, n) => l.drumOn(n));
      return 1;   // ★ FINE turned ON: DrumWheel flashes the drum
    }
    /* FINE on: one FINE step per FINE detent (fineBySpeed.FINE_DETENT_PX, 4 dp — returned so DrumWheel ticks a haptic each),
     *  a tenth of the step rounded up to what the receiver tunes (tunerFineStep: FM 100 kHz → 10 kHz, AM 9 kHz → 1 kHz), on
     *  that fine grid; a SUSTAINED fast spin ends FINE (df.exit) and tunes at the step. Committed on the same 220 ms settle. */
    const df = drumFine.current.step(pxDelta, fs ? finger : undefined, fineUntilRef.current > Date.now());
    if (df.exit) fineRun((l) => l.off());
    if (df.switched) vfoPendingHz.current = 0;   // ★ a part-built step is dropped, never paid out at the other size
    if (df.fine) {
      const n = df.clicks;
      if (!n) return 0;
      const cur = dragFreqRef.current ?? displayFreq;
      const newHz = clampFm(Math.round(cur / fs) * fs + n * fs);
      if (newHz === cur) return 0;
      dragFreqRef.current = newHz;
      setDisplayFreq(newHz);
      if (commitTimer.current) clearTimeout(commitTimer.current);
      commitTimer.current = setTimeout(commitTune, 220);
      return n;
    }
    const now = Date.now();
    const gap = now - vfoVel.current.t;
    vfoVel.current.t = now;
    if (gap > 300) vfoVel.current.v = 0;
    else {
      const inst = Math.abs(pxDelta) / (Math.max(8, gap) / 1000);
      vfoVel.current.v = vfoVel.current.v * 0.7 + inst * 0.3;
    }
    const k = Math.max(0, Math.min(1, (vfoVel.current.v - VFO_VEL_FINE) / (VFO_VEL_FAST - VFO_VEL_FINE)));
    const pxPerStep = DRUM_VFO_SENS * (VFO_FINE_MULT - (VFO_FINE_MULT - 1) * k);
    vfoPendingHz.current += (pxDelta * s) / pxPerStep;
    const steps = Math.round(vfoPendingHz.current / s);
    if (!steps) return;
    vfoPendingHz.current -= steps * s;
    const cur = dragFreqRef.current ?? displayFreq;
    const snapped = Math.round(cur / s) * s;              // lock to the step grid
    const newHz = clampFm(snapped + steps * s);
    if (newHz === cur) return;
    dragFreqRef.current = newHz;
    setDisplayFreq(newHz);
    if (commitTimer.current) clearTimeout(commitTimer.current);
    commitTimer.current = setTimeout(commitTune, 220);
  }, [displayFreq, step, commitTune, fineRun]);

  const onConfirmFreq = useCallback((hz: number) => {
    // ★ With AM offered there is a GAP (27–64 MHz): a frequency in it is refused and said, never "clamped" to a band edge
    //   — that would retune everyone's radio somewhere nobody asked for.
    if (amRef.current && !inReach(hz)) { setBandNote(`${fmtFmdxFreq(hz)} is outside what this server tunes`); return; }
    const f = clampFm(hz);
    dragFreqRef.current = null;
    setDisplayFreq(f);
    armTarget(f);
    backendRef.current?.tune(f);
  }, [armTarget]);

  /** A bookmark / search row — out of this server's reach it is not offered at all (the lists are filtered), so this
   *  is onConfirmFreq with the same refusal for safety. */
  const onSearchTune = useCallback((hz: number) => { if (hz > 0) onConfirmFreq(Math.round(hz)); }, [onConfirmFreq]);
  const onAddBookmark = useCallback((name: string, allInstances: boolean) => {
    pb.add(name, allInstances, displayFreq, curMode);
  }, [pb.add, displayFreq, curMode]);   // eslint-disable-line react-hooks/exhaustive-deps
  const [freqUnit, setFreqUnit] = useState<'hz' | 'khz' | 'mhz'>('mhz');
  // ★ The card opens in the unit of the band the radio is on: kHz on LW / MW, MHz elsewhere.
  useEffect(() => { if (freqModalOpen) setFreqUnit(curBandRef.current === 'mw' ? 'khz' : 'mhz'); }, [freqModalOpen]);

  // Stable callback so <FmdxDial> (React.memo) isn't re-rendered every parent
  // render — the dial only needs to re-render when its own props change.
  /** The MW / SW dial's own pinch / pan. */
  const onAmViewChange = useCallback((v: HzRange) => {
    const b = viewBandRef.current;
    if (b !== 'fm') setAmViews((m) => ({ ...m, [b]: v }));
  }, []);
  const onDialTune = useCallback((hz: number) => {
    // ★★ SNAP TO THE CHOSEN STEP, not a hardcoded 100 kHz. The STEP button has offered 1 kHz
    //    upwards for as long as it has existed, but the DIAL quantised every drag to 100 kHz — so
    //    picking a finer step changed the buttons and did nothing to the dial, and a 50/10 kHz
    //    country could not be tuned by dragging at all. Read through the ref so this callback
    //    stays stable and <FmdxDial> (React.memo) doesn't re-render on every step change.
    // ★ A tap on a dial the radio is NOT on (another band on show) snaps to THAT band's raster, not the current step.
    const b = fmdxBandOf(hz);
    const s = b === curBandRef.current ? (stepRef.current || 100_000)
      : b === 'fm' ? (bandStepRef.current.fm ?? 100_000)
      : (bandStepRef.current[b] ?? amDefaultStep(b, regionRef.current));
    onConfirmFreq(Math.round(hz / s) * s);
  }, [onConfirmFreq]);

  // Zoom drum → zoom the dial (FM-DX has no bandwidth). Octave zoom anchored on
  // the tuned frequency, clamped to [2 MHz, full band].
  const onDialZoom = useCallback((px: number) => {
    // ★ Zooms the dial on SHOW — FM, or the MW / SW dial (discussion #80) — anchored on the radio when it is on it.
    const b = viewBandRef.current;
    const r = b === 'fm' ? { lo: fmLo, hi: fmHi } : (b === 'mw' ? mwRange : swRange);
    if (!r) return;
    const zoomed = (v: HzRange): HzRange => {
      const sp0 = v.hi - v.lo;
      const full = r.hi - r.lo;
      const sp = Math.max(Math.min(MIN_SPAN[b], full), Math.min(full, sp0 * Math.pow(0.5, px / 90)));
      const onIt = fmdxBandOf(displayFreq) === b;
      const anchor = onIt ? Math.min(r.hi, Math.max(r.lo, displayFreq)) : (v.lo + v.hi) / 2;
      const rel = sp0 > 0 ? (anchor - v.lo) / sp0 : 0.5;
      let lo = anchor - rel * sp, hi = lo + sp;
      if (lo < r.lo) { lo = r.lo; hi = lo + sp; }
      if (hi > r.hi) { hi = r.hi; lo = hi - sp; }
      return { lo, hi };
    };
    if (b === 'fm') setDialView(zoomed);
    else setAmViews((m) => ({ ...m, [b]: zoomed(m[b as 'mw' | 'sw'] ?? r) }));
  }, [displayFreq, fmLo, fmHi, mwRange, swRange]);
  // The zoom KEYS in dial terms. onDialZoom is a pixel drag (span × 0.5^(px/90)),
  // so a tap is the 90 px that makes exactly one octave — the rung the ± buttons
  // have always moved — and a held sweep is a third of one, small enough to ramp
  // smoothly instead of leaping an octave per tick. Same split as SDRScreen.
  const onZoomKeyStep  = useCallback((dir: -1 | 1) => onDialZoom(dir * 90), [onDialZoom]);
  const onZoomKeySweep = useCallback((dir: -1 | 1) => onDialZoom(dir * 30), [onDialZoom]);

  kbRefs.current.stepTune = stepTune;   // arrows — see the keyboard block above
  kbRefs.current.dialZoom = onDialZoom;

  // ── Chat handlers ───────────────────────────────────────────────────────────
  const onJoin = useCallback((cs: string) => {
    const clean = cs.trim().replace(/[^A-Za-z0-9\-_/]/g, '').slice(0, 20);
    if (!clean) return;
    setMyCallsign(clean);
    AsyncStorage.setItem(CALLSIGN_KEY, clean).catch(() => {});
  }, [CALLSIGN_KEY]);
  const onSend = useCallback((text: string) => {
    if (myCallsignRef.current) (backendRef.current as any)?.sendChat?.(text, myCallsignRef.current);
  }, []);
  const openChat = useCallback(() => { setChatOpen(true); setChatUnread(false); }, []);

  // ── Hardware keyboard ───────────────────────────────────────────────────────
  //
  // ★ FM-DX runs on THIS screen rather than SDRScreen, which is why it had no keyboard
  // support at all: every capability added to the main screen has to be added here again,
  // deliberately (see briefs/BRIEF-fmdx-backend-adapter.md). Stuart scoped what it actually needs —
  // Enter, C, Esc, D, S, R — rather than the whole SDRScreen scheme, because there is no
  // waterfall to pan and no zoom to drive here.
  //
  // ★ The drums/keys toggle is deliberately NOT here: if you are on a keyboard you are using
  // neither control, so a shortcut for switching between them would be answering a question
  // nobody has asked.
  kbRefs.current.openChat = openChat;
  const screenFocused = useIsFocused();
  const screenFocusedRef = useRef(screenFocused);
  useEffect(() => { screenFocusedRef.current = screenFocused; }, [screenFocused]);

  // Read through refs: the key listener is installed once.
  const showNoticeRef = useRef(false);
  showNoticeRef.current = showNotice;
  const dismissNoticeRef = useRef<() => void>(() => {});
  dismissNoticeRef.current = dismissNotice;

  const kbInUse = useKeyboardMode();

  // ── The demodulator sheet's own keyboard ────────────────────────────────────
  // ★ Stereo, cEQ, iMS, each antenna, then CLOSE — built from the same conditions that render
  // them, so the order matches what is on screen and an absent antenna row cannot leave the
  // focus one item out. Up/down move, Enter toggles, Esc or Backspace closes: the same map as
  // every other menu in the app.
  /** ★★ 12-14 a VibeServer TEF's BANDWIDTH keys for the band (AUTO on FM + the receiver's filters, hwinfo fmBw / amBw) and
   *  the one its report lights; none elsewhere (FM-DX has no such command — nothing is drawn). */
  const tefBw = useMemo(() => (vt && tefInfo ? tefBwKeys(curBand === 'fm', tefInfo.fmBw, tefInfo.amBw) : []),
    [vt, tefInfo, curBand]);
  const tefBwLit = st?.tef && tefInfo
    ? tefCurBw(curBand === 'fm', st.tef.bw, st.bwKhz ?? -1, curBand === 'fm' ? tefInfo.fmBw : tefInfo.amBw) : -1;
  const demodActions = useMemo(() => {
    // ★★ Stereo, cEQ and iMS are FM's (stereo pilot, the FM channel equaliser, FM multipath) — on MW / SW they would
    //    do nothing, so they are not there (AGENTS.md); the antenna choice stays.
    // ★★ b103 …nor on a VibeServer TEF whose settings are the owner's here (hwinfo ownerOnly "tefHw"): every press refused.
    const a: Array<{ id?: string; label: string; run: () => void }> = curBand !== 'fm' || tefLocked ? [] : [
      { label: 'Stereo', run: () => { const m = !forcedMono; setForcedMono(m); (backendRef.current as any)?.forceMono?.(m); } },
      { label: 'cEQ',    run: () => (backendRef.current as any)?.setEq?.(!st?.eq) },
      { label: 'iMS',    run: () => (backendRef.current as any)?.setIms?.(!st?.ims) },
    ];
    // ★★ 12-14 a VibeServer TEF's own rows (the web's tefBwRow + renderControls): BANDWIDTH, DE-EMPHASIS (FM), RF AGC —
    //    in the drawn order; a greyed (owner's) key is not a stop (pressing it would do nothing).
    const tb = vt ? backendRef.current as unknown as VibeTefAdapter | null : null;
    if (tb && !tefLocked) tefBw.forEach((k) => a.push({ id: `bw${k.w}`, label: k.label, run: () => tb.setBw(k.w) }));
    if (tb && !tefLocked && curBand === 'fm' && st?.tef) TEF_DEEMPH.forEach((d) => a.push({ id: `de${d.us}`, label: d.label, run: () => tb.setDeemph(d.us) }));
    if (tb && st?.tef && tefInfo && !tefInfo.agcLocked) tefAgcLabels(curBand === 'fm').forEach((l, i) => a.push({ id: `agc${i}`, label: l, run: () => tb.setAgc(i) }));
    if ((serverInfo?.antennas.length ?? 0) > 1) {
      serverInfo!.antennas.forEach((ant, i) => a.push({
        id: `ant${i}`, label: ant.name, run: () => (backendRef.current as any)?.setAntenna?.(ant.id),
      }));
    }
    // ★★ 12-11 VIEWS — this server's GALLERY · MAP · DX LOG, in the demodulator menu as on the web (index.html #viewsRow)
    if (galleryAvail) a.push({ label: 'GALLERY', run: () => { setDemodOpen(false); setGalleryOpen(true); } });
    if (mapOffer) a.push({ label: 'MAP', run: () => { setDemodOpen(false); openTefMap(); } });
    if (dxLogAvail) a.push({ label: 'DX LOG', run: () => { setDemodOpen(false); setDxLogOpen(true); } });
    a.push({ label: 'CLOSE', run: () => setDemodOpen(false) });
    return a;
  }, [forcedMono, st?.eq, st?.ims, serverInfo, curBand, tefLocked, galleryAvail, mapOffer, dxLogAvail, openTefMap, tefBw, !!st?.tef, tefInfo?.agcLocked]);   // eslint-disable-line react-hooks/exhaustive-deps
  /** ★★ 12-14 a sheet key's keyboard highlight, by the id demodActions gave it (the order is the drawn order). */
  const demodNav = (id: string) => kbInUse && demodIdx === demodActions.findIndex((x) => x.id === id);

  const [demodIdx, setDemodIdx] = useState(0);
  useEffect(() => { if (demodOpen) setDemodIdx(0); }, [demodOpen]);
  const demodRef = useRef({ demodActions, demodIdx });
  demodRef.current = { demodActions, demodIdx };

  useRepeatingKeys(demodOpen, (k: string) => {
    const { demodActions: acts, demodIdx: i } = demodRef.current;
    if (k === 'Back') { setDemodOpen(false); return true; }
    if (k === 'ArrowUp')   { setDemodIdx(Math.max(0, i - 1)); return true; }
    if (k === 'ArrowDown') { setDemodIdx(Math.min(acts.length - 1, i + 1)); return true; }
    if (k === 'Enter') { acts[i]?.run(); return true; }
  }, NAV_REPEAT_KEYS);

  // ★★★ ONE OVERLAY RULE (controller audit, 2026-10-20 — PanelNav useOverlay), as on the receiver screen: each panel
  //     registers with its own Back, and the screen yields while ANY overlay is up (these, and the ones that register
  //     themselves — the password box, the tour, App-level prompts).
  useOverlay(freqModalOpen, { name: 'freq', onBack: () => setFreqModalOpen(false) });
  useOverlay(demodOpen, { name: 'demod', onBack: () => setDemodOpen(false) });
  useOverlay(stepOpen, { name: 'step', onBack: () => setStepOpen(false) });
  useOverlay(audioSheetOpen, { name: 'audio', onBack: () => setAudioSheetOpen(false) });
  useOverlay(lookOpen, { name: 'look', onBack: () => setLookOpen(false) });
  useOverlay(chatOpen, { name: 'chat', onBack: () => setChatOpen(false) });
  useOverlay(recordingsOpen, { name: 'recordings', onBack: () => setRecordingsOpen(false) });
  const anyOverlay = useOverlayOpen();

  // ★★★ ONE SCHEME (Stuart, 2026-10-18 — src/utils/keyActions.ts), as on the receiver screen: arrows / W A S D move the
  // highlight round the controls (ScreenNav — the frequency box, the demodulator, the step, audio, chat, ‹ Back),
  // Enter presses, Back closes what is open, < > tune and - + zoom the dial. The letters (C D S R), Enter-opens-the-
  // frequency-box, the arrows tuning and zooming, and Escape-leaves-the-server are gone (‹ Back is on the highlight).
  // ★ Repeating, so holding > tunes continuously. On a SHARED tuner that is safe because the settle-commit debounce in
  // stepTune sends one retune when you stop rather than one per repeat.
  const { width: winW, height: winH } = useWindowDimensions();
  /* ★★★ THE iPHONE DUO (Stuart 11-25: "the FM-DX screen was never checked on the Duo") — the receiver screen's rules
   *  (SDRScreen, utils/duoGeometry.ts), for a screen that keeps its safe-area insets (no spectrum to run full bleed).
   *  What the system draws over this window (the camera, the clock + Wi-Fi pill) and the hinge come from UIKit
   *  (useReservedRegions) — empty on every other device and OS, so nothing below moves anywhere else.
   *   · the content's top and the cards' columns stop short of a camera / pill rect over their rows (rowClearance);
   *   · the deck LIFTS as a block above a camera that falls on it (deckClearance), and in folded landscape sits half
   *     the home-indicator inset + 4 from the bottom, as on the receiver screen;
   *   · on the folded front screen in portrait the deck has the REACH key (SHRINK / EXPAND, remembered per device —
   *     the same setting as the receiver screen's);
   *   · HALF-OPEN ("tabletop", the fold across a portrait window): the dial and the cards scroll in the TOP half, ending
   *     8 pt above the fold; the station strip and the deck sit in the BOTTOM half, the deck scaled down if it would
   *     reach the fold. Nothing of ours sits on the crease. The deck's own 0.81 short-window scale comes with useUiScale. */
  const reserved = useReservedRegions();
  const physScreen = Dimensions.get('screen');
  const isLandscape = winW > winH;
  const frontScreen = isFoldedFrontWindow(winW, winH, physScreen.width, physScreen.height);
  const hinged = frontScreen || reserved.hinge != null;
  const tableFold = !isLandscape && reserved.hinge?.status === 'partiallyOpen'
    ? reserved.division.find((r) => r.w >= winW * 0.5 && r.y > winH * 0.2 && r.y + r.h < winH * 0.8)
    : undefined;
  const tabletop = !!tableFold;
  const halfTop = tableFold ? Math.ceil(tableFold.y + tableFold.h) + 8 : 0;
  const deckReach = useDeckReach(frontScreen);
  const reachChoose = deckReach.choose;
  const reachToggle = useMemo(() => ({ reach: deckReach.reach, onToggle: () => reachChoose(!deckReach.reach) }),
    [deckReach.reach, reachChoose]);
  /** The deck's top (its wrapper's y), for the camera lift — null until measured. */
  const [deckY, setDeckY] = useState<number | null>(null);
  const deckClear = deckClearance(reserved, deckY != null && deckY > 0 ? deckY : winH * 0.5, winW, winH);
  /** The deck wrapper's distance from the window's bottom. */
  const deckBottom = tabletop ? insets.bottom + 8
    : deckClear.bottom > 0 ? deckClear.bottom
    : hinged && isLandscape ? Math.round(insets.bottom / 2) + 4 : insets.bottom + 8;
  /* Half-open: a deck that would not fit below the fold with the station strip above it is scaled down (the window it
   *  lays out for is made shorter, as the receiver screen does) until it does. Reset whenever the shape changes. */
  const [halfDeckK, setHalfDeckK] = useState(1);
  useEffect(() => { setHalfDeckK(1); }, [tabletop, winW, winH, halfTop]);
  const halfDeckWin = useMemo(() => (tabletop && halfDeckK < 1
    ? { W: winW, H: Math.max(winW, Math.round(winH * halfDeckK)) } : null), [tabletop, halfDeckK, winW, winH]);
  /** ★★ 12-12 the content's top (no header row since 12-12): the scroll starts below a full-width pill / camera band over
   *  its first rows (insets.top is where the SafeAreaView starts it); a corner one is stepped round by cardsClear. */
  const topClear = rowClearance(reserved, insets.top, 46, winW, winH);
  const headerBottom = insets.top + topClear.top;
  /** The cards' columns: clear of a corner rect anywhere over the scrolling area (it scrolls under the whole height). */
  const scrollEndY = tabletop ? tableFold!.y - 8 : (deckY != null && deckY > 0 ? deckY : winH);
  const cardsClear = rowClearance(reserved, headerBottom, Math.max(0, scrollEndY - headerBottom), winW, winH);
  const padL = Math.max(14 + insets.left, cardsClear.left);
  const padR = Math.max(14 + insets.right, cardsClear.right);
  /** What the floating deck + strip take from the bottom of the scroll (nothing in half-open: they are below the fold). */
  const deckReserve = tabletop ? 0 : deckBottom + bottomH + (vtsH ? vtsH + 8 : 0);
  /** ★★ 12-11 the deck's box (ControlsBar onDeckBox) and the tail's (its right edge in the content's own x, its height): when
   *  the tail ends clear of the deck's left edge it may hang beside the deck, so its height (and the gap above it) comes off
   *  the reserve. Never more than the reserve; nothing in half-open (the deck is below the fold there). */
  const [deckBox, setDeckBox] = useState<{ x: number; y: number; w: number; h: number } | null>(null);
  const [tailBox, setTailBox] = useState({ right: 0, h: 0 });
  const tailRef = useRef<View>(null);
  /* ★★ 12-12 NOT WHILE THE STATION STRIP SHOWS (Stuart's screenshot: SERVER HEALTH half behind the RDS ticker on a wide
   *  window): the strip spans the window's width just above the deck, so a tail hanging beside the deck has to pass through
   *  it — it can only hang there when there is no strip. */
  const tailCredit = !tabletop && !vtsH && deckBox && tailBox.h > 0 && tailBox.right > 0 && tailBox.right <= deckBox.x - 8
    ? Math.min(deckReserve, tailBox.h + 12) : 0;
  const screenHl = useScreenHighlight(kbInUse && !anyOverlay && !showNotice, focusC.ring, [winW, winH]);
  useRepeatingKeys(true, (k: string) => {
    if (!k) return;
    // Not the screen on top, or a page we did not write is showing — same rules as SDRScreen.
    if (!screenFocusedRef.current || shortcutsSuppressed()) return;
    // ★★ THE SHARED-TUNER NOTICE COMES FIRST. It is modal and it is the ONLY thing on screen, so it takes every key
    // and passes none through — Enter or Back dismisses it (one button, one action).
    if (showNoticeRef.current) {
      if (k === 'Enter' || k === 'Back') dismissNoticeRef.current();
      return true;
    }
    switch (k) {
      case 'TuneDown': kbRefs.current.stepTune(-1); return true;
      case 'TuneUp':   kbRefs.current.stepTune(1);  return true;
      case 'ZoomIn':   kbRefs.current.dialZoom(-40); return true;
      case 'ZoomOut':  kbRefs.current.dialZoom(40);  return true;
      default: break;
    }
    if (k === 'Back') {
      // One rule: something open closes. Leaving the server is the ‹ Back key, which the highlight reaches.
      // (Something open: the top overlay's own Back has already run — never reach past it.)
      if (!overlayOpenNow()) screenHl.clear();
      return true;
    }
    // A panel that is open owns the rest — its own navigation is already listening.
    if (overlayOpenNow()) return;
    if (k === 'Enter') { screenHl.press(); return true; }
    const dir = keyDirOf(k);
    if (dir) { void screenHl.move(dir); return true; }
  }, ALL_REPEAT_KEYS, { priority: SCREEN_PRIORITY });

  // ── Recording (REC + Recordings live in the AUDIO sheet — control island) ────
  // ★★ One tap, one recording — the same fix as SDRScreen's (Stuart, 2026-10-17: "a few clicks and a false file").
  // ★★ V12 RECORD BUFFER — FM-DX is one tuner on one server, always WFM: the source is the server.
  const [recBufSeconds, setRecBufSeconds] = useRecordBuffer({ freqHz: displayFreq || 0, mode: curMode, source: String(baseUrl ?? ''), recording: isRecording });
  const recBusy = useRef(false);
  const toggleRecording = useCallback(() => {
    if (recBusy.current) { noteAudioEvent('REC press ignored — a start/stop is in flight'); return; }
    if (!isRecording) {
      recBusy.current = true;
      setRecSeconds(0);
      recTimerRef.current = setInterval(() => setRecSeconds((s: number) => s + 1), 1000);
      setIsRecording(true);
      noteAudioEvent('REC press → start requested');
      (VibePowerModule as any)?.startRecording(Math.round(displayFreq || 0), curMode)
        .then((r: unknown) => {
          recBusy.current = false;
          // ★ The file already holds this much from the record buffer — the timer starts there.
          const pre = Math.round(bufferedSecondsOf(r));
          if (pre > 0) setRecSeconds((s: number) => s + pre);
          noteAudioEvent(`REC started${pre > 0 ? ` (${pre} s from the record buffer)` : ''}`);
        })
        .catch((e: Error) => {
          recBusy.current = false;
          if (recTimerRef.current) { clearInterval(recTimerRef.current); recTimerRef.current = null; }
          setRecSeconds(0);
          setIsRecording(false);
          noteAudioEvent(`REC start refused — ${e.message}`);
          appAlert('Recording', `Could not start recording: ${e.message}`);
        });
    } else {
      recBusy.current = true;
      noteAudioEvent('REC press → stop requested');
      if (recTimerRef.current) { clearInterval(recTimerRef.current); recTimerRef.current = null; }
      setRecSeconds(0);
      setIsRecording(false);
      VibePowerModule?.stopRecording()
        .finally(() => { recBusy.current = false; })
        .then(async (path: string | null) => {
          // Present the native share sheet only once the AudioSheet Modal is gone
          // (else it presents over the modal and wedges touch handling) — iOS
          // defers to the sheet's onDismiss; Android has no such conflict.
          if (!path) { setAudioSheetOpen(false); return; }
          // ★ Which server this was made on — the Recordings list groups by it (services/recordingsIndex.ts).
          void noteRecordingServer(path, recServerName);
          if (Platform.OS === 'android') {
            try {
              const cu = await FileSystem.getContentUriAsync(path.startsWith('file://') ? path : 'file://' + path);
              VibePowerModule?.shareRecording(cu);
            } catch {}
            setAudioSheetOpen(false);
          } else {
            pendingRecShare.current = path;
            setAudioSheetOpen(false);
          }
        })
        .catch(() => setAudioSheetOpen(false));
    }
  }, [isRecording, displayFreq, curMode]);

  useEffect(() => () => { if (recTimerRef.current) clearInterval(recTimerRef.current); }, []);

  // Playing a saved recording (expo-audio) fights the live native engine for the
  // audio session — mute FM-DX (disconnects) while the browser is active, resume
  // on close. Reuses the VibeMuted path (native closes/reopens its own WS).
  const onRecordingsActive = useCallback((active: boolean) => {
    (NativeModules.VibePowerModule as any)?.setMuted?.(active);
  }, []);

  /* ★★★ 103-2 TEF NOISE rows: said to the server once connected (and again on every change); a fresh connection hears the
   *  remembered choice. Only on a VibeServer TEF (vt) — the FM-DX adapter has no such messages. */
  const tefAdapter = useCallback(() => (vt ? backendRef.current as unknown as VibeTefAdapter | null : null), [vt]);
  useEffect(() => {
    if (!vt || !connected || !tefDspLoaded.current) return;
    const a = tefAdapter();
    a?.setNrEnabled(tefNr > 0, nrStrengthOfLevel(tefNr), tefNr > 0 ? tefNrAuto : false);
    a?.setMainsNotch?.(tefMains.on, tefMains.hz);
    a?.setNotch?.(tefNotch && curBand !== 'fm');   // ★★ 12-14 AUTO NOTCH: AM only (mono — see tefNotch)
  }, [vt, connected, tefNr, tefNrAuto, tefMains, tefNotch, curBand, tefAdapter]);
  /* ★★ 12-10 AN FM-DX SERVER: the same NR rows, run on THIS device on the server's MP3 audio (VibePowerModule.setFmdxNr /
   *  VibeFmdxNr.kt) — the listener's one NR choice for the FM screens (TEF_DSP_KEY). Adaptive follows the SNR worked out
   *  from the server's signal level (fmdxNr.ts: the server's own TEF rule, averaged ~4 s, afresh on a retune). The native
   *  call exists only in a build that has it — no row is offered without it (AGENTS.md: never a dead control). */
  const fmdxNrNative = useMemo(() => {
    const m = VibePowerModule as unknown as { setFmdxNr?: (on: boolean, s: number, a: boolean) => void; setFmdxNrSnr?: (db: number) => void } | null;
    return m && typeof m.setFmdxNr === 'function' ? m : null;
  }, []);
  useEffect(() => {
    if (vt || !fmdxNrNative) return;
    fmdxNrNative.setFmdxNr!(tefNr > 0, nrStrengthOfLevel(tefNr), tefNr > 0 && tefNrAuto);
  }, [vt, fmdxNrNative, tefNr, tefNrAuto]);
  useEffect(() => () => { if (!vt) fmdxNrNative?.setFmdxNr?.(false, 0, false); }, []);   // eslint-disable-line react-hooks/exhaustive-deps
  const fmdxSnr = useRef({ avg: new FmdxSnrAverager(), sent: NaN });
  useEffect(() => {
    if (vt || !fmdxNrNative || !(tefNr > 0 && tefNrAuto) || !st) return;
    const v = fmdxSnr.current.avg.push(st.sig, st.freqHz, Date.now());
    if (snrWorthSending(fmdxSnr.current.sent, v)) { fmdxSnr.current.sent = v; fmdxNrNative.setFmdxNrSnr?.(v); }
  }, [vt, fmdxNrNative, tefNr, tefNrAuto, st]);
  const saveTefDsp = useCallback((o: { nr: number; auto: boolean; mains: boolean; hz: 50 | 60; notch: boolean }) => {
    AsyncStorage.setItem(TEF_DSP_KEY, JSON.stringify(o)).catch(() => {});
  }, []);
  const onTefNr = useCallback((level: number) => {
    setTefNr(level); saveTefDsp({ nr: level, auto: tefNrAuto, mains: tefMains.on, hz: tefMains.hz, notch: tefNotch });
  }, [tefNrAuto, tefMains, tefNotch, saveTefDsp]);
  const onTefNrAuto = useCallback((on: boolean) => {
    if (tefNr <= 0) return;   // ★ the sheet flashes the slider instead (never lit while NR is off — Stuart 12-02)
    setTefNrAuto(on); saveTefDsp({ nr: tefNr, auto: on, mains: tefMains.on, hz: tefMains.hz, notch: tefNotch });
  }, [tefNr, tefMains, tefNotch, saveTefDsp]);
  const onTefMains = useCallback((m: { on: boolean; hz: 50 | 60 }) => {
    setTefMains(m); saveTefDsp({ nr: tefNr, auto: tefNrAuto, mains: m.on, hz: m.hz, notch: tefNotch });
  }, [tefNr, tefNrAuto, tefNotch, saveTefDsp]);
  const onTefNotch = useCallback((on: boolean) => {
    setTefNotch(on); saveTefDsp({ nr: tefNr, auto: tefNrAuto, mains: tefMains.on, hz: tefMains.hz, notch: on });
  }, [tefNr, tefNrAuto, tefMains, saveTefDsp]);

  /* ★★ 12-11 (Stuart: "also missing the NRxx status in the bottom") THE DECK's NR BADGE, the web's TEF one (main.ts status
   *  row): NR on → "NRxx", two digits — Adaptive: the level IN USE (NR15 … NR00 while it stands aside at full quieting), never
   *  above the slider; manual: the slider's own percent (NR75). Off → no badge. Its live level: a VibeServer TEF — this
   *  device's engine (VibeClientNrState, via the adapter) else the server's from the TEF status (VibeTefAdapter.nrLive); an
   *  FM-DX server — this device's FM-DX NR (VibeFmdxNrState). The web's hysteresis: the number moves on a change of 5 or
   *  more, or once a smaller change has held for a second. The deck reads it from ControlsBar's badge store (as the
   *  receiver screen's); the EN badge too (a VibeServer TEF's Electric Notch), both cleared on leaving. */
  const nrOffered = !!vt || !!fmdxNrNative;
  const fmdxNrLive = useRef({ live: NaN, at: 0 });
  useEffect(() => {
    if (vt || !fmdxNrNative) return;
    let sub: { remove: () => void } | null = null;
    try {
      sub = new NativeEventEmitter(NativeModules.VibePowerModule).addListener('VibeFmdxNrState', (e: { live?: number }) => {
        fmdxNrLive.current = { live: typeof e?.live === 'number' && e.live >= 0 ? e.live : NaN, at: Date.now() };
      });
    } catch { sub = null; }
    return () => { try { sub?.remove(); } catch {} };
  }, [vt, fmdxNrNative]);
  const [tefNrShown, setTefNrShown] = useState(-1);
  useEffect(() => {
    if (!nrOffered || tefNr <= 0 || !tefNrAuto) { setTefNrShown(-1); return; }
    let shown = -1, pend = -1, pendAt = 0;
    const t = setInterval(() => {
      const now = Date.now();
      const live = vt
        ? ((backendRef.current as unknown as VibeTefAdapter | null)?.nrLive?.() ?? NaN)
        : now - fmdxNrLive.current.at <= 1500 ? fmdxNrLive.current.live : NaN;
      // ★★★ 12-12 no fresh level (an engine that reports only on change, a gap in the frames): HOLD the last one shown — the
      //    badge never drops back to the slider's figure or blinks while NR is on (Stuart: "it must stay as long as NR is on")
      if (!Number.isFinite(live)) return;
      const pct = Math.round(nrPercentOfStrength(live));
      if (shown < 0 || Math.abs(pct - shown) >= 5) { shown = pct; pend = -1; setTefNrShown(pct); return; }
      if (pct === shown) { pend = -1; return; }
      if (pct !== pend) { pend = pct; pendAt = now; return; }
      if (now - pendAt >= 1000) { shown = pct; pend = -1; setTefNrShown(pct); }
    }, 250);
    return () => clearInterval(t);
  }, [nrOffered, tefNr, tefNrAuto, vt]);   // eslint-disable-line react-hooks/exhaustive-deps
  const tefNrOn = nrOffered && tefNr > 0;
  useEffect(() => {
    setNrBadgeText(tefNrBadge(tefNrOn, tefNr * 5, tefNrAuto, tefNrShown));
  }, [tefNrOn, tefNr, tefNrAuto, tefNrShown]);
  useEffect(() => { setEnBadge(!!vt && tefMains.on); }, [vt, tefMains.on]);
  useEffect(() => () => { setNrBadgeText(''); setEnBadge(false); }, []);

  const ps = st?.ps?.trim() || (paused ? 'Paused' : connected ? '' : 'Connecting…');

  /* ★★ V12 TWO SERVERS AT ONCE — this screen's part (src/services/dualServer.ts), as SDRScreen's.
   *  ★ Its card facts — the frequency, the station — are copied into the pairing while it is in front. */
  const dualPs = psDisplay(st?.ps);   // ★ a placeholder PS labelled (12-03)
  useEffect(() => {
    if (!dualMyId || dualShape.phase === 'off') return;
    noteStatus(dualMyId, { freqHz: displayFreq, mode: curMode.toUpperCase(), station: dualPs, name: instanceName ?? 'FM-DX',
                           endsAt: null, soft: false });
  }, [dualMyId, dualShape.phase, displayFreq, dualPs, instanceName, curMode]);
  // ★ The server ended THIS one (its error is on screen): the background server keeps playing.
  useEffect(() => { if (error && dualMyId) foregroundEnded(dualMyId); }, [error, dualMyId]);
  // ★ Gone while still in front without saying so (a crash reset, an alert's Back): it LEFT.
  useEffect(() => () => { if (dualIdRef.current) screenGone(dualIdRef.current); }, []);
  const dualBg = dualShape.phase === 'paired' && dualShape.fg === dualMyId
    ? dualShape.sides.find((x) => x.id !== dualMyId) ?? null : null;
  /** Leaving the server in FRONT ends it; the one in the background plays on, centred (dualServer.leaveForeground). */
  const leaveTuner = useCallback(() => {
    if (dualIdRef.current) leaveForeground(dualIdRef.current);
    navigation.goBack();
  }, [navigation]);
  /** "Listen to a 2nd server": this one goes to the background and keeps playing; back to the server list. */
  const onListenSecond = useCallback(() => {
    if (!dualMyId) return;
    listenSecond({ id: dualMyId, name: instanceName ?? 'FM-DX', params: returnParams(dualParams), freqHz: displayFreq,
                   mode: curMode.toUpperCase(), station: dualPs, endsAt: null, soft: false, kind: 'fmdx' });
    navigation.goBack();
  }, [dualMyId, instanceName, dualParams, displayFreq, dualPs, navigation, curMode]);
  /** TAP the card: the background server's screen comes up (its own route — dualServer.dualScreenOf). */
  const onDualSwap = useCallback(() => {
    const p = swapToBackground();
    if (!p) return;
    navigation.reset({ index: 1, routes: [
      { name: 'InstancePicker', params: { noAutoConnect: true } },
      { name: dualScreenOf(p), params: p },
    ] } as never);
  }, [navigation]);
  /* ★★ THE BACK KEY CARRIES IT (Stuart, 2026-10-30: "cant we simply pop the menu up when tapping back?"). FM-DX has no
   *  ‹ Servers chip — its control island's menu slot IS Back — so a press of Back opens a small menu, the Servers chip's
   *  own rows and words: ‹ Back to server list, Listen to a 2nd server (with its hint), and while two are playing
   *  Stop listening to <the other>. One press for a touch, a game controller, a TV remote or a keyboard alike — the rows
   *  are appAlert's, which a pad moves through and its Back closes (= Cancel); never a hold.
   *  ★ Nowhere to add a second server and nothing behind (a build without the second voice): Back is Back, one press.
   *  ★ The system back (Android's back, the swipe) stays plain Back: it leaves, and the other server plays on alone. */
  const offerSecond = !!dualMyId && canListenSecond(dualParams) && dualShape.phase === 'off';
  const resumeFromPause = useCallback(() => { (VibePowerModule as any)?.setMuted?.(false); }, []);
  /* ★★★ THE STATION STRIP IS THE APP'S OWN VTS (Stuart, 2026-10-02: "make the bottom card part of the VTS
   *  instead so it matches the main theme"). It replaces the FM-DX card (logo · flag · name · ST/TP/TA ·
   *  RadioText): the VTS draws PI / name / RadioText in the faceplate's own style (a VFD strip on dot /
   *  seg, the logo and flag on the others), and FM-DX — which knows all three — lights the car-stereo
   *  TP · TA · AF legends on its right. ★ ST is NOT carried over: the stereo rings beside WFM on the deck
   *  already say it (Stuart). Live data, so it HOLDS; a new key only when something drawn changes. */
  const vtsKeyRef = useRef(0);
  const vtsLastRef = useRef('');
  const vtsNotif = useMemo<VtsNotifData | null>(() => {
    const name = st?.ps?.trim() ?? '';
    const pi = st?.pi || '';
    const rt = st?.rt ? st.rt.replace(/\s{2,}/g, ' ').trim() : '';
    if (!st || (!name && !pi && !rt)) return null;
    const iso = countryOf(st);
    const flag = isoToFlag(iso) || undefined;
    const ann = { tp: !!st.tp, ta: !!st.ta, af: (st.af?.length ?? 0) > 0 };
    const sig = `${pi}|${name}|${rt}|${flag ?? ''}|${logo ?? ''}|${+ann.tp}${+ann.ta}${+ann.af}`;
    if (sig !== vtsLastRef.current) { vtsLastRef.current = sig; vtsKeyRef.current++; }
    // ★ The plain strip labels a placeholder PS ("* RDS * (No Station Name)"); a VFD draws `name` as received (12-03).
    const nameShown = psPlaceholder(name) && name ? psDisplay(name) : undefined;
    return { key: vtsKeyRef.current, name, nameShown, rt: rt || undefined, id: pi || undefined, idLabel: 'PI',
             kind: 'station-on', hold: true, badge: 'RDS', flag, logoUrl: logo ?? undefined, annunciators: ann };
  }, [st, logo]);
  const sigNorm = Math.min(1, Math.max(0, (st?.sig ?? 0) / 70));
  /** ★★ 12-14 a VibeServer TEF's deck text + unit (the web's: Adaptive NR's SNR in SNR, else the S-reading; BLANK with no
   *  reading). FM-DX: null — its dBf, as before. */
  const tefDeck = useMemo<{ label: string; unit: MeterUnit } | null>(() => {
    if (!st?.tef) return null;
    const tm = tefDeckMeter(st.sig, st.freqHz >= FMDX_AM_TOP, st.tef.link, st.tef.nrSnr);
    if (!tm.known) return { label: '', unit: 'smeter' };
    return Number.isFinite(tm.snr) ? { label: formatReading('snr', tm.snr), unit: 'snr' } : { label: formatReading('smeter', tm.hfDb), unit: 'smeter' };
  }, [st]);
  const cardFlag = st ? isoToFlag(countryOf(st)) : '';
  /* ★★★ BIG WINDOW → BIG DIAL + BIG LOGO (Stuart, 2026-10-04). Only the SPARE height of a WIDE window is handed
   *  out; a phone-sized window gets exactly today's sizes (fmdxLayout returns COMPACT, every scale 1). */
  /* ★★ THE FM-DX TUNER TOUR (Stuart, 2026-11-16: every screen gets one). Short overviews in the SDR tour's style —
   *  what the control is and what is in it, no manuals. AGENTS.md: every sentence was checked against THIS screen,
   *  not the waterfall screen's — here the cog is the MENU of this screen's own colours (TefLookSheet — 12-10; it was
   *  a Back key until then; since 12-12 it also holds TUNE WITH drums / keys and REPLAY THE TOUR, the old header's two
   *  buttons — there is NO header row any more: the name and ♥ are in the SERVERS chip's menu, the listener count is the
   *  deck's SHARED TUNER banner) and ‹ Back is the SERVERS chip under the dial, the frequency card HAS bookmarks and search
   *  since b102 (FreqModal's BOOKMARKS tab, device-only: no save to the server — discussion #80), the FM · MW · SW keys
   *  under the dial appear only on a server known to do AM (utils/fmdxBands.ts), the speaker opens the AUDIO sheet
   *  (record, recordings, NR + Adaptive on every server — 12-10; the Electric Notch on a VibeServer TEF) and the mode
   *  pill opens this screen's own DEMODULATOR sheet (Stereo, cEQ, iMS, ANTENNA). Re-read them when any of those places changes.
   *  ★ The dial and the station card live in a ScrollView, so their steps scroll it first — a target below the fold
   *    would be spotlit off the window. A target that does not measure (none drawn) falls back to a centred card. */
  const tunerTour = useCoachmarkTour([
    { id: 'dial', title: 'The tuning dial',
      body: 'This is the tuning dial. Tap it to tune, pinch to zoom into a busy part of the band, drag to move along it and double-tap to see the whole band again. Every station name you receive is written under the scale at its frequency, with a small mark for where the name came from: you, the server, RDS or the EiBi schedule. On a VibeServer TEF with a DX Log, the log marks local and distant stations, a distant station with no name is a pointer on the scale that fades as the catch gets older, the bars along the bottom show every channel’s signal from the last band scan, and the LOCAL, DX and BOTH keys choose which names show. On a server that can also tune MW and SW, FM, MW and SW keys appear under the dial; there your bookmarks, and the EiBi schedule if it is on this device, name the stations.',
      target: tourRef('fmdxDial'),
      onEnter: () => scrollRef.current?.scrollTo({ y: 0, animated: false }), enterDelay: 200 },
    { id: 'station', title: 'Station information',
      // ★★ 12-14 checked against the card (rdsPanel) and the side card (rdsDocked, a98f4eb8e: the RIGHT edge, › tucks, the SERVER
      //    box inside it); the RDS SIGNAL meter rides a TEF's rows only (RdsSignal reads rdsq), beside the lights on a wide card
      //    and by the station name on a phone; PI / TP / TA are the header's, not repeated in the readout (tefReadoutRows).
      body: 'This card shows the station you are tuned to: its PI code and country flag with the TP, TA and AF lights beside it, and the station logo on the right. When the station sends a RadioDNS programme picture, the logo shrinks and the picture slides in under it, the larger of the two (beside the PI on a phone). Under them is the ADVANCED RDS readout: signal, station name, programme type, radio text and more (on an FM-DX server the transmitter, on a VibeServer TEF the receiver\'s own detail such as multipath, clock time and BLER, and an RDS signal meter: beside the lights on a wide card, by the station name on a phone). The alternative frequencies at the bottom tune with a tap.' + (vt ? ' A line above the card says so when the receiver stops answering or its audio has a fault.' : '') + ' On a phone or a small window the card fills the room between the dial and the controls and its readings scroll inside it, and on a phone long radio text runs along one line instead of wrapping. On a phone on its side (a short, wide window) the whole card waits in the RDS tab at the bottom right' + (vt ? ', with the server\'s health inside it' : '') + ' — tap the tab to slide the card out, › to tuck it away.',
      target: tourRef('fmdxStation'),
      onEnter: () => scrollRef.current?.scrollTo({ y: Math.max(0, stationCardY.current - 14), animated: false }), enterDelay: 200 },
    { id: 'freq', title: 'Frequency and bookmarks',
      body: 'Tap the frequency to type one in directly. Its BOOKMARKS tab saves what you are tuned to on this device, for this server or for every server, and searches your bookmarks, the stations this dial has heard and, on MW and SW, the EiBi schedule.',
      target: tourRef('freqBox') },
    { id: 'mode', title: 'The demodulator menu',
      // ★ b103 a VibeServer TEF whose settings are the owner's draws no menu (tefLocked) — the card says so, not the menu.
      body: (tefLocked
        // ★★ 12-14 a VibeServer TEF's menu always holds its BANDWIDTH, DE-EMPHASIS and RF AGC rows (greyed, read-only, while the owner's)
        ? `Tap the mode to open its menu${(serverInfo?.antennas.length ?? 0) > 1 ? ' and choose the antenna' : ''}. On this VibeServer the receiver’s stereo, cEQ and iMS settings belong to the owner, so they are not in the menu, and its bandwidth, de-emphasis and RF AGC are shown greyed: you can see them but not change them.`
        : vt
        ? 'Tap the mode to open the demodulator menu: stereo or mono, the receiver’s cEQ and iMS, its BANDWIDTH (AUTO or one of its own filters), DE-EMPHASIS on FM (50 µs, 75 µs or off), its RF AGC (shown only, when the owner keeps it), and a choice of antenna where the server has more than one. Each key lights from what the receiver reports.'
        : 'Tap the mode to open the demodulator menu: stereo or mono, the server’s cEQ and iMS options, and a choice of antenna where the server has more than one.')
        // ★★ 12-11 the server's views moved INTO this menu (as on the web)
        + (serverKeys ? ` Its VIEWS row opens what this server keeps besides the tuner: ${[galleryAvail && 'GALLERY (what its decoders have received)', mapOffer && 'MAP (its live air and sea map)', dxLogAvail && 'DX LOG (the distant stations it has logged)'].filter(Boolean).join(', ')}.` : ''),
      target: tourRef('modeBtn') },
    { id: 'drum', title: 'Tune with the drum',
      // ★★ 12-12 FINE on the drum = a DOUBLE TAP (onVfoDelta's doubleTap; fineBySpeed FineLatch) — no setting in the menu any more
      body: 'Spin the drum to tune up and down by the step shown on the step button; tap that button to change the step. Double-tap the drum for fine tuning: a firmer thump, the drum flashes, and the step button flashes FINE and the fine step. Each click of the drum then tunes a tenth of the step, rounded to what the receiver can tune (10 kHz on a 100 kHz FM step, 1 kHz on MW and SW), both ways. It stays on while your thumb is on the drum, even resting, and goes back to the full step a few seconds after you lift it; double-tap again, or spin the drum fast, to end it sooner. SELECT on a game controller turns it on and off too. TUNE WITH at the top of the menu swaps the drum for tap keys and back. With the keys, FINE under the symbol between them (where the step has a finer one) makes them step the fine step until a few seconds pass with no tuning; it lights while it is on, and a tap turns it off.',
      target: tourRef('vfoDrum') },
    { id: 'audio', title: 'Audio',
      body: vt
        ? 'This is the audio menu. Record what you are hearing, keep up to a minute from before you pressed REC, and open your saved recordings. Noise reduction runs on this device; Adaptive NR follows the signal and eases off on strong stations. The Electric Notch takes out mains hum, and on LW, MW and SW AUTO NOTCH takes out a steady whistle.'
        : 'This is the audio menu. Record what you are hearing, keep up to a minute from before you pressed REC, and open your saved recordings. Noise reduction runs on this device; Adaptive NR follows the signal and eases off on strong stations.',
      target: tourRef('audioBtn') },
    { id: 'chat', title: 'One tuner, shared',
      body: 'Everyone on this server shares one tuner, so tuning moves it for every listener. The SHARED TUNER banner says whether anyone else is listening; if they are, ask in chat before you retune.',
      target: tourRef('chatBtn') },
    { id: 'menu', title: 'Your display',
      body: dxLogAvail
        ? 'This is the menu. TUNE WITH chooses the tuning drum or tap keys. Then your own colours for this screen: the VFO needle, the dial, local and distant station names, the band bars and how they are coloured, and the RDS readout. They are kept on this device. REPLAY THE TOUR at the bottom runs this tour again.'
        : 'This is the menu. TUNE WITH chooses the tuning drum or tap keys. Then your own colours for this screen: the VFO needle, the dial, the station names and the RDS readout. They are kept on this device. REPLAY THE TOUR at the bottom runs this tour again.',
      target: tourRef('menuBtn') },
    { id: 'servers', title: 'Back to the servers',
      body: 'The SERVERS button under the dial takes you back to the server list, and, where it can, lets you listen to a second server alongside this one. When the screen opens it glows in a bright colour for a few seconds so you can spot it, then tucks into a small tab at the edge of the screen; tap the tab to open it. Its menu starts with this server’s name, and its heart favourites the server.',
      target: tourRef('serversChip'),
      onEnter: () => scrollRef.current?.scrollTo({ y: 0, animated: false }), enterDelay: 200 },
  ], { storageKey: 'lsv_tour_fmdx_v2' });
  // Auto-start once on the first connection, as the SDR screen does: after the launch splash has cleared, and never
  // over the SHARED TUNER notice — that is a <Modal>, which the in-tree tour cannot draw above. The effect re-runs
  // when the notice is dismissed; maybeAutoStart's own guard keeps it to once.
  useEffect(() => {
    if (!connected || showNotice) return;
    let t: ReturnType<typeof setTimeout>;
    const unsub = splashBridge.whenDismissed(() => {
      t = setTimeout(() => {
        if (showNoticeRef.current || AppState.currentState !== 'active') return;
        tunerTour.maybeAutoStart();
      }, 1500);
    });
    return () => { unsub(); clearTimeout(t); };
    // eslint-disable-next-line react-hooks/exhaustive-deps
  }, [connected, showNotice]);

  /* ★★ 12-11 THE WEB IS THE SPECIFICATION (Stuart: "just match how the webclient handles it we have already designed and
   *  tested it") — tefUi.ts, lazy/tefRdsDock.ts, lazy/tefMarquee.ts, measured in a browser at 390×844, 844×390, 1000×480,
   *  1100×560 and 700×900:
   *   · SHORT, WIDE (≤ 500 tall AND ≥ 4:3 — tefUi mqShort): the station card + ADVANCED RDS, logos, programme art and AF
   *     live in the RDS SIDE CARD on the LEFT edge, its tab at the BOTTOM wearing the RDS mark, TUCKED by default; open, it
   *     slides over the dial and scrolls inside itself; ‹ (or a flick) tucks it back.
   *   · OTHERWISE, the analyser OFF (a window under 820 × 640 — tefUi layout() roomy): the view ENDS ABOVE the station strip
   *     and the deck (fitAboveDeck — the fault in Stuart's recording was the block sliding behind the ticker); the card
   *     FILLS the room under the dial (.tefSa[style*=none]~.tefRdsSec{flex-grow:1}) from a floor of the web's block height,
   *     its rows SCROLL INSIDE it (.tefRds{overflow-y:auto}); where dial + card do not fit, the page scrolls too.
   *   · A ROOMY window (analyser on): as before.
   *  The window decides, never the device. Half-open keeps its own fold rules. */
  const rdsDocked = winH > 0 && winH <= 500 && winW / winH >= 4 / 3;
  const rdsFill = !rdsDocked && !tabletop && winH > 0 && !(winW >= 820 && winH >= 640);
  /** the web's block floor: calc(clamp(90px,9vw,150px) + clamp(135px,15vw,240px) + 24px) */
  const rdsFloor = Math.round(Math.max(90, Math.min(150, winW * 0.09)) + Math.max(135, Math.min(240, winW * 0.15)) + 24);
  /** ★ the web's mqPhone (≤ 640 wide, lazy/tefMarquee.ts): RADIOTEXT / RT+ / LONG PS / NOW circle on one line */
  const rdsOneLine = winW > 0 && winW <= 640;
  /** what the floating deck + strip take from the scrolling view's own height (rdsFill: the view already ends above them) */
  const reserveIn = rdsFill ? 0 : deckReserve;
  /** ★★ 12-12 THE HEADER ROW'S HEIGHT GOES TO WHAT IS UNDER THE DIAL, NOT TO THE DIAL (Stuart: "with that header removed the
   *  dial can stay nice and big but we gain a little space to prevent scrolling"). The dial, the analyser and the card's
   *  scale are sized from the view as it was WITH the 46 pt header row (sizeH); the RDS block (rdsFill's flexGrow) and the
   *  page's scroll get the 46 pt. */
  const sizeH = scrollBox.h > 0 ? Math.max(0, scrollBox.h - HEADER_RECLAIMED) : 0;
  const lay = useMemo(() => fmdxLayout(
    scrollBox.w - padL - padR,
    sizeH - 14 - (14 + reserveIn),
  ), [scrollBox.w, sizeH, padL, padR, reserveIn]);
  /* ★★ 12-10 the dial's height grows to its names (the web's dialFit: rows · 16 + the foot + the strip), at least the old
   *  size (200 with a strip), at most half the view — never smaller than the big-window layout gave it. */
  dialWRef.current = Math.round(scrollBox.w);
  const dialStrip = viewBand === 'fm' && !!tefBandView ? (lay.dialH + 80 < 260 ? 80 : 100) : 0;
  const dialH = Math.max(lay.dialH, dialHeightFor(dialRows, 26, dialStrip, dialStrip ? 200 : 158,
                                                  // ★ the view's height as before (deck included) — the dial never shrinks for the phone fold
                                                  Math.max(lay.dialH, Math.floor(((sizeH || 600) + deckReserve - reserveIn) * 0.5))));
  /** how far the content under the dial steps in so the tucked tab (EDGE_TAB_W at the window's edge) never covers it */
  const chipInset = Math.max(0, EDGE_TAB_W + 4 - padL);
  /** the analyser's height: the web flexes 150–340 px — a phone 150, a tablet / Mac window more */
  /* ★★ 12-11 (Stuart: "the analyzer gets a shrink") — as the web's flex: 1 (150–340 px), the analyser takes what the rest leaves
   *  of the window. The rest = the content's height less the analyser's own (contentH from onContentSizeChange), so the
   *  sum never feeds back into itself. Before the first measure: the old share of the window. */
  const winDim = useWindowDimensions();
  const anaRoomy = winDim.width >= 820 && winDim.height >= 640;
  const [contentM, setContentM] = useState({ h: 0, ana: 0 });   // the content's height, and the analyser's share OF THAT layout
  const anaUsedRef = useRef(0);
  const anaGuess = Math.round(Math.max(150, Math.min(340, (sizeH || 600) * 0.24)));
  const anaRest = contentM.h > 0 ? contentM.h - contentM.ana : 0;
  const anaShown = connected && !paused && anaRoomy;
  const anaH = anaRest > 0 && sizeH > 0
    ? Math.round(Math.max(150, Math.min(340, sizeH - anaRest - 12))) : anaGuess;   // − the 12 pt gap above it
  anaUsedRef.current = anaShown ? anaH + 12 : 0;   // what THIS render puts in the column — read back on the next measure
  /** ★★ 12-11 THE WEB's RULE (tefUi.ts layout(): roomy = ≥ 820 × 640): the analyser only where the WINDOW has room — kept
   *  off phone-sized windows on purpose, so the RDS card is reached without scrolling (Stuart: "in phone mode the audio
   *  analysis needs to go like the web client"). The window decides, never the device: a narrowed Mac window drops it too. */
  const cs = lay.cardScale;
  const big = lay.logoBox !== LOGO_BOX_COMPACT;
  /** ★★ 12-11 the station card's shape (the web's .tefRdsSec): WIDE = readings left, logo + programme image stacked in a
   *  right column; narrow (a phone) = logo + image beside the PI lines, readings full width under. Sizes follow the card. */
  const card = useMemo(() => {
    /* ★★ 12-12 the card's OWN width: in the RDS side card (rdsDocked) it is the dock's (min(94 % of the window, 820), less
     *  its insets and 8 + 40 padding), not the scrolling view's — the wide / narrow choice and the column size follow it */
    const w = rdsDocked
      ? Math.max(0, Math.min(winW * 0.94, 820) - insets.left - 48 - 28)
      : Math.max(0, scrollBox.w - padL - padR - 28);
    const wide = w >= 560;
    /* ★★ 12-11 (Stuart: "you also have enough room to make the logo and Programme picture a bit bigger too") — the web's
     *  column, clamp(180px, 20vw, 320px) wide (tefUi .tefLogo / tefRadioVis .tefSide): 30 % of the card here, 150–320 pt.
     *  Its WIDTH follows the card only, never the readings, so it cannot feed back. A narrow (phone) card: the 68 pt logo
     *  beside the PI lines, and a 96 pt column for a picture. */
    const colW = wide ? Math.round(Math.max(150, Math.min(320, w * 0.3))) : 96;
    /* ★★★ 12-12 THE PICTURE IS THE BIG ONE (Stuart, Mac, Radio 2 + Pick of the Pops: "the app has the station logo and
     *  RadioVIS image the wrong way around size-wise; the station logo shrinks to accommodate the RadioVIS in the web
     *  client"). It was: the logo kept 55 % of the column (~176 pt) and the picture got what the READINGS' height left
     *  (cardMainH − logo), so a 320 pt column drew a 320 × 180 logo over a ~170 × 125 picture. Now the web's shares at every
     *  width (tefMediaCol): with a picture the logo shrinks to ≈ 0.47 × the column tall, the picture takes the column's full
     *  width up to 0.75 × tall (320 × 240 for a RadioVIS slide); with none the logo may fill the column. No readings cap —
     *  the web's .tefRdsSec is that height whatever the readings, and so is this column (colH, reserved either way). */
    const mc = tefMediaCol(colW);
    const logo = wide ? colW : LOGO_BOX_COMPACT;
    return { wide, logo, logoArt: mc.logoArtH, artH: mc.artH, colH: mc.colH, colW };
  }, [scrollBox.w, padL, padR, rdsDocked, winW, insets.left]);

  /* ★★ 12-14 THE RECEIVER'S FAULT LINE above the station card (a VibeServer TEF — the web's tefUi.ts ui.why, its words):
   *  "The TEF receiver is not answering" (or the server's reason) while the link is down, else "Audio: …" for the line-in. */
  const tefWhyEl = st?.tef?.why
    ? <Text style={styles.tefWhy} accessibilityRole="alert" accessibilityLiveRegion="polite">{st.tef.why}</Text>
    : null;
  const rdsPanel = (
        <View ref={tourRef('fmdxStation')} collapsable={false} style={[styles.panel, rdsFill && { flexGrow: 1, flexBasis: rdsFloor, minHeight: rdsFloor }]}
              onLayout={(e) => { stationCardY.current = e.nativeEvent.layout.y; }}>
        {/* ★★★ 12-11 THE WEB'S COMPACT BLOCK (Stuart: "the TEF screen in the app is wasting lots of space compared to the web
            client"): the logo is no longer a big box CENTRED between the PI and TP·TA·AF with the programme image centred
            under it, and the readings no longer sit in two half-width columns. As the web's .tefRdsSec: the readings flow
            densely on the left, the station logo and the RadioDNS programme image STACKED ON THE RIGHT beside them. A narrow
            (phone) card puts the logo and image beside the PI / TP·TA·AF lines instead and the readings full width under
            them. The dial, analyser and VU are untouched — the room comes out of this card only. */}
        {(() => {
          const pi = (
            <View style={[styles.idPiRow, big && { gap: Math.round(6 * cs) }]}>
              <RdsMark kind="plain" height={Math.round(15 * cs)} color={fp.vts.mark} glow={fp.vts.markGlow} />
              {!!cardFlag && <Text style={[styles.idFlag, big && { fontSize: Math.round(20 * cs) }]}>{cardFlag}</Text>}
              <Text style={[styles.idPi, big && { fontSize: Math.round(22 * cs) }]} numberOfLines={1} adjustsFontSizeToFit minimumFontScale={0.6}>
                <Text style={[styles.idPiLabel, big && { fontSize: Math.round(12 * cs) }]}>PI </Text>{st?.pi || '––––'}
                {/* ★★ 12-14 the PI's doubt ("??") here now the readout no longer repeats the PI (the web's header row) */}
                {!!st?.pi && (st?.tef?.piDoubt ?? 0) > 0 ? ' ' + '?'.repeat(Math.min(3, st!.tef!.piDoubt)) : ''}
              </Text>
            </View>
          );
          const rdsRows = vt ? ((backendRef.current as unknown as VibeTefAdapter | null)?.readoutRows?.() ?? []) : fmdxReadoutRows(st ?? null);
          const ann = (
            <View style={[styles.idAnn, big && { gap: Math.round(6 * cs) }]}>
              {(['TP', 'TA', 'AF'] as const).map(nm => (
                <AnnunciatorLegend key={nm} name={nm} height={Math.round(12 * cs)} kind="plain"
                  color={fp.vts.core} glow={fp.vts.glow} ghost={rgba(fp.vts.rgb, 0.16)}
                  lit={nm === 'TP' ? !!st?.tp : nm === 'TA' ? !!st?.ta : (st?.af?.length ?? 0) > 0} />
              ))}
              {/* ★★ 12-11 the RDS SIGNAL meter rides with the lights, beside the PI, on a WIDE card (Stuart); a phone keeps it in the readout ("in phone mode the RDS block layout is correct") */}
              {card.wide && <RdsSignal rows={rdsRows} keyColor={theme.unitColor} font={theme.font} />}
            </View>
          );
          // ★ the logo gives way (smaller) while a programme image shows beside it, as the web's does.
          //   ★★ 12-11 SIDE BY SIDE on a wide card too (were stacked): logo over art stood taller than the readings and pushed a
          //   14" Mac into scrolling (Stuart: "all the iPads are smaller") — now the pair is one logo high, two equal squares.
          // ★★★ 12-11 (later) STACKED AGAIN, AS THE WEB (Stuart: "the analyzer gets a shrink then the radioDNS image can come in
          //   underneath the logo like it does on the web"): the logo shrinks and the programme image comes in under it; the
          //   analyser flexes to what is left (anaFit), so the window still holds it all. A phone stacks too — it scrolls anyway.
          const logoSz = progArt ? card.logoArt : card.logo;
          /* ★★★ 12-12 ONE COLUMN (Stuart, the Mac at a wide window: "the radiodns programme info and logo are misaligned" —
           *  the shrunk logo was a small square at the right while the picture sat centred in a wider box under it). As the
           *  web's .tefRdsSec: the logo's frame keeps the COLUMN's width while a programme picture shows (its height shrinks,
           *  the logo centred in it — .tefLogo width:clamp(…) object-fit:contain) and the picture under it is fitted to that
           *  same width and right edge (ProgArt). Without a picture the logo is the square it always was. */
          const logoW = progArt ? card.colW : logoSz;
          /* ★★★ 12-12 with no picture a wide card's logo may fill the whole column (the web's .tefLogo height = both slots
           *  + the gap), its own shape; with one it is held to the small slot (card.logoArt) and the picture is the big one */
          const lFit = progArtFit(logoAr, logoW, progArt || !card.wide ? logoSz : card.colH);
          const logoEl = (
            /* ★★★ 12-12 NO FRAME (Stuart: "the station logo has a frame around it but the radio DNS doesnt … either remove the
             *  frame from the logo or apply it to both so they match"). The web frames NEITHER: .tefLogo has "no panel of its
             *  own" (12-08), only a 6 px radius, and .tefProg the same 6 px radius. So the logo's panel + border go, and both
             *  images get the 6 pt radius (ProgArt too) — every layout: wide card, phone card, side card (one rdsPanel). */
            /* ★★ 12-12 and FITTED to the logo's own shape (Stuart's R2 88.6: a wide logo letterboxed in a square with dark bands
             *  above and below), RIGHT-aligned in the column like the programme picture under it — one right edge. */
            <View style={[styles.idLogoBare, { width: logoW, height: logo ? lFit.h : logoSz }]}>
              {logo
                ? <Image source={{ uri: logo }} style={{ width: lFit.w, height: lFit.h, borderRadius: 6 }} resizeMode="contain" {...LOGO_DECODE}
                    onLoad={(e) => { const src = e?.nativeEvent?.source; if (src && src.width > 0 && src.height > 0) setLogoAr(src.width / src.height); }} />
                : <Text style={[styles.monogram, { fontSize: Math.round(22 * logoSz / LOGO_BOX_COMPACT) }]} numberOfLines={1} adjustsFontSizeToFit>{(psAsName(st?.ps) || '··').slice(0, 3).toUpperCase()}</Text>}
            </View>
          );
          const media = (
            <View style={[styles.cardMediaCol, card.wide && { minHeight: card.colH }]}>
              {logoEl}
              <ProgArt prog={vt ? (st?.piSure ? st.prog : null) : fmdxProg} artSize={card.colW} artH={card.artH} onArt={setProgArt} />
            </View>
          );
          const readout = (<>
            <Text style={[styles.metaLabel, { marginTop: 8 }]}>ADVANCED RDS</Text>
            <AdvRdsReadout
              rows={rdsRows} meter={!card.wide} oneLine={rdsOneLine}
              prog={vt ? (st?.piSure ? st.prog : null) : fmdxProg}
              psRgb={lookRgb(look.ps)} npRgb={lookRgb(look.np)} rtRgb={lookRgb(look.rt)}
              keyColor={theme.unitColor} valColor={theme.btnActiveText} font={theme.font} />
            {/* Alternative frequencies — tap to tune (same station elsewhere) */}
            {!!st?.af?.length && (<>
              <Text style={[styles.metaLabel, { marginTop: 10 }]}>AF · TAP TO TUNE</Text>
              <View style={styles.afRow}>
                {st.af.map((h, i) => (
                  <TouchableOpacity key={`${h}-${i}`} style={styles.afChip} onPress={() => onConfirmFreq(h)} activeOpacity={0.7}>
                    <Text style={styles.afChipTxt}>{(h / 1e6).toFixed(1)}</Text>
                  </TouchableOpacity>
                ))}
              </View>
            </>)}
          </>);
          // ★★ 12-11 the web's .tefRds{overflow-y:auto}: the rows scroll INSIDE the card (rdsFill)
          const readBox = rdsFill
            ? <ScrollView style={{ flex: 1 }} nestedScrollEnabled showsVerticalScrollIndicator>{readout}</ScrollView>
            : readout;
          return card.wide ? (
            <View style={[styles.cardRow, rdsFill && { flex: 1, alignItems: 'stretch' }]}>
              <View style={styles.cardMain}>
                <View style={[styles.idLine, { justifyContent: 'flex-start', columnGap: 22 }]}>{pi}{ann}</View>
                {readBox}
              </View>
              {media}
            </View>
          ) : (<>
            <View style={styles.cardRow}>
              <View style={[styles.cardMain, { gap: 6 }]}>{pi}{ann}</View>
              {media}
            </View>
            {readBox}
          </>);
        })()}
        </View>
  );
  /* ★★ 12-12 THE STEREO RINGS (Stuart: "stereo icon missing in the app" — Horizon 104.7 on the VibeServer TEF: the web's lit,
   *  the app's dark). On a VibeServer TEF the web lights them from the MEASURED audio as well as the pilot (the DP-666's
   *  firmware stopped reporting its pilot): utils/tefStereo.ts, the web's tefStereoLit rule for rule. FM-DX: its `st`. Dark
   *  off FM and under forced mono (the listener's on FM-DX, the server's on a TEF). */
  const fmStereo = useMeasuredStereo({
    active: connected && !paused, freqHz: st?.freqHz ?? 0, fm: curBand === 'fm', forcedMono, vibeTef: !!vt,
    pilot: !!st?.stereo, carrier: carrierOk(st?.sig ?? -99, st?.usn, st?.carrier),
  });
  return (
    <SafeAreaView ref={screenHl.rootRef as any} style={styles.root} edges={['top']}>
      {screenHl.ring}
      {/* ★★ 12-12 NO HEADER ROW (Stuart: "the header is no longer needed — the heart is in the servers chip, the users is in
          the status bar (You+1) the Keys/Drums and the ? can move to the cog"). The server's name and ♥ are in the SERVERS
          chip's menu, the listener count is the deck's SHARED TUNER banner (both TEF kinds), DRUMS / KEYS and the tour are
          in the cog's MENU (TefLookSheet). The dial starts at the top of the safe area. */}

      {/* ★★ V12 THE BACKGROUND SERVER'S CARD — as on the receiver screen, at the top of the content. */}
      {!!dualMyId && dualShape.phase === 'paired' && (
        <DualServerCard myId={dualMyId} top={headerBottom + (paused ? 40 : 0)} onSwap={onDualSwap} />
      )}

      {/* Power-saving pause: FM-DX disconnects (frees the shared tuner) — mirror the
          other backends' "PAUSED — TAP TO RECONNECT" pill (▶ or a tap resumes). */}
      {paused && (
        <TouchableOpacity style={[styles.pausedBanner, { top: headerBottom }]}
          onPress={resumeFromPause} activeOpacity={0.85}>
          <Text style={styles.pausedBannerText}>⏸ PAUSED — TAP TO RECONNECT</Text>
        </TouchableOpacity>
      )}

      {/* ★ Half-open: the scroll ends 8 pt above the fold (the deck and the strip are in the bottom half). */}
      <Animated.ScrollView ref={scrollRef as any} style={[{ flex: 1, marginTop: topClear.top }, tabletop && { marginBottom: winH - tableFold!.y + 8 },
                                                        rdsFill && { marginBottom: deckReserve }]}
        scrollEventThrottle={16}
        onScroll={Animated.event([{ nativeEvent: { contentOffset: { y: scrollY } } }], { useNativeDriver: true })}
        onLayout={(e) => { const { width, height, y } = e.nativeEvent.layout;
          setScrollTop(y);
          setScrollBox(b => (b.w === width && b.h === height ? b : { w: width, h: height })); }}
        onContentSizeChange={(_w, h) => { const m = { h: Math.round(h), ana: anaUsedRef.current };
          setContentM((p) => (p.h === m.h && p.ana === m.ana ? p : m)); }}
        contentContainerStyle={{ paddingTop: 14, paddingBottom: 14 + (rdsFill ? 0 : deckReserve - tailCredit), paddingLeft: padL, paddingRight: padR, gap: 12,
                                 ...(rdsFill ? { flexGrow: 1 } : null) }}>
        {error && <Text style={styles.err}>{error}</Text>}

        {/* Vintage tuning dial — every RDS name we decode is pinned to its freq */}
        <View ref={tourRef('fmdxDial')} collapsable={false}
              onLayout={(e) => { const { y, height } = e.nativeEvent.layout; setDialBottom(Math.round(y + height)); }}>
        {viewBand === 'fm' || !bandRangeOf(viewBand) ? (
        <FmdxDial
          freqHz={displayFreq}
          loHz={fmLo}
          hiHz={fmHi}
          items={dialItems}
          onTune={onDialTune}
          theme={theme}
          ink={dialInk}
          view={dialView}
          onViewChange={setDialView}
          height={dialH}
          scale={lay.dialScale}
          bars={tefBandView?.bars}
          barStepHz={100_000}
          barRgb={lookRgb(look.bar) ?? hexToRgbStr(TEF_BAR_DEFAULT)!}
          barMode={look.barMode}
          barLut={barLut}
          foot={tefBandView?.foot}
          dxStatus={dxStatus}
          dxShow={look.dxShow}
          onDxShow={onDxShow}
          dialRgb={lookRgb(look.dial)}
          stnRgb={lookRgb(look.stn)}
          needleRgb={lookRgb(look.needle)}
          dxRgb={lookRgb(look.dx)}
          bandLabel={fmLo < 76e6 && fmHi <= 76e6 ? 'OIRT' : 'FM'}
          bwKhz={st?.bwKhz}
          onWantRows={onWantRows}
        />
        ) : (
        /* ★★ The MW / SW dial (discussion #80): your bookmarks and EiBi's stations on air now are its names. A separate
           element (key) so its gestures and zoom are its own, not the FM dial's carried across. */
        <FmdxDial
          key={viewBand}
          freqHz={displayFreq}
          loHz={bandRangeOf(viewBand)!.lo}
          hiHz={bandRangeOf(viewBand)!.hi}
          items={dialItems}
          onTune={onDialTune}
          theme={theme}
          ink={dialInk}
          view={amViews[viewBand] ?? bandRangeOf(viewBand)!}
          onViewChange={onAmViewChange}
          height={dialH}
          dialRgb={lookRgb(look.dial)}
          stnRgb={lookRgb(look.stn)}
          needleRgb={lookRgb(look.needle)}
          bandLabel={viewBand.toUpperCase()}
          onWantRows={onWantRows}
          scale={lay.dialScale}
          minSpan={MIN_SPAN[viewBand]}
          matchHz={2_500}
          khz={viewBand === 'mw'}
        />
        )}
        </View>
        {/* ★★ 12-10 everything under the dial steps clear of the SERVERS chip's edge tab (it sits at the dial's foot) */}
        <View style={[{ marginLeft: chipInset, gap: 12 }, rdsFill && { flexGrow: 1 }]}>
        {/* ★★ 12-10 THE HI-FI ANALYSER + L/R METERS (the web's, under the dial — Stuart: the vintage hi-fi IS the appeal; never
            shrunk): what you hear, palette coloured, on both FM screens */}
        {anaShown && <HifiAnalyser height={anaH} lut={anaLut} ink={lookRgb(look.dial) ?? dialInk ?? '0,230,0'} />}
        {/* ★★ 12-08 the snapshot's footnote: how old the DX scan is, or the time it was made once an hour old */}
        {/* ★ 12-10 the footnote is drawn inside the dial's strip now (the web's foot line) */}

        {/* ★★ BAND KEYS — FM · MW · SW — only where this server is known to do AM (utils/fmdxBands.ts: its limit, a
            sighting, or a TEF / XDR with no limit). Absent everywhere else: never a key that tunes nowhere. They turn the
            DIAL to that band; the shared tuner moves only when you tune on it. */}
        {amOffered && (
          <View style={styles.bandRow}>
            {(['fm', 'mw', 'sw'] as const).filter((b) => b === 'fm' || !!bandRangeOf(b)).map((b) => (
              <TouchableOpacity key={b}
                ref={screenNavRef(`fmdxBand_${b}`, () => { setViewBand(b); setBandNote(null); })}
                style={[styles.bandChip, viewBand === b && styles.bandChipOn]}
                onPress={() => { setViewBand(b); setBandNote(null); }}
                accessibilityLabel={`Show the ${b.toUpperCase()} dial`}
                activeOpacity={0.7}>
                <Text style={[styles.bandChipText, viewBand === b && styles.bandChipTextOn]}>{b.toUpperCase()}</Text>
              </TouchableOpacity>
            ))}
            {viewBand !== curBand && (
              <Text style={styles.bandNote}>Tuned to {fmtFmdxFreq(displayFreq)} · tap the dial to tune here</Text>
            )}
          </View>
        )}

        {/* Band extent. Absent entirely on a normal server — the dial reads
            87.5–108 as it always has. It appears only once the dial has GROWN,
            to say how far it grew and to offer the way back. */}
        {((extendedAvail && viewBand === 'fm') || !!bandNote) && (
          <View style={styles.bandRow}>
            {extendedAvail && viewBand === 'fm' && (
              <TouchableOpacity
                style={[styles.bandChip, styles.bandChipOn]}
                onPress={() => { setDialCollapsed(v => !v); setBandNote(null); }}
                activeOpacity={0.7}
              >
                {/* ★ The chip states where the dial IS and offers the other option — so it is
                    never a promise it cannot keep, whichever way round it is. */}
                <Text style={[styles.bandChipText, styles.bandChipTextOn]}>
                  {dialCollapsed
                    ? `87.5–108 · TAP FOR ${(fmLoFull / 1e6).toFixed(1)}`
                    : `EXTENDED · ${(fmLoFull / 1e6).toFixed(1)}–108 · TAP FOR 87.5`}
                </Text>
              </TouchableOpacity>
            )}
            {!!bandNote && <Text style={styles.bandNote}>{bandNote}</Text>}
          </View>
        )}

        {/* PI (signal reading lives under the mode label; station name + RDS
            RadioText moved to the VTS strip above the island) */}
        {/* ★★ THE STATION CARD (Stuart, 2026-10-03: "that PI Code box is rather empty and bleak"): what a phone's
            portrait strip has no room for lives here — RDS mark, flag and PI on the left, the station's logo CENTRED,
            TP · TA · AF on the right. The two sides are equal flex columns, so the logo sits on the card's centre
            whatever either side holds. Shown in landscape too (the strip keeps its own icons there). */}
        {/* ★★★ 103-2 ONE CARD, BOTH SOURCES (Stuart 12-07: "the station logo can then sit in the advanced RDS like it does in
            the web client … same layout between FM-DX and VibeServer TEF just with different fields"): the station row
            (RDS mark · flag · PI | logo | TP TA AF) heads the ADVANCED RDS readout, then the AF keys — one box. A TEF
            fills the receiver's rows (tefReadoutRows), an FM-DX server its transmitter rows (fmdxReadoutRows). */}
        {!rdsDocked && tefWhyEl}
        {!rdsDocked && rdsPanel}

        {/* ★★ 12-11 THE TAIL (aerial · SERVER box · GALLERY / DX LOG) sits in the room BESIDE the deck, so the scroll does not
         *  reserve the deck's whole height under it (Stuart, Mac: "still triggering scrolling even though everything is actually
         *  fitting") — tailCredit below. One box so its size is known; the same 12 pt gaps as before. */}
        <View ref={tailRef} collapsable={false} style={{ gap: 12, alignSelf: 'flex-start' }}
          onLayout={() => tailRef.current?.measureInWindow((x, _y, width, height) => {
            const r = { right: Math.round(x + width), h: Math.round(height) };
            setTailBox((p) => (p.right === r.right && p.h === r.h ? p : r)); })}>
        {!!vt && !!aerial && (
          <Text style={styles.bandNote} numberOfLines={2}>{`\u2191 ${aerial}`}</Text>
        )}

        {/* ★★ 12-10 the web's SERVER box: health and, on a timed receiver, the time left (a VibeServer TEF only) */}
        {!!vt && !rdsDocked && <TefServerBox health={health} endsAt={sessionEndsAt} limitSoft={limitSoft} keyColor={theme.sectionColor} font={theme.font} />}

        {/* ★★ 12-11 GALLERY · MAP · DX LOG moved to the DEMODULATOR menu's VIEWS row (as the web) — Stuart: here they did not respond */}
        </View>

        {!connected && !error && (
          paused
            ? <View style={{ alignItems: 'center', padding: 20, gap: 6 }}>
                <Text style={{ fontSize: 30 }}>⏸</Text>
                <Text style={{ color: theme.btnText, fontFamily: theme.font, fontSize: 15, opacity: 0.8 }}>Paused — press ▶ to resume</Text>
              </View>
            : <View style={{ alignItems: 'center', padding: 20 }}><ActivityIndicator color={theme.btnActiveText} /></View>
        )}
        </View>
      </Animated.ScrollView>

      {/* ★★ 12-11 THE RDS SIDE CARD (rdsDocked): open = the card over the dial; tucked = its tab, bottom. ★★★ b104 (Stuart 12-13:
          "the servers chip is where the RDS chip is now … move the RDS to the right … the screens are identical between app and web
          client") on the RIGHT edge — the left is the Servers chip's — with the SERVER box inside it, as the web's card. */}
      {rdsDocked && (
        <View pointerEvents="box-none" style={[StyleSheet.absoluteFill, { zIndex: 60 }]}>
          {rdsOut ? (
            <View style={{ position: 'absolute', right: 0, top: scrollTop + 8, bottom: deckReserve + 8, width: Math.min(winW * 0.94, 820),
                           backgroundColor: theme.barBg, borderColor: theme.barBorder, borderWidth: 1, borderRightWidth: 0,
                           borderTopLeftRadius: 14, borderBottomLeftRadius: 14, paddingRight: insets.right, overflow: 'hidden' }}>
              <ScrollView contentContainerStyle={{ padding: 8, paddingLeft: 40, gap: 12 }}>
                {tefWhyEl}
                {rdsPanel}
                {!!vt && <TefServerBox health={health} endsAt={sessionEndsAt} limitSoft={limitSoft} keyColor={theme.sectionColor} font={theme.font} />}
              </ScrollView>
              <TouchableOpacity onPress={() => setRdsOut(false)} accessibilityRole="button" accessibilityLabel="Tuck the RDS card away"
                                hitSlop={{ top: 10, bottom: 10, left: 10, right: 10 }}
                                style={{ position: 'absolute', left: 8, top: 8, width: 28, height: 28, alignItems: 'center', justifyContent: 'center' }}>
                <Text style={{ color: theme.btnActiveText, fontSize: 20, fontWeight: 'bold' }}>›</Text>
              </TouchableOpacity>
            </View>
          ) : (
            <TouchableOpacity onPress={() => setRdsOut(true)} accessibilityRole="button" accessibilityLabel="RDS — open the station and advanced RDS card"
                              style={{ position: 'absolute', right: 0, bottom: deckReserve + 8, height: 60, width: 50 + insets.right, paddingRight: insets.right,
                                       backgroundColor: theme.barBg, borderColor: theme.barBorder, borderWidth: 1, borderRightWidth: 0,
                                       borderTopLeftRadius: 10, borderBottomLeftRadius: 10, alignItems: 'center', justifyContent: 'center' }}>
              <RdsMark kind="plain" height={16} color={fp.vts.mark} glow={fp.vts.markGlow} />
            </TouchableOpacity>
          )}
        </View>
      )}

      {/* ★★ 12-10 THE SERVERS CHIP (Stuart): ‹ Back to the server list, favourite, default, a 2nd server — the waterfall
          screen's own chip. It STARTS as the full button and tucks to its edge tab after ~4 s (useServersChipAutoTuck);
          it sits just under the dial's foot and rides the scroll, so neither the button nor the tab ever covers the dial's
          names, pointers or band strip; the content beside it is inset (chipInset). Hidden once scrolled above the view. */}
      {dialBottom > 0 && (
        <Animated.View pointerEvents="box-none" style={[StyleSheet.absoluteFill, {
          zIndex: 50,
          transform: [{ translateY: Animated.multiply(scrollY, -1) }],
          opacity: scrollY.interpolate({ inputRange: [0, Math.max(1, dialBottom + 6 - 8)], outputRange: [1, 0], extrapolate: 'clamp' }),
        }]}>
          <ServersChip
            top={scrollTop + dialBottom + 6}
            left={padL}
            serverName={instanceName ?? baseUrl}
            isFavourite={isFavourite}
            isDefault={isDefault}
            canFavourite
            onBack={leaveTuner}
            onToggleFavourite={onToggleFavourite}
            onSetDefault={vt ? onSetDefault : undefined}
            onListenSecond={offerSecond ? onListenSecond : undefined}
            otherName={dualBg?.name}
            onStopOther={dualBg ? stopBackground : undefined}
            compact={chipTuck.compact}
            breathe={chipTuck.breathe}
            onExpandedChange={chipTuck.onExpandedChange}
            navId="tunerServers"
            anchorRef={tourRef('serversChip') as any}
          />
        </Animated.View>
      )}
      <TefLookSheet visible={lookOpen} onClose={() => setLookOpen(false)} look={look} onLook={onLook}
        bars={!!vt && dxLogAvail} dx={!!vt && dxLogAvail} theme={theme}
        defaults={{ bar: TEF_BAR_DEFAULT, needle: TEF_NEEDLE_DEFAULT }}
        /* ★★ 12-12 the old header's DRUMS / KEYS and ? (Stuart: "the Keys/Drums and the ? can move to the cog") */
        vfoKeys={vfoKeys} onToggleKeys={toggleKeys}
        onTour={() => { setLookOpen(false); setTimeout(() => tunerTour.restart(), 350); }} />

      {/* VTS + control island float absolutely over the scroll content — the SDR
          controls were built to overlay a fixed-fill area, not sit in flex flow
          (which was clipping the island to 59px). onLayout feeds the ScrollView's
          bottom padding so nothing hides behind them. */}
      {/* ★ The station strip — the app's VTS, floating just above the island exactly as on the SDR screen. */}
      {/* ★★ b103 a VibeServer TEF: "Outside this antenna's range" / the owner's filters, just above the station strip. */}
      {!!vt && !!antBands && (
        <AntennaBandNotice hz={displayFreq} bands={antBands}
          port={serverInfo?.antennas.find((a) => a.id === st?.ant)?.name ?? null}
          bottom={deckBottom + bottomH + 8 + (vtsH ? vtsH + 6 : 0)} />
      )}
      <VTSBar notif={vtsNotif} bottom={deckBottom + bottomH + 8} serverType="fmdx" onHeight={setVtsH}
        freqLabel={curBand === 'fm' ? `${(displayFreq / 1e6).toFixed(3)} MHz` : fmtFmdxFreq(displayFreq)} />
      <Animated.View
        onLayout={(e) => {
          const { y, height } = e.nativeEvent.layout;
          setBottomH(height);
          setDeckY(y);
          // ★ Half-open: the deck and the strip above it must fit below the fold — else lay the deck out smaller.
          if (tabletop) {
            const room = winH - halfTop - deckBottom - (vtsH ? vtsH + 8 : 0);
            if (height > room + 0.5) setHalfDeckK((k) => Math.max(0.5, Math.floor(k * (room / height) * 100) / 100));
          }
        }}
        /* The app's real control island — wrapped like SDRScreen's pillWrap: 8 pt each side, `deckBottom` from the
           bottom (the safe area + 8; lifted above a camera; lower in folded landscape), the bar's own bottomInset 0 so
           its rounded corners are not clipped. REACH (the folded front screen): the left edge travels right. */
        style={{
          position: 'absolute', right: 8, bottom: deckBottom,
          left: frontScreen ? deckReach.progress.interpolate({ inputRange: [0, 1], outputRange: [8, 8 + Math.round(winW * REACH_SHARE)] }) : 8,
        }}
      >
      <UiWindowOverride.Provider value={halfDeckWin}>
      <ControlsBar
        onDeckBox={setDeckBox}
        /* ★★★ REACH (iPhone Duo, folded front screen in portrait): the SHRINK / EXPAND key between the drums. */
        reachToggle={frontScreen ? reachToggle : undefined}
        frequency={displayFreq}
        mode={curMode}
        step={step}
        connected={connected}
        meterBus={meterBus}
        signalActive={connected}
        fmStereo={fmStereo}
        freqUnit="mhz"
        bottomInset={0}
        onVfoDelta={onVfoDelta}
        fineStep={fineOn && fineOffered ? tefFineHz : null}
        /* ★★ 12-12 the FINE key between the ‹ › tune keys (KEYS) — the waterfall screen's, the web's #mFineKey */
        vfoFine={fineOffered ? fineKey : null}
        onBwDelta={onDialZoom}
        onMode={() => {}}
        onStep={chooseStep}
        /* ★★ 12-10 the MENU (Stuart): this screen's own DISPLAY customisation — back to the servers is the SERVERS chip now */
        onMenu={() => setLookOpen(true)}
        onChat={openChat}
        onAudio={() => setAudioSheetOpen(true)}
        isRecording={isRecording}
        recSeconds={recSeconds}
        onFreqTap={() => setFreqModalOpen(true)}
        /* ★ On MW / SW the sheet holds only the antenna choice — no antennas, no sheet (a mode key that opens an empty
           box is a dead control). */
        onModeTap={(curBand === 'fm' && !tefLocked) || (serverInfo?.antennas.length ?? 0) > 1 || serverKeys || (!!vt && !!st?.tef) ? () => setDemodOpen(true) : undefined}
        chatUnread={chatUnread}
        instanceHost={instanceName ?? 'FM-DX'}
        vfoNoInertia
        stepList={bandSteps}
        vfoKeys={vfoKeys}
        zoomKeys={zoomKeys}
        // ★ WITHOUT THESE THE KEYS RENDER AND DO NOTHING. ControlsBar falls back to
        // `onStep={onVfoStep ?? noStep}` — a SILENT no-op, so a screen that turns the
        // keys on but forgets the handlers looks exactly like working hardware that
        // ignores you. The drums were wired (onVfoDelta/onBwDelta) and the keys were
        // not: the failure mode this screen keeps hitting, per the standing rule that
        // anything added to SDRScreen needs a conscious decision about TunerScreen.
        onVfoStep={stepTune}
        onZoomStep={onZoomKeyStep}
        onZoomSweep={onZoomKeySweep}
        meterLabel={tefDeck ? tefDeck.label : st ? `${Math.round(st.sig)} dBf` : ''}
        meterUnitOverride={tefDeck?.unit}
        dspNr={tefNrOn}
        dspAn={!!vt && curBand !== 'fm' && tefNotch}
        /* ★★★ 12-12 WITHOUT THIS THE BADGE NEVER SHOWS ON FM (Stuart on 627, both TEF kinds: "the NRxx indicator still isn't
         *  there"; on his TEF it showed "for about a second"). ControlsBar hides NR/NB/AN on mode 'wfm' (the SDR screen's
         *  broadcast-FM rule); this screen's mode is 'wfm' on FM — the badge lived only while the dial was still 0 Hz
         *  (fmdxBandOf → MW → 'am'). Here NR is the listener's own choice and the web's TEF row shows it. */
        dspOnBroadcastFm
        freqFormat={(hz) => (hz / 1e6).toFixed(3)}
        /* ★ The FM tuner screen's own fixed Nixie row: 3 tubes + bulb + 3, MHz (faceplates §7). */
        tubeLayout="fm"
        /* ★★ THE SHARED TUNER BANNER, FM-DX EDITION (Stuart, 2026-09-22): "Shared Tuner - Ask
         *  Before Tuning (You+1)". The server's `users` includes us. Trusted cautiously: 0 means
         *  the server has not said, so no banner rather than a false "free to tune". */
        sharedDial={st && st.users > 0 && !paused
          ? { listeners: st.users, max: 0, alone: st.users <= 1, tuning: '', youPlus: true }
          : null}
      />
      </UiWindowOverride.Provider>
      </Animated.View>

      {/* First-connect shared-tuner notice */}
      <Modal visible={showNotice} transparent animationType="fade" onRequestClose={dismissNotice}>
        <View style={styles.noticeBackdrop}>
          <View style={styles.noticeCard}>
            <Text style={styles.noticeTitle}>SHARED TUNER</Text>
            <Text style={styles.noticeBody}>
              This is one radio shared by everyone connected — <Text style={styles.noticeBold}>tuning changes the frequency for all listeners</Text>.
            </Text>
            <Text style={styles.noticeItem}>💬  Please ask in chat before you retune.</Text>
            <Text style={styles.noticeItem}>🔒  Lock-screen / headphone skip is disabled here, so you can't retune everyone by accident.</Text>
            <Text style={styles.noticeItem}>👤  The counter at the top shows how many people are listening.</Text>
            {/* ★ Ringed while a keyboard is in use, so it is visibly the thing a key will
                press — the notice is modal, so this is the only target on screen. */}
            <TouchableOpacity
              style={[styles.noticeBtn, kbInUse && { borderColor: focusC.ring, borderWidth: 2 }]}
              onPress={dismissNotice}>
              <Text style={styles.noticeBtnTxt}>
                {kbInUse ? 'GOT IT  ·  press enter' : 'GOT IT'}
              </Text>
            </TouchableOpacity>
          </View>
        </View>
      </Modal>

      {/* Demodulator options sheet (mode-pill tap) — mono/stereo, cEQ, iMS, antenna */}
      <Modal visible={demodOpen} transparent animationType="fade" onRequestClose={() => setDemodOpen(false)}>
        <Pressable style={styles.sheetBackdrop} onPress={() => setDemodOpen(false)}>
          <Pressable style={[styles.sheet, { maxHeight: '90%' }]} onPress={() => {}}>
            <Text style={styles.sheetTitle}>DEMODULATOR</Text>
            {/* ★★ 12-14 scrolls when a TEF's rows (16 FM filters, de-emphasis, RF AGC) are taller than a phone on its side */}
            <ScrollView style={{ flexGrow: 0 }} contentContainerStyle={{ gap: 8 }}>
            {curBand === 'fm' && !tefLocked && (<>
            <OptToggle label="Stereo" on={!forcedMono} styles={styles} navOn={kbInUse && demodIdx === 0}
              onPress={() => { const m = !forcedMono; setForcedMono(m); (backendRef.current as any)?.forceMono?.(m); }} />
            <OptToggle label="cEQ" on={!!st?.eq} styles={styles} navOn={kbInUse && demodIdx === 1}
              onPress={() => (backendRef.current as any)?.setEq?.(!st?.eq)} />
            <OptToggle label="iMS" on={!!st?.ims} styles={styles} navOn={kbInUse && demodIdx === 2}
              onPress={() => (backendRef.current as any)?.setIms?.(!st?.ims)} />
            </>)}
            {/* ★★ 12-14 A VIBESERVER TEF's OWN CONTROLS (the web's tefBwRow in the mode menu + renderControls in SDR HARDWARE):
                BANDWIDTH (AUTO on FM + the receiver's filters), DE-EMPHASIS 50 / 75 / OFF (FM), RF AGC. Lit by the receiver's
                report, never by the tap; on a dial whose settings are the owner's (tefHw) they show the state greyed, as the
                web's; the RF AGC is the owner's unless the server says otherwise (tefAgc) — then it is a reading. */}
            {!!vt && !!st?.tef && (() => {
              const tb = backendRef.current as unknown as VibeTefAdapter | null;
              const key = (id: string, label: string, on: boolean, locked: boolean, a11y: string, run: () => void) => (
                <TouchableOpacity key={id} disabled={locked} onPress={run} accessibilityRole="button" accessibilityLabel={a11y}
                  accessibilityState={{ selected: on, disabled: locked }} accessibilityHint={locked ? 'Owner only' : undefined}
                  style={[styles.antBtn, on && styles.antBtnOn, locked && { opacity: 0.45 },
                          /* nav-registered: demodNav(id) — the sheet's pad / keyboard highlight (demodActions) */
                          demodNav(id) && { borderColor: focusC.ring, borderWidth: 2 }]}>
                  <Text style={[styles.antBtnTxt, on && styles.antBtnTxtOn]} numberOfLines={1}>{label}</Text>
                </TouchableOpacity>
              );
              const fm = curBand === 'fm';
              const agc = tefAgcLabels(fm);
              return (<>
                {tefBw.length > 0 && (
                  <View style={{ marginTop: 6 }}>
                    <Text style={styles.sheetLabel}>BANDWIDTH</Text>
                    <View style={styles.antRow}>
                      {tefBw.map((k) => key(`bw${k.w}`, k.label, tefBwLit === k.w, tefLocked,
                        k.w === 0 ? 'Bandwidth AUTO: the tuner chooses its width station by station' : `Bandwidth ${k.label} kilohertz filter`,
                        () => tb?.setBw(k.w)))}
                    </View>
                  </View>
                )}
                {fm && (
                  <View style={{ marginTop: 6 }}>
                    <Text style={styles.sheetLabel}>DE-EMPHASIS</Text>
                    <View style={styles.antRow}>
                      {TEF_DEEMPH.map((d) => key(`de${d.us}`, d.label, st.tef!.deemph === d.us, tefLocked, d.a11y, () => tb?.setDeemph(d.us)))}
                    </View>
                  </View>
                )}
                <View style={{ marginTop: 6 }}>
                  <Text style={styles.sheetLabel}>RF AGC</Text>
                  <View style={styles.antRow}>
                    {tefInfo?.agcLocked
                      ? <View accessible accessibilityLabel={`RF AGC ${agc[Math.max(0, Math.min(3, st.tef.agc))]}, the server owner's setting`}
                              style={[styles.antBtn, styles.antBtnOn, { opacity: 0.6 }]}>
                          <Text style={[styles.antBtnTxt, styles.antBtnTxtOn]}>{agc[Math.max(0, Math.min(3, st.tef.agc))]}</Text>
                        </View>
                      : agc.map((l, i) => key(`agc${i}`, l, st.tef!.agc === i, false,
                          `RF AGC threshold ${l}: lower holds strong neighbours off`, () => tb?.setAgc(i)))}
                  </View>
                </View>
              </>);
            })()}
            {(serverInfo?.antennas.length ?? 0) > 1 && (
              <View style={{ marginTop: 6 }}>
                <Text style={styles.sheetLabel}>ANTENNA</Text>
                <View style={styles.antRow}>
                  {serverInfo!.antennas.map((a, i) => (
                    <TouchableOpacity key={`ant${i}`}
                      style={[styles.antBtn, st?.ant === a.id && styles.antBtnOn,
                              demodNav(`ant${i}`) && { borderColor: focusC.ring, borderWidth: 2 }]}
                      onPress={() => (backendRef.current as any)?.setAntenna?.(a.id)}>
                      <Text style={[styles.antBtnTxt, st?.ant === a.id && styles.antBtnTxtOn]} numberOfLines={1}>{a.name}</Text>
                    </TouchableOpacity>
                  ))}
                </View>
              </View>
            )}
            {/* ★ 12-10 BAND BARS moved to the MENU (DISPLAY — TefLookSheet) with the rest of the listener's colours */}
            {/* ★★ 12-11 VIEWS (Stuart: GALLERY / DX LOG at the screen's foot did not respond — "move them to the demodulator
                button to match the web client"): this server's keys, each only where it has it. */}
            {serverKeys && (() => {
              const base = demodActions.length - 1 - [galleryAvail, !!mapOffer, dxLogAvail].filter(Boolean).length;
              const keys: Array<[string, string, () => void]> = [];
              if (galleryAvail) keys.push(['GALLERY', "Open this server's gallery", () => { setDemodOpen(false); setGalleryOpen(true); }]);
              if (mapOffer) keys.push(['MAP', "Open this server's air and sea map", () => { setDemodOpen(false); openTefMap(); }]);
              if (dxLogAvail) keys.push(['DX LOG', "Open this server's DX log", () => { setDemodOpen(false); setDxLogOpen(true); }]);
              return (
                <View style={{ marginTop: 6 }}>
                  <Text style={styles.sheetLabel}>VIEWS</Text>
                  <View style={styles.antRow}>
                    {keys.map(([label, a11y, run], i) => (
                      <TouchableOpacity key={label} accessibilityLabel={a11y} onPress={run}
                        style={[styles.antBtn, kbInUse && demodIdx === base + i && { borderColor: focusC.ring, borderWidth: 2 }]}>
                        <Text style={styles.antBtnTxt} numberOfLines={1}>{label}</Text>
                      </TouchableOpacity>
                    ))}
                  </View>
                </View>
              );
            })()}
            </ScrollView>
            <TouchableOpacity
              style={[styles.sheetClose,
                      kbInUse && demodIdx === demodActions.length - 1 && { borderColor: focusC.ring, borderWidth: 2 }]}
              onPress={() => setDemodOpen(false)}>
              <Text style={styles.sheetCloseTxt}>CLOSE</Text>
            </TouchableOpacity>
          </Pressable>
        </Pressable>
      </Modal>

      {/* ★ The same StepPicker the rest of the app uses, so S gets arrow navigation, Enter
          and Backspace for free rather than a bespoke path that would drift from the others. */}
      <StepPicker
        visible={stepOpen}
        currentStep={step}
        steps={bandSteps}
        onSelect={chooseStep}
        onClose={() => setStepOpen(false)}
      />
      <RecordingsOverlay visible={recordingsOpen} onClose={() => setRecordingsOpen(false)} onActiveChange={onRecordingsActive}
                         currentServer={recServerName} />

      {/* Audio sheet — REC + Recordings, and the NR this device runs (a VibeServer TEF: + the Electric Notch) */}
      <AudioSheet
        visible={audioSheetOpen}
        onClose={() => setAudioSheetOpen(false)}
        onDismiss={() => {
          const p = pendingRecShare.current;
          if (p) { pendingRecShare.current = null; VibePowerModule?.shareRecording(p); }
        }}
        recordingOnly
        recording={isRecording}
        recSeconds={recSeconds}
        onRec={toggleRecording}
        recBuffer={recBufSeconds}
        onRecBuffer={setRecBufSeconds}
        /* ★★★ 103-2 a VibeServer TEF: the web's NOISE rows (NR % · Adaptive · Electric Notch) — FM-DX: none */
        localNR={tefNr}
        onLocalNR={vt || fmdxNrNative ? onTefNr : undefined}
        nrAuto={tefNrAuto}
        onNrAuto={vt || fmdxNrNative ? onTefNrAuto : undefined}
        /* ★★ 12-14 AUTO NOTCH on a VibeServer TEF's AM only (tefNotch) — the web's row; FM-DX: none */
        onNotch={vt && curBand !== 'fm' ? onTefNotch : undefined}
        notchOn={tefNotch}
        electricNotch={vt ? { on: tefMains.on, hz: tefMains.hz, onToggle: (on: boolean) => onTefMains({ on, hz: tefMains.hz }),
                              onHz: (hz: 50 | 60) => onTefMains({ on: tefMains.on, hz }) } : undefined}
        onRecordings={() => { setAudioSheetOpen(false); setRecordingsOpen(true); }}
        // ★★ V12 two servers: MUTE is THIS server's while two are playing (the other's is on its card).
        dualMuted={!!dualShape.sides.find((x) => x.id === dualMyId)?.muted}
        onDualMute={dualShape.phase === 'paired' && dualMyId ? (on: boolean) => setSideMuted(dualMyId, on) : undefined}
      />

      <FreqModal
        visible={freqModalOpen}
        currentHz={displayFreq}
        onConfirm={onConfirmFreq}
        onClose={() => setFreqModalOpen(false)}
        /* ★ MHz only on an FM-only server; with MW / SW offered the unit is free (999 kHz is typed in kHz). */
        unit={amRange ? freqUnit : 'mhz'}
        onUnit={amRange ? setFreqUnit : undefined}
        lockUnit={!amRange}
        // The numpad accepts the RECEIVER's range, not the dial's — typing 84.0
        // on a server nobody has proved yet must be allowed to try.
        minHz={amRange ? amRange.lo : declared ? fmLoFull : FMDX_TUNE_LO}
        maxHz={fmHi}
        rangeMsg={amRange ? `This server tunes ${fmtFmdxFreq(amRange.lo)} – ${fmtFmdxFreq(amRange.hi)} and `
                            + `${((declared ? fmLoFull : FMDX_TUNE_LO) / 1e6).toFixed(1)} – ${(fmHi / 1e6).toFixed(1)} MHz` : undefined}
        /* ★★★ BOOKMARKS + SEARCH ON THE SAME CARD (Stuart 12-06: "we don't need to add any new views, just simply add the
         *  bookmarks section and search section here. Only thing you can't do is save to server"). FreqModal's own
         *  BOOKMARKS tab — your device bookmarks, THIS SERVER or ALL SERVERS as everywhere else (usePersonalBookmarks),
         *  the RDS names this dial has HEARD as its "ON THIS SERVER" list, and EiBi on MW / SW when it is on the device.
         *  ✗ No onAddServerBookmark / import-to-server / server edit: an FM-DX server keeps no bookmarks. */
        topInset={insets.top}
        defaultBookmarkName={bookmarkDefaultName({
          rds: curBand === 'fm' ? st?.ps : '',
          station: dialList.find((d) => Math.abs(d.freqHz - displayFreq) <= (curBand === 'fm' ? 50_000 : 2_500))?.name,
          hz: displayFreq })}
        currentMode={curMode}
        onSearchTune={onSearchTune}
        searchBookmarks={searchList}
        serverBookmarks={heardBookmarks}
        eibiEnabled={eibiOn}
        onEibiToggle={amOffered && eibiAll.length > 0 ? onEibiToggle : undefined}
        userBookmarks={myBookmarks}
        onAddBookmark={onAddBookmark}
        onDeleteBookmark={pb.remove}
        onEditBookmark={pb.edit}
        onToggleBookmarkSync={pb.toggleSync}
        onExportBookmarks={pb.exportAll}
        onImportBookmarks={pb.importText}
        onPickImportFile={pb.pickImportFile}
      />

      <ChatDrawer
        visible={chatOpen}
        messages={chatMessages}
        myCallsign={myCallsign}
        onJoin={onJoin}
        onSend={onSend}
        onClose={() => setChatOpen(false)}
        onChangeName={() => setMyCallsign(null)}
        textOnly
        hiddenUsers={chatHidden}
        onHideUser={(name: string) => hideChatUser(name, myCallsign)}
        onShowHidden={showChatHidden}
      />
      {/* ★★ b103 a VibeServer TEF: its gallery and DX log (the receiver screen's own overlays) and its Opus audio. */}
      {!!vt && (<>
        <GalleryOverlay
          visible={galleryOpen}
          base={vt.radioBase}
          readAuth={vt.authSuffix ?? ''}
          onClose={() => setGalleryOpen(false)}
          /* ★ The gallery's MAP keys each open a live map behind a radio's waterfall — not on this screen: no key. */
          onNodesMap={null} onNavtexMap={null} onShipMap={null} onDigiMap={null}
        />
        <DxLogOverlay
          visible={dxLogOpen}
          base={vt.radioBase}
          readAuth={vt.authSuffix ?? ''}
          alertsOn={false}
          onAlerts={() => {}}
          /* ★ An FM row tunes this receiver; a DAB row cannot (a TEF has no DAB) and is not tuned. */
          onTune={(t) => { if (t.kind === 'fm') { setDxLogOpen(false); onConfirmFreq(t.hz); } }}
          onClose={() => setDxLogOpen(false)}
        />
        {vt.port != null && (
          <LocalAudioPlayer
            port={vt.port}
            /* ★★★ CONSTANT, ON PURPOSE. This socket forwards a `tune` whenever these change (audioTuneForward.ts) — tuning
             *  here goes through the adapter (VibeServerWsClient.tune → the same pump), so the player must never say one
             *  itself: the shared-dial contract (assertTune off, nothing to forward). */
            frequency={0}
            mode="wfm"
            bandwidthLow={0}
            bandwidthHigh={0}
            instanceName={instanceName}
            host={vt.host}
            wsBase={vt.radioBase.replace(/^http/, 'ws').replace(/\/+$/, '')}
            authSuffix={vt.authSuffix}
            sessionId={sessionUuid}
            assertTune={false}
            clientNr   // ★★★ 103-2 the server's per-frame NR values (&nrside=1): a TEF's NR + Electric Notch run on this device
          />
        )}
      </>)}
      {tunerTour.overlay}
    </SafeAreaView>
  );
}

function OptToggle({ label, on, onPress, styles, navOn }: { label: string; on: boolean; onPress: () => void; styles: any; navOn?: boolean }) {
  const focusC = useNavFocus();   // ★ focus ring: white on green controls (Stuart, 2026-10-12)
  return (
    <TouchableOpacity style={[styles.optRow, navOn && { borderColor: focusC.ring, borderWidth: 2 }]}
                      onPress={onPress} activeOpacity={0.7}>
      <Text style={styles.optLabel}>{label}</Text>
      <View style={[styles.optSwitch, on && styles.optSwitchOn]}>
        <Text style={[styles.optSwitchTxt, on && styles.optSwitchTxtOn]}>{on ? 'ON' : 'OFF'}</Text>
      </View>
    </TouchableOpacity>
  );
}


function makeStyles(t: ThemeTokens) {
  const F = t.font;
  return StyleSheet.create({
    root: { flex: 1, backgroundColor: '#080601' },
    back: { paddingVertical: 2, paddingRight: 4 },
    backTxt: { color: t.btnActiveText, fontFamily: F, fontSize: 15 },
    err: { color: '#ff8a8a', fontFamily: F, fontSize: 13, textAlign: 'center' },
    tefWhy: { color: '#f0b060', fontFamily: F, fontSize: 13 },   // the web's .tefWhy
    pausedBanner: {
      position: 'absolute', alignSelf: 'center', zIndex: 60,
      backgroundColor: 'rgba(20,6,4,0.92)', borderWidth: 1,
      borderColor: 'rgba(220,60,60,0.8)', borderRadius: 8,
      paddingHorizontal: 14, paddingVertical: 8,
    },
    pausedBannerText: { color: '#ff7a7a', fontFamily: F, fontSize: 13, fontWeight: '700', letterSpacing: 0.5 },
    panel: { backgroundColor: t.barBg, borderRadius: 14, borderWidth: 1, borderColor: t.barBorder, padding: 14 },
    stationRow: { flexDirection: 'row', alignItems: 'center', gap: 14 },
    logoBox: { width: 72, height: 72, borderRadius: 10, backgroundColor: t.pillBg, borderWidth: 1, borderColor: t.barBorder, alignItems: 'center', justifyContent: 'center', overflow: 'hidden' },
    logo: { width: 68, height: 68 },
    monogram: { color: t.btnActiveText, fontFamily: F, fontSize: 22, fontWeight: 'bold' },
    station: { color: t.freqColor, fontFamily: F, fontSize: 22, fontWeight: 'bold' },
    metaRow: { flexDirection: 'row', gap: 12 },
    idRow: { flexDirection: 'row', alignItems: 'center', gap: 10 },
    // ★★ 12-11 the compact station card: readings + PI lines left, logo + programme image right (the web's .tefRdsSec)
    cardRow: { flexDirection: 'row', alignItems: 'flex-start', gap: 14 },
    cardMain: { flex: 1, minWidth: 0 },
    cardMediaRow: { flexDirection: 'row', alignItems: 'flex-start', gap: 8 },
    cardMediaCol: { flexDirection: 'column', alignItems: 'flex-end', gap: 8 },
    idLine: { flexDirection: 'row', flexWrap: 'wrap', alignItems: 'center', justifyContent: 'space-between', columnGap: 12, rowGap: 4 },
    idSide: { flex: 1, minWidth: 0, gap: 6, alignItems: 'flex-start' },
    idSideRight: { alignItems: 'flex-end' },
    idPiRow: { flexDirection: 'row', alignItems: 'center', gap: 6 },
    idFlag: { fontSize: 20 },
    idPi: { color: t.freqColor, fontFamily: F, fontSize: 22, fontWeight: 'bold', flexShrink: 1 },
    idPiLabel: { color: t.sectionColor, fontSize: 12, letterSpacing: 1 },
    idLogoImg: { width: 64, height: 64 },
    idLogoBare: { alignItems: 'flex-end', justifyContent: 'center', overflow: 'hidden', borderRadius: 6 },
    idAnn: { flexDirection: 'row', alignItems: 'center', gap: 6 },
    metaCell: { flex: 1 },
    metaLabel: { color: t.sectionColor, fontFamily: F, fontSize: 11, fontWeight: 'bold', letterSpacing: 2, marginBottom: 4 },
    metaVal: { color: t.freqColor, fontFamily: F, fontSize: 26, fontWeight: 'bold' },
    metaUnit: { fontSize: 14, color: t.unitColor, fontWeight: 'normal' },
    sigBarBg: { height: 6, backgroundColor: t.pillBg, borderRadius: 3, marginTop: 8, overflow: 'hidden' },
    sigBarFill: { height: 6, backgroundColor: t.btnActiveText },
    rt: { color: t.freqColor, fontFamily: F, fontSize: 15, marginTop: 4 },
    txName: { color: t.freqColor, fontFamily: F, fontSize: 15, fontWeight: 'bold', marginTop: 2 },
    txMeta: { color: t.unitColor, fontFamily: F, fontSize: 12, marginTop: 3 },
    af: { color: t.freqColor, fontFamily: F, fontSize: 15, marginTop: 4, letterSpacing: 1 },
    noticeBackdrop: { flex: 1, backgroundColor: 'rgba(0,0,0,0.7)', justifyContent: 'center', padding: 26 },
    noticeCard: { backgroundColor: '#14141f', borderRadius: 16, borderWidth: 1, borderColor: t.btnActiveBdr, padding: 22 },
    noticeTitle: { color: t.btnActiveText, fontFamily: F, fontSize: 14, fontWeight: 'bold', letterSpacing: 2, marginBottom: 12, textAlign: 'center' },
    noticeBody: { color: t.freqColor, fontFamily: F, fontSize: 15, lineHeight: 21, marginBottom: 14 },
    noticeBold: { fontWeight: 'bold', color: t.btnActiveText },
    noticeItem: { color: t.unitColor, fontFamily: F, fontSize: 14, lineHeight: 20, marginBottom: 10 },
    noticeBtn: { marginTop: 8, alignItems: 'center', paddingVertical: 13, borderRadius: 8, backgroundColor: t.btnActiveBg, borderWidth: 1, borderColor: t.btnActiveBdr },
    noticeBtnTxt: { color: t.btnActiveText, fontFamily: F, fontSize: 15, fontWeight: 'bold', letterSpacing: 1 },
    sheetBackdrop: { flex: 1, backgroundColor: 'rgba(0,0,0,0.55)', justifyContent: 'flex-end' },
    sheet: { backgroundColor: '#101018', borderTopLeftRadius: 18, borderTopRightRadius: 18, borderWidth: 1, borderColor: t.barBorder, padding: 18, paddingBottom: 30, gap: 8 },
    sheetTitle: { color: t.sectionColor, fontFamily: F, fontSize: 12, fontWeight: 'bold', letterSpacing: 2, marginBottom: 6 },
    bandFoot: { fontSize: 10, opacity: 0.7, marginTop: -6, textAlign: 'right', color: t.sectionColor },
  barSw: { width: 30, height: 30, borderRadius: 15, borderWidth: 1, borderColor: 'rgba(255,255,255,0.25)', margin: 3 },
  barSwOn: { borderWidth: 3, borderColor: '#ffffff' },
  sheetLabel: { color: t.sectionColor, fontFamily: F, fontSize: 11, fontWeight: 'bold', letterSpacing: 1, marginBottom: 6 },
    optRow: { flexDirection: 'row', alignItems: 'center', justifyContent: 'space-between', paddingVertical: 10, borderBottomWidth: 1, borderBottomColor: 'rgba(255,255,255,0.08)' },
    optLabel: { color: t.freqColor, fontFamily: F, fontSize: 16 },
    optSwitch: { minWidth: 52, alignItems: 'center', paddingVertical: 6, paddingHorizontal: 12, borderRadius: 6, borderWidth: 1, borderColor: t.btnBorder, backgroundColor: t.btnBg },
    optSwitchOn: { backgroundColor: t.btnActiveBg, borderColor: t.btnActiveBdr },
    optSwitchTxt: { color: t.unitColor, fontFamily: F, fontSize: 12, fontWeight: 'bold' },
    optSwitchTxtOn: { color: t.btnActiveText },
    antRow: { flexDirection: 'row', flexWrap: 'wrap', gap: 8 },
    antBtn: { paddingVertical: 8, paddingHorizontal: 12, borderRadius: 6, borderWidth: 1, borderColor: t.btnBorder, backgroundColor: t.btnBg },
    antBtnOn: { backgroundColor: t.btnActiveBg, borderColor: t.btnActiveBdr },
    antBtnTxt: { color: t.unitColor, fontFamily: F, fontSize: 13 },
    antBtnTxtOn: { color: t.btnActiveText, fontWeight: 'bold' },
    sheetClose: { marginTop: 14, alignItems: 'center', paddingVertical: 12, borderRadius: 8, borderWidth: 1, borderColor: t.btnBorder },
    sheetCloseTxt: { color: t.freqColor, fontFamily: F, fontSize: 14, fontWeight: 'bold', letterSpacing: 1 },
    afRow: { flexDirection: 'row', flexWrap: 'wrap', gap: 8, marginTop: 6 },
    afChip: { backgroundColor: t.btnBg, borderWidth: 1, borderColor: t.btnBorder, borderRadius: 6, paddingHorizontal: 12, paddingVertical: 7 },
    afChipTxt: { color: t.btnActiveText, fontFamily: F, fontSize: 15, fontWeight: 'bold' },
    bandRow: { flexDirection: 'row', alignItems: 'center', gap: 10, flexWrap: 'wrap', marginTop: -4 },
    bandChip: { backgroundColor: t.btnBg, borderWidth: 1, borderColor: t.btnBorder, borderRadius: 6, paddingHorizontal: 10, paddingVertical: 5 },
    bandChipOn: { borderColor: t.btnActiveText },
    bandChipText: { color: t.unitColor, fontFamily: F, fontSize: 11, fontWeight: 'bold', letterSpacing: 1.5 },
    bandChipTextOn: { color: t.btnActiveText },
    bandNote: { color: t.unitColor, fontFamily: F, fontSize: 11, flexShrink: 1 },
    // ★★★ 103-2 the ADV RDS readout: label over value, two to a row; RadioText / RT+ / Long PS take the full width
    advBox: { flexDirection: 'row', flexWrap: 'wrap', rowGap: 8, marginTop: 4 },
    advCell: { width: '50%', paddingHorizontal: 4 },
    advCellWide: { width: '100%' },
    advKey: { color: t.unitColor, fontFamily: F, fontSize: 9, fontWeight: 'bold', letterSpacing: 1.2, opacity: 0.8 },
    advVal: { color: t.btnActiveText, fontFamily: F, fontSize: 13, marginTop: 2 },
  });
}
