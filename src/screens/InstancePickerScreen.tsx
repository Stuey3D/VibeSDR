import { useCallback, useEffect, useMemo, useRef, useState } from 'react';
import { useDetailMaps, mb } from '../services/useDetailMaps';
import { downloadDetail, removeDetail, DETAIL_BYTES } from '../services/mapglDetail';
import { useFocusEffect, useIsFocused } from '@react-navigation/native';
import DraggableFlatList, { ScaleDecorator } from 'react-native-draggable-flatlist';
import { useListNav, noteTouchInteraction, useNavFocus, useOverlayOpen, useOverlay, keyboardModeNow } from '../components/PanelNav';
import { useFieldPopupNav, NavWrap } from '../components/FieldPopupNav';
import { pickerZone, headerAbove, directoryRowAction, revealOffset } from '../utils/pickerNav';
import { useRenderBank } from '../utils/renderBank';
import { pickerPlace, newPickerOwner, restorableDir, groupsToRestore, planReturn, type PickerPlace } from '../utils/pickerReturn';
import { usePadField } from '../components/ControllerKeyboard';
import { addKeyListener } from '../utils/hardwareKeys';
import {
  Alert,
  FlatList,
  Image,
  KeyboardAvoidingView,
  Modal,
  Platform,
  StyleSheet,
  Text,
  TextInput,
  TouchableOpacity,
  View,
  NativeModules,
  AppState,
} from 'react-native';
// safe-area-context SafeAreaView — RN's own is iOS-only, which put the
// header under the status bar on Android (G35: cog untappable)
import { SafeAreaView, useSafeAreaInsets } from 'react-native-safe-area-context';
import AsyncStorage from '@react-native-async-storage/async-storage';
import { splashBridge } from '../../App';
import { IS_TV } from '../utils/tv';
import type { NativeStackScreenProps } from '@react-navigation/native-stack';
import { RootStackParamList } from '../../App';
import { newLocalSession } from '../services/localSession';
import UsbSdrIcon from '../components/UsbSdrIcon';
import { themeFor, Colors } from '../constants/theme';
import { useGlassTheme, type PopupTokens } from '../components/PopupShell';
import { meaningText } from '../constants/decoderTokens';
import {
  SDRInstance,
  getUserLocation,
  isVersionOld,
  MIN_RECOMMENDED_VERSION,
} from '../services/instancesApi';
import { checkConnection, detectServerType, probeServer, parseServerAddress, DEFAULT_PORT,
         fetchOccupancy, type ServerOccupancy, isKiwiProtocol, isHttpBackend, resolveServerScheme,
         detectWithTls, TlsNotTrusted,
         type BackendType, type ServerType } from '../services/sdrTypes';
import { forgetPinForUrl, pinForUrl } from '../services/tlsTrust';
import { formatFingerprint } from '../utils/tlsPin';

/** ★ GitHub #52: a probe whose server presented a certificate the person declined has ALREADY been explained by the
 *  trust prompt — stop quietly (true). Anything else is rethrown. */
function tlsHandled(e: unknown): true {
  if (e instanceof TlsNotTrusted) return true;
  throw e;
}
import { vibeServerNeedsPin } from '../services/vibeAuth';
import { buildServerUrl, parseServerUrl, withScheme } from '../utils/serverUrl';

/**
 * Pull a host and port out of anything a person might reasonably type:
 * a bare IP, "stuey3d.freemyip.com:8073", "http://host/path", "ws://host:1234".
 *
 * URL() is deliberately not used — it rejects a bare "host:8073" (it reads "host"
 * as the scheme), which is the single most likely thing to be typed into the box.
 * When no port is given we fall back to the backend's default, or 80/443.
 */
/** How each backend is named in the UI. 'auto' = let the probe decide. */
const PROTO_LABEL: Record<BackendType, string> = {
  vibeserver: 'VibeServer', ubersdr: 'UberSDR', owrx: 'OpenWebRX',
  kiwi: 'KiwiSDR', web888: 'Web-888', fmdx: 'FM-DX', rtltcp: 'rtl_tcp',
  spyserver: 'SpyServer',
};
/** Offered in the add-server modal. AUTO first — it's right almost always; the
 *  explicit choices exist for raw-TCP servers on non-standard ports, which cannot
 *  be auto-detected (no HTTP to sniff). */
const PROTO_CHOICES: Array<[BackendType | 'auto', string]> = [
  ['auto', 'Auto'], ['vibeserver', 'VibeServer'], ['rtltcp', 'rtl_tcp'],
  ['spyserver', 'SpyServer'], ['owrx', 'OpenWebRX'], ['kiwi', 'KiwiSDR'],
  // ★ Web-888 sits NEXT TO KiwiSDR, and it has to be its own choice rather than a footnote to it:
  // it is a Kiwi FORK whose WebSocket URL never gained the `ws/` prefix upstream added, so picking
  // "KiwiSDR" for one is an instant, silent failure. Auto detects it from the page branding, and
  // the adapter retries the other dialect by itself — but somebody who knows what they own should
  // be able to just say so. (Also covers RaspSDR/RX-888 boxes, which are the same firmware.)
  ['web888', 'Web-888'],
  ['ubersdr', 'UberSDR'], ['fmdx', 'FM-DX'],
];

/** ★ HOST+PORT ONLY — for VibeServer, which is always `host:port` with no path and no TLS.
 *  ★★ DO NOT reach for this for anything else: it DELETES the scheme and the path, which is
 *  exactly the bug that stopped `https://host/OpenWebRX/` connecting at all. Use
 *  parseServerAddress() from sdrTypes for any address a user typed. */
function parseHostPort(raw: string, hint?: BackendType): { host: string; port: number } | null {
  let s = raw.trim()
    .replace(/^ws:\/\//i, 'http://').replace(/^wss:\/\//i, 'https://');
  const https = /^https:\/\//i.test(s);
  s = s.replace(/^https?:\/\//i, '').replace(/\/.*$/, '');   // drop scheme + path
  if (!s) return null;
  const m = /^(.+?)(?::(\d+))?$/.exec(s);
  if (!m) return null;
  const host = m[1];
  const port = m[2] ? parseInt(m[2], 10)
    : hint ? DEFAULT_PORT[hint]
    : https ? 443 : 80;
  return Number.isFinite(port) && port > 0 && port < 65536 ? { host, port } : null;
}
import {
  DefaultInstance,
  clearDefaultInstance,
  getDefaultInstance,
  setDefaultInstance,
} from '../services/defaultInstance';
import { isDeepLinkActive, whenInitialLinkChecked } from '../linking/deepLinkState';
import { parseSdrUrl } from '../linking/SdrLinkHandler';
import { watchTargetPending } from '../services/watchBoot';
import { watchProvider } from '../services/watchProvider';
import { isMacHost } from '../services/macAudio';
import { findVibeServerPort, resolveLocation } from '../services/vibeServer';
// ★★ beta94 MY LOCATION — the one stored place (also the SATELLITE box's and the spots map's), never published
import { getEnteredPlace, setEnteredPlace, onEnteredPlaceChange, phoneLocationIfAllowed } from '../services/localPlace';
import { directoryPlace, myPlaceLine, relocate, relocateMeta, myPlaceDenied,
         MY_PLACE_TITLE, MY_PLACE_HELP, MY_PLACE_ENTRY_HINT, MY_PLACE_NOT_FOUND } from '../services/myPlace';
import type { LocalPlace } from '../services/satPlace';
import { Favourite, getFavourites, toggleFavourite, setFavouriteServerType,
         saveFavourites, registerFavouriteVisit,
         updateFavourite, favIsCustom,
         FavSort, getFavSort, setFavSort,
         TcpFav, getTcpFavs, saveTcpFavs } from '../services/favourites';
import { loadUserBookmarks, saveUserBookmarks, type UserBookmark } from '../services/userBookmarks';
import { ViewMode, getViewMode, setViewMode } from '../services/viewMode';
import PasswordModal from '../components/PasswordModal';
import VibePinPrompt from '../components/VibePinPrompt';
import type { SDRMode as LinkMode } from '../services/UberSDRClient';
/** A vibesdr:// link's optional first tune, carried to the SDR screen (see linkVibe). */
type LinkTune = { freq?: number; mode?: LinkMode; zoom?: number };
import IdentModal from '../components/IdentModal';
import { getKiwiIdent, setKiwiIdent } from '../services/kiwiIdent';
import { VibePowerModule } from '../components/AudioPlayer';
import { useCoachmarkTour, tourRef } from '../components/Coachmark';
import { APP_VERSION } from '../constants/version';
import { useServing, loopbackIfSelf, servingNow } from '../services/serving';
import { DIRECTORIES, fetchDirectory, type DirectoryId } from '../services/directories';
import { startMdnsDiscovery, mdnsDiscoverySupported, type DiscoveredServer, type MdnsBrowse } from '../services/mdns';
import { favFromDiscovered, repairFromDiscovery, needsVibeProbe, tcpFavHttpBase } from '../services/discoveredFavs';
import { resolveVibeAuth, checkVibePin } from '../services/vibeAuth';
import { crumb } from '../services/crumbs';
import { proveLan, makeLanFetch } from '../utils/lanDirect';
/** ★ V12 SAME NETWORK → GO DIRECT: the probe the picker proves a directory server's LAN address with. */
const rnLanFetch = makeLanFetch();
import { exportLogs, EXPORT_LOGS_LABEL } from '../components/ExportLogs';
import { rtlTcpServerSupported } from '../services/rtlTcpServer';
import RecordingsOverlay from '../components/RecordingsOverlay';
import { appAlert } from '../components/AppAlert';
import { abandon as abandonDual, dualScreenOf, isSolo, returnToSolo, useDual } from '../services/dualServer';
import { forgetListenerId } from '../services/listenerId';
import { directoryLinksOf } from '../utils/landingLinks';   // ★★ V12 beta98 MAPS / GALLERY on a directory row
import { openAirSeaScreen } from './AirSeaScreen';
import { AUDIO_ONLY_TAG, isAudioOnlyRadio } from '../services/vibeserverRadios';   // ★★ b103 a TEF radio's tag
import GalleryOverlay from '../components/GalleryOverlay';

// Per-backend logo for the directory cards + per-instance type icon (receiverbook
// mixes OWRX + Kiwi, so the row icon tells them apart at a glance).
const TYPE_LOGOS: Record<string, any> = {
  ubersdr: require('../../assets/logo_ubersdr.png'),
  owrx:    require('../../assets/logo_owrx.png'),
  kiwi:    require('../../assets/logo_kiwi.png'),
  // ★ Web-888 borrows the Kiwi mark — no Web-888 asset ships, and it runs Kiwi firmware. Without
  //   an entry a saved Web-888 favourite falls through to the 📻 glyph, alone in a list where
  //   every other row is branded (the same complaint that added the VibeServer logo below).
  web888:  require('../../assets/logo_kiwi.png'),
  // ★ VibeServer had no logo, so our OWN server fell back to a generic radio glyph
  //   in the very list where every other backend is branded (Stuart, 2026-07-29).
  vibeserver: require('../../assets/logo_vibeserver.png'),
  fmdx:    require('../../assets/logo_fmdx.png'),
};

/** ISO 3166-1 alpha-2 → 🇬🇧-style emoji flag (regional indicators, no assets). */
function flagEmoji(code: string | null): string {
  if (!code || code.length !== 2) return '';
  const cc = code.toUpperCase();
  if (!/^[A-Z]{2}$/.test(cc)) return '';
  return String.fromCodePoint(127397 + cc.charCodeAt(0), 127397 + cc.charCodeAt(1));
}

/** The user's country (ISO alpha-2) from the DEVICE LOCALE — no Location permission needed.
 *  Same Intl-locale approach SDRScreen uses for the receiver region. '' if unknown. */
function deviceCountry(): string {
  try {
    const loc = Intl.DateTimeFormat().resolvedOptions().locale || '';
    const region = loc.split('-').find(p => /^[A-Z]{2}$/.test(p)) || loc.split('-')[1] || '';
    return /^[A-Za-z]{2}$/.test(region) ? region.toUpperCase() : '';
  } catch { return ''; }
}

/** A displayable country name from an ISO code (Intl.DisplayNames where available, else the
 *  code). No new dependency. */
function countryName(code: string | null): string {
  if (!code) return 'Unknown';
  try {
    // @ts-ignore — DisplayNames may be absent on some Hermes builds; caught below.
    const dn = new Intl.DisplayNames(undefined, { type: 'region' });
    return dn.of(code.toUpperCase()) || code.toUpperCase();
  } catch { return code.toUpperCase(); }
}

// 'country' = collapsible groups by country; 'nearest' = distance bands; 'snr' = signal tiers.
type SortMode = 'nearest' | 'snr' | 'country';

// Great-circle km between two lat/lon points (favourites' Nearest sort).
function haversineKm(la1: number, lo1: number, la2: number, lo2: number): number {
  const R = 6371, toR = Math.PI / 180;
  const dLa = (la2 - la1) * toR, dLo = (lo2 - lo1) * toR;
  const a = Math.sin(dLa / 2) ** 2 + Math.cos(la1 * toR) * Math.cos(la2 * toR) * Math.sin(dLo / 2) ** 2;
  return 2 * R * Math.asin(Math.min(1, Math.sqrt(a)));
}

// Sort favourites for display. 'manual' keeps the stored array order (the drag order); the rest
// derive from the tally / name / snapshot. Missing SNR or location sinks to the bottom.
// Loose URL key for matching a favourite against a directory entry — favourites may have been saved
// with a trailing slash, a different scheme (http/https/ws/wss), or a leading www. that the directory
// listing lacks (or vice-versa). Normalise all of that away so the snapshot actually lands.
function normUrl(u: string): string {
  return (u || '').trim().toLowerCase()
    .replace(/^wss?:\/\//, '').replace(/^https?:\/\//, '')
    .replace(/^www\./, '').replace(/\/+$/, '');
}

// Live per-favourite metrics, keyed by normUrl, harvested from the directories (server-provided
// distance works even with no device-location permission; snr = best band condition).
// ★ beta94: the server's own lat/lon kept too, so MY LOCATION changing works the distances out again (relocateMeta).
type FavMeta = Record<string, { dist: number | null; snr: number | null; lat?: number | null; lon?: number | null }>;
function favDist(f: Favourite, meta: FavMeta, loc: { lat: number; lon: number } | null): number {
  const m = meta[normUrl(f.url)];
  if (m?.dist != null) return m.dist;                                   // server-computed, preferred
  if (f.latitude != null && f.longitude != null && loc) return haversineKm(loc.lat, loc.lon, f.latitude, f.longitude);
  return Infinity;
}
function favSnr(f: Favourite, meta: FavMeta): number | null {
  return meta[normUrl(f.url)]?.snr ?? f.bestSnr ?? null;
}
// Grouping order + display names for the by-type sort.
// ★ web888 sits immediately after kiwi so the two Kiwi-protocol groups are adjacent under the
//   by-type sort, rather than a lone 'Web-888' group stranded after RTL-TCP.
const TYPE_ORDER: Record<string, number> = { ubersdr: 0, kiwi: 1, web888: 2, owrx: 3, fmdx: 4, vibeserver: 5, spyserver: 6, rtltcp: 7 };
const TYPE_NAME: Record<string, string> = {
  ubersdr: 'UberSDR', kiwi: 'KiwiSDR', web888: 'Web-888', owrx: 'OpenWebRX', fmdx: 'FM-DX',
  vibeserver: 'VibeServer', spyserver: 'SpyServer', rtltcp: 'RTL-TCP',
};
const favType = (f: Favourite) => (f.serverType ?? 'ubersdr') as string;
function sortFavs(list: Favourite[], mode: FavSort, loc: { lat: number; lon: number } | null, meta: FavMeta): Favourite[] {
  const arr = [...list];
  if (mode === 'used')         arr.sort((a, b) => (b.visits ?? 0) - (a.visits ?? 0));
  else if (mode === 'alpha')   arr.sort((a, b) => a.name.localeCompare(b.name));
  else if (mode === 'nearest') arr.sort((a, b) => favDist(a, meta, loc) - favDist(b, meta, loc));
  else if (mode === 'snr')     arr.sort((a, b) => (favSnr(b, meta) ?? -Infinity) - (favSnr(a, meta) ?? -Infinity));
  else if (mode === 'type')    arr.sort((a, b) =>
    ((TYPE_ORDER[favType(a)] ?? 99) - (TYPE_ORDER[favType(b)] ?? 99)) || a.name.localeCompare(b.name));
  return arr;   // 'manual' → unchanged
}
const FAV_SORT_CYCLE: FavSort[] = ['used', 'alpha', 'nearest', 'snr', 'type', 'manual'];
const FAV_SORT_LABEL: Record<FavSort, string> = {
  used: '★ MOST USED', alpha: 'A–Z', nearest: 'NEAREST', snr: 'SNR', type: 'TYPE', manual: 'MANUAL',
};

// Collapsible band a server falls into for NEAR mode. Closest band opens by default; unknowns last.
function distanceBand(km: number | null | undefined): { key: string; label: string; order: number } {
  if (km == null || !Number.isFinite(km)) return { key: 'd:none', label: 'Distance unknown', order: 99 };
  if (km < 50)   return { key: 'd:0', label: 'Within 50 km',   order: 0 };
  if (km < 150)  return { key: 'd:1', label: '50–150 km',      order: 1 };
  if (km < 400)  return { key: 'd:2', label: '150–400 km',     order: 2 };
  if (km < 1000) return { key: 'd:3', label: '400–1000 km',    order: 3 };
  if (km < 3000) return { key: 'd:4', label: '1000–3000 km',   order: 4 };
  return { key: 'd:5', label: 'Over 3000 km', order: 5 };
}

// Collapsible tier a server falls into for SNR mode. Excellent opens by default; no-data last.
function snrTier(snr: number | null | undefined): { key: string; label: string; order: number } {
  if (snr == null || !Number.isFinite(snr)) return { key: 's:none', label: 'No signal data', order: 99 };
  if (snr >= 30) return { key: 's:0', label: '▲ Excellent conditions', order: 0 };
  if (snr >= 20) return { key: 's:1', label: '▲ Good conditions',      order: 1 };
  if (snr >= 6)  return { key: 's:2', label: '△ Fair conditions',      order: 2 };
  return { key: 's:3', label: '▽ Poor conditions', order: 3 };
}
type Props = NativeStackScreenProps<RootStackParamList, 'InstancePicker'>;

// A unified list item — a real SDRInstance, a favourited custom URL, or a collapsible
// SECTION HEADER (country/band/tier group) whose rows are hidden when collapsed.
type ListItem =
  | { kind: 'instance'; data: SDRInstance }
  | { kind: 'custom';   fav: Favourite }
  | { kind: 'header';   groupKey: string; label: string; count: number; collapsible: boolean; collapsed: boolean };

export default function InstancePickerScreen({ navigation, route }: Props) {
  const focusC = useNavFocus();   // ★ focus ring: white on green controls (Stuart, 2026-10-12)
  /* ★★ MOUNT, not render — this tells "the screen never appeared" apart from "it appeared and did
   *  nothing", which is the difference between a broken navigation reset and a broken connect.
   *  It also records whether autoVibe arrived WITH the mount, which is the watch-boot ordering. */
  useEffect(() => { crumb(`picker mounted (autoVibe=${route.params?.autoVibe ? 'yes' : 'no'})`); }, []);

  // Bottom safe-area inset, so the lists can clear the home indicator. A flat paddingBottom:40 left
  // the KiwiSDR-warning footer (and the FM-DX directory toggle) clipped under it on both the 17PM and
  // the SE — see the list contentContainerStyles below.
  const insets = useSafeAreaInsets();
  /* ★★★ WHERE THE LIST WAS — see src/utils/pickerReturn.ts for why a VibeServer's reset lost it. A picker built by
   *  that reset (`restorePlace`) adopts the place the old one saved and starts IN it: the same directory, search,
   *  rows and "show restricted" — before its first render, so nothing flashes past at the top level. Its groups,
   *  scroll and highlight wait for the moment the listener actually comes back (the return effect below). Any other
   *  fresh picker (a link, the watch, the crash guard) adopts nothing and starts at the top, as it always has. */
  const ownerRef = useRef(0);
  if (!ownerRef.current) ownerRef.current = newPickerOwner();
  const adoptedRef = useRef<PickerPlace<SDRInstance> | null | undefined>(undefined);
  if (adoptedRef.current === undefined) {
    adoptedRef.current = route.params?.restorePlace
      ? (pickerPlace.adopt(ownerRef.current) as PickerPlace<SDRInstance> | null) : null;
  }
  const adopted = adoptedRef.current;
  /** ★ The directory it adopted, if that directory is still offered — otherwise the chooser, never above it. */
  const adoptedDir = adopted ? restorableDir(adopted.dir, DIRECTORIES.map((d) => d.id)) as DirectoryId | null : null;
  const [instances,   setInstances]     = useState<SDRInstance[]>(() => (adoptedDir ? adopted!.instances : []));
  const [loading,     setLoading]       = useState(true);
  const [error,       setError]         = useState<string | null>(null);
  const [customUrl,   setCustomUrl]     = useState('');
  const customInputRef = useRef<TextInput | null>(null);
  // ★ Controller audit group C: the directory search box and the URL row's ♡ / ☆ / sort presses, shared by touch and Enter.
  const filterInputRef = useRef<TextInput | null>(null);
  const editNameRef = useRef<TextInput | null>(null);
  const editUrlRef = useRef<TextInput | null>(null);
  const connectCustomRef = useRef<() => void>(() => {});
  const urlHeartPress = useRef<() => void>(() => {});
  const urlStarPress = useRef<() => void>(() => {});
  const sortPress = useRef<() => void>(() => {});
  const [connecting,  setConnecting]    = useState(false);
  const [filter,      setFilter]        = useState(() => (adoptedDir ? adopted!.filter : ''));
  /** ★★★ Show the receivers whose owner does not permit third-party apps (`ext_api === 0`). They
   *  do not refuse at connect — they admit you, stream audio, then close at ~10 s saying nothing,
   *  which is the "connects then kicks us" bug. Shown by default, flagged in red, and hideable.
   *  See memory/kiwi_ext_api_10s_kick.md. */
  /** ★★★ ...BUT NEVER ON tvOS, AND THE TOGGLE IS NOT OFFERED THERE EITHER. Revealing them is only
   *  useful because a revealed one routes to COMPATIBILITY MODE — the Kiwi's own web UI in a
   *  WebView — and tvOS has no WebView to put it in. So on a TV these receivers cannot be used by
   *  any route: showing them would list servers that connect, stream for ten seconds and die with
   *  nothing on screen to explain it. That is 120 of 847 public Kiwis.
   *  ★ Same conclusion Jr reached for the same reason (no webview on a watch). See
   *    briefs/BRIEF-tvos-app.md §5b and AGENTS.md: never offer a control whose every use is a no-op. */
  const [showRestricted, setShowRestricted] = useState(() => (adopted && !IS_TV ? adopted.showRestricted : !IS_TV));
  const [defaultInst, setDefaultInst]   = useState<DefaultInstance | null>(null);
  // Tell native the default-instance name (or '' = none) so the Siri "open and
  // tune" intent can auto-connect, or prompt the user to set a default.
  useEffect(() => { VibePowerModule?.setDefaultInstance?.(defaultInst?.name ?? ''); }, [defaultInst]);
  const [viewMode,    setViewModeState] = useState<ViewMode>('default');
  const [modeReady,   setModeReady]     = useState(false);
  const [sortMode,    setSortMode]      = useState<SortMode>('nearest');
  // Whether we have a usable location (GPS permission granted, or a manual city/grid entered).
  // Gates the 'nearest' sort — no location means no distances to sort by.
  const [hasLocation, setHasLocation]   = useState(false);
  /* ★★ beta94 MY LOCATION (Stuart 11-25) — the position the list's distances come from: a town or locator ENTERED (wins),
   *  else the phone's location where allowed, else none. The same stored place as the SATELLITE box and the spots map
   *  (localPlace.ts); stays on this phone. The row is in the footer, above PREFILL KIWISDR CALL SIGN. */
  const [myPlace, setMyPlace]           = useState<LocalPlace | null>(null);
  const [placeOpen, setPlaceOpen]       = useState(false);
  const [placeText, setPlaceText]       = useState('');
  const [placeBusy, setPlaceBusy]       = useState(false);
  const placeInputRef = useRef<TextInput | null>(null);
  /** Assigned below, once the lists it re-works exist (the launch effect reaches it through this). */
  const applyPlaceRef = useRef<(p: LocalPlace | null) => void>(() => {});
  // How the FAVOURITES list is ordered (default Most Used). Persisted; cycled from the fav header.
  const [favSort, setFavSortState] = useState<FavSort>('used');
  useEffect(() => { getFavSort().then(setFavSortState).catch(() => {}); }, []);
  const cycleFavSort = useCallback(() => {
    setFavSortState(prev => {
      const next = FAV_SORT_CYCLE[(FAV_SORT_CYCLE.indexOf(prev) + 1) % FAV_SORT_CYCLE.length];
      setFavSort(next).catch(() => {});
      return next;
    });
  }, []);
  // The user's country (device locale, no permission) — group heading + default-open group.
  const userCountry = useMemo(() => deviceCountry(), []);
  // Which collapsible groups are currently OPEN. Seeded with the user's country so their
  // group is expanded on first paint; every other group starts collapsed (anti-overload).
  // Which collapsible groups are OPEN. Seeded per mode by the defaultOpenKey effect below
  // (user's country / closest distance band / best SNR tier); the user's toggles persist within
  // a mode, and switching mode re-seeds.
  const [openGroups, setOpenGroups] = useState<Set<string>>(() => new Set<string>());
  const toggleGroup = useCallback((key: string) => {
    setOpenGroups(prev => {
      const next = new Set(prev);
      next.has(key) ? next.delete(key) : next.add(key);
      return next;
    });
  }, []);
  // Remember the user's last sort choice across launches.
  useEffect(() => {
    AsyncStorage.getItem('vibe.picker.sort').then(v => {
      if (v === 'nearest' || v === 'snr' || v === 'country') setSortMode(v);
    }).catch(() => {});
  }, []);
  const [pwModal,     setPwModal]       = useState<{ url: string; name: string } | null>(null);
  /** ★ The Android VibeServer PIN box (iOS uses Alert.prompt) — see askVibePin / VibePinPrompt. */
  const [pinAsk, setPinAsk] = useState<{ name: string; initial: string; note?: string } | null>(null);
  const pinAskResolve = useRef<((a: { pin: string; save: boolean } | null) => void) | null>(null);
  // KiwiSDR name/callsign identity. `identModal` open = the entry box is up; its optional
  // `connect` holds a pending connection to resume after saving (from a connect), or is absent
  // (editing via the prefill box). `kiwiIdentValue` is the saved value shown in the box.
  const [identModal,  setIdentModal]    = useState<null | { connect?: { url: string; name: string; password?: string; lon?: number | null; type?: 'ubersdr' | 'kiwi' | 'web888' | 'owrx' | 'fmdx' } }>(null);
  const [identPrefill, setIdentPrefill] = useState('');
  const [kiwiIdentValue, setKiwiIdentValue] = useState('');
  useEffect(() => { getKiwiIdent().then(setKiwiIdentValue).catch(() => {}); }, []);
  const [favourites,  setFavourites]    = useState<Favourite[]>([]);
  // RTL-TCP named favourites (host:port + friendly name), persisted locally.
  const [tcpFavs,     setTcpFavs]       = useState<TcpFav[]>([]);
  const [tcpModal,    setTcpModal]      = useState(false);
  // Editing a custom server (pencil on a custom favourite row): the favourite being edited + its
  // draft name/url. url is the key, so editing it updates in place via updateFavourite(oldUrl,...).
  const [editFav,     setEditFav]       = useState<Favourite | null>(null);
  const [editName,    setEditName]      = useState('');
  const [editUrl,     setEditUrl]       = useState('');
  /** ★ GitHub #52: the certificate the person trusted for this saved server's host:port, if any — shown with FORGET. */
  const [editPin,     setEditPin]       = useState<{ sha256: string; at?: number } | null>(null);
  // Auto-discovered RTL-TCP servers (mDNS/Bonjour) — live while the picker is focused.
  const [discovered,  setDiscovered]    = useState<DiscoveredServer[]>([]);
  // ★ The live browse (its refresh() is the SEARCH AGAIN row) and whether it is still in its first few seconds.
  const mdnsRef = useRef<MdnsBrowse | null>(null);
  const [mdnsSearching, setMdnsSearching] = useState(false);
  const [tcpName,     setTcpName]       = useState('');
  const [tcpHost,     setTcpHost]       = useState('');
  const [tcpPort,     setTcpPort]       = useState('1234');
  // Which protocol the manual-add modal speaks. rtl_tcp = raw full-rate IQ;
  // spyserver = server-side decimation (far less bandwidth, works over cellular).
  const [tcpProto,    setTcpProto]      = useState<BackendType | 'auto'>('auto');
  // null = directory CHOOSER (favourites + directory cards); set = that
  // directory's instance list.
  const [selectedDir, setSelectedDir]   = useState<DirectoryId | null>(adoptedDir);

  const [recordingsOpen, setRecordingsOpen] = useState(false);   // ★ the Recordings button in the header

  // First-run tour on the instance list — welcome + the custom-server box.
  const pickerTour = useCoachmarkTour([
    { id: 'welcome', title: 'Welcome to VibeSDR',
      body: 'Browse public SDR servers below, or set a favourite as your default to skip straight in next time.' },
    // ★★ THE TOUR HAS TO LEARN ABOUT A SECTION THE MOMENT IT EXISTS. AGENTS.md: a card that
    //    misdescribes the screen is worse than no card, and it has bitten twice in one afternoon
    //    before. The directory is now the first thing on this screen, so the tour says so.
    { id: 'vibedir', title: 'Public VibeServers',
      // ★★ RE-VERIFIED 2026-09-28 (V11 credits audit): the old card said "List on VibeSDR.net in
      //    Server Mode" — that label exists only in the Mac app; here the screen is reached by
      //    "Use as server" and the switch is "List this server publicly" under ADVERTISE ON
      //    VIBESDR.NET. And Directories is no longer the very bottom: MAPS ON THIS DEVICE sits below.
      // ★ B9 (Stuart): an iPhone cannot host or list a server — "Use as server" exists only on Android.
      //   ★★ Never name Android on iOS (App Review guideline 2.3.10).
      body: 'Under Directories, first in the list, as VibeServer. Running VibeServer yourself? '
          + (Platform.OS === 'android'
            // ★★★ beta96 RE-VERIFIED (b96-appserver2): the entry's labels, and the listing switch is on Full's RUNNING screen
            //     (ADVERTISE ON VIBESDR.NET, after START) — not on the SERVER | RADIO setup tabs.
            ? 'Tap Use as server, choose VibeServer Full, press START, then turn on List this server publicly, and yours appears there too. (VibeServer Simple (Local Network Only) stays on your own network.)'
            : 'Host it with VibeServer on a Mac or Linux and turn on public listing there, and yours appears here too.') },
    { id: 'custom', title: 'Your own server',
      body: 'Got a private UberSDR, OpenWebRX, KiwiSDR or Web-888? Enter its address here to connect to it directly.',
      target: tourRef('customUrl') },
  ], { storageKey: 'lsv_tour_picker_v2' });   // ★ bumped: a new card nobody would see otherwise
  useEffect(() => {
    // Wait for the launch splash to fully dismiss before auto-starting the tour —
    // on first launch the splash holds open on the CONTINUE / power-saving notice,
    // and the tutorial must not draw on top of it. whenDismissed fires immediately
    // on later launches (splash already gone), preserving the original ~1.1s settle.
    let t: ReturnType<typeof setTimeout>;
    const unsub = splashBridge.whenDismissed(() => {
      t = setTimeout(() => { pickerTour.maybeAutoStart(); }, 1100);
    });
    return () => { unsub(); clearTimeout(t); };
    // eslint-disable-next-line react-hooks/exhaustive-deps
  }, []);
  const userLocRef = useRef<{ lat: number; lon: number } | null>(null);

  /** ★ The receiver this departure opened (its URL) — set by the row's press, read once by savePlace. */
  const anchorRef = useRef<string | null>(null);
  /** ★ Save where the list is (assigned once everything it reads exists, below the list's own refs). */
  const savePlaceRef = useRef<() => void>(() => {});
  /** ★ This picker handed its place to the one a reset builds — its own unmount must not save over it. */
  const handedOffRef = useRef(false);

  const openDirectory = useCallback((id: DirectoryId) => {
    anchorRef.current = null;
    setSelectedDir(id);
    setInstances([]); setFilter(''); setError(null); setLoading(true);
    fetchDirectory(id, userLocRef.current?.lat, userLocRef.current?.lon)
      .then((list) => setInstances(list))
      .catch((e: any) => setError(e?.message || 'Failed to load this directory'))
      .finally(() => setLoading(false));
  }, []);

  /* ★ Arrived with a directory to open — see RootStackParamList.openDir. One-shot: the param is
   *  cleared so that a re-render, or coming back to this screen later, does not re-open a list the
   *  user has since navigated away from. Same shape as autoSpy/autoVibe. */
  const openDirFired = useRef(false);
  useEffect(() => {
    const want = route.params?.openDir;
    if (!want) { openDirFired.current = false; return; }
    if (openDirFired.current) return;
    openDirFired.current = true;
    navigation.setParams({ openDir: undefined } as never);
    openDirectory(want as DirectoryId);
  }, [route.params?.openDir, navigation, openDirectory]);

  // Assigned once connectLocal/tryUsbLaunch are defined below; the mount + focus
  // effects (declared above those callbacks) call it through this ref to avoid a
  // use-before-declaration cycle.
  const tryUsbLaunchRef = useRef<null | ((m?: typeof viewMode) => Promise<boolean>)>(null);
  /** ★ connectFav, reachable from the launch effect above it — see the default auto-connect. */
  const connectFavRef = useRef<null | ((f: Favourite) => Promise<void>)>(null);

  useEffect(() => {
    let cancelled = false;

    async function loadAndInit() {
      let mode = await getViewMode();
      if (cancelled) return;
      const { width } = require('react-native').Dimensions.get('window');
      const isSmallScreen = width <= 390;
      if (!mode) {
        if (isSmallScreen) { await setViewMode('accessibility'); mode = 'accessibility'; }
        else { navigation.replace('InstancePicker'); return; }
      } else if (isSmallScreen && mode !== 'accessibility') {
        await setViewMode('accessibility'); mode = 'accessibility';
      }
      setViewModeState(mode);
      setModeReady(true);

      const favs = await getFavourites();
      if (!cancelled) setFavourites(favs);
      const tfavs = await getTcpFavs();
      if (!cancelled) setTcpFavs(tfavs);

      const dEarly = await getDefaultInstance();
      if (!cancelled && dEarly) {
        setDefaultInst(dEarly);
        splashBridge.updateLabel(dEarly.name || dEarly.url);
      }

      // Learn the user's location for distance sorting (used when a directory is
      // opened), but DON'T fetch any directory here — the landing view is the
      // chooser (favourites + directory cards). Directories load on tap.
      // ★★ beta94 an ENTERED place (MY LOCATION) wins — then the phone is not asked at all.
      try {
        const entered = await getEnteredPlace();
        const gps = entered ? null : await getUserLocation();
        if (!cancelled) applyPlaceRef.current(directoryPlace(entered, gps));
      } catch {}
      if (!cancelled) { setLoading(false); }

      // Launched by plugging in an RTL-SDR? Go straight to Local Hardware and skip
      // the default-instance auto-connect below (which would otherwise win the
      // race and open the default server / leave us on the picker).
      if (!cancelled && await tryUsbLaunchRef.current?.(mode)) return;
      if (!cancelled) splashBridge.dismiss();

      // A default instance still auto-connects straight through — unless a
      // vibesdr:// deep link is driving this launch (it owns the session and
      // resets us to its target; auto-connecting to the default would stomp it).
      //
      // WAIT for the cold-start link probe before deciding. getInitialURL() is
      // async, so merely SAMPLING the flag here races it: on a QR cold start the
      // picker could win, auto-connect to the default, and the link would arrive
      // too late (it opened the default instance instead of the scanned one).
      await whenInitialLinkChecked();
      // The WATCH is driving this boot — it has already chosen (or is choosing) a
    // server, so auto-connecting to the default would drag the user straight back to
    // it. Stand down. (`noAutoConnect` is the durable form: we sit BENEATH the
    // watch's target so BACK works, but we must not take over.)
    if (watchTargetPending.claimed || route.params?.noAutoConnect) return;
    if (!cancelled && dEarly && !isDeepLinkActive()) {
        // ★ ANTI-HIJACK. The user deliberately closed the app; a watch heartbeat can relaunch us
        //   headless (a stray ping fired while isReachable was still stale-true). Auto-connecting to
        //   the default here is the hijack — SDR audio pours out mid-call. This is a SECOND path
        //   besides App.tsx's background-boot check (that one can lose the race / misread AppState),
        //   so gate it here too, synchronously before the navigate. Sit on the picker and tell the
        //   wrist we're closed; only an explicit Reopen (or genuine foreground) revives us.
        /* ★★★ NEVER ON A MAC (Stuart 2026-11-03: "just stays on server list and every open"). Every quit on a Mac
         *  runs applicationWillTerminate, which set this latch — and a Mac app OPENS already active, so the AppState
         *  'change' that clears it never fires before this line. The default server never opened again. A Mac has
         *  no watch to relaunch it headless, so the hijack this guards against cannot happen there. */
        if (!isMacHost() && await watchProvider.wasClosedByUser()) {
          watchProvider.setPhoneStatus('closed');
          return;
        }
        /* ★★★ THROUGH THE SAME DETECTION AS A FAVOURITE (2026-09-22). This navigated with NO
         *  serverType, so the screen fell back to 'ubersdr' whatever the default really was — a
         *  VibeServer default was driven by the UberSDR client, and an OWRX or Kiwi default by the
         *  wrong protocol altogether. connectFav re-detects the type on every connect and routes a
         *  VibeServer through connectVibeServer, exactly as tapping the favourite does. */
        if (connectFavRef.current) {
          await connectFavRef.current({ url: dEarly.url, name: dEarly.name } as Favourite);
        } else {
          navigation.navigate('SDR', { baseUrl: dEarly.url, instanceName: dEarly.name, viewMode: mode, serverLongitude: null });
        }
      }
    }

    loadAndInit();
    return () => { cancelled = true; };
  }, []);

  const firstFocusRef = useRef(true);
  useFocusEffect(useCallback(() => {
    getViewMode().then(mode => { if (mode) setViewModeState(mode); });
    // Re-read the default AND favourites on every focus — the SDR menu can
    // set/clear both, and returning here doesn't remount (stale star / missing
    // favourite otherwise).
    getDefaultInstance().then(d => setDefaultInst(d)).catch(() => {});
    // ★ No repair pass any more: 'vibeserver' is a REAL saved type now (it picks the client), so
    // the old one-shot that stripped it would erase what we need. See favourites.ts.
    getFavourites()
      .then(f => setFavourites(f))
      .catch(() => {});
    getTcpFavs().then(f => setTcpFavs(f)).catch(() => {});
    // Skip the initial focus (loadAndInit owns the launch-time USB check — running
    // it here too would race the read-and-clear flag). On LATER focuses (returning
    // from an SDR session), pick up an RTL-SDR that was plugged in while away.
    if (firstFocusRef.current) { firstFocusRef.current = false; return; }
    tryUsbLaunchRef.current?.();
  }, []));

  // mDNS/Bonjour: browse for RTL-TCP servers while the picker is on screen; stop
  // on blur so we don't hold the network browser open during an SDR session.
  // ★ The browse restarts itself on return from the background, and SEARCH AGAIN restarts it by hand (mdnsBrowse.ts).
  useFocusEffect(useCallback(() => {
    setDiscovered([]);
    const stop = startMdnsDiscovery(setDiscovered, setMdnsSearching);
    mdnsRef.current = stop;
    return () => { stop(); mdnsRef.current = null; setDiscovered([]); setMdnsSearching(false); };
  }, []));

  const { font: F, scale } = themeFor(viewMode);
  // ★★ THE DIRECTORY TAKES THE USER'S COLOURS (Stuart, 2026-10-12: "yes colours apply everywhere including
  //   directory if possible"). It used theme.ts's fixed amber; now `directoryPalette` — see there.
  const glass = useGlassTheme();
  const C = useMemo(() => directoryPalette(glass), [glass]);
  /* ★ ONE source for "am I serving?", shared with the loopback rewrite in connectVibeServer —
   *  see services/serving.ts. Two separate pollers could disagree, and the disagreement would be
   *  invisible: the row would say SERVING while the connect path dialled the LAN address. */
  const serving = useServing();

  const normalisedCustomUrl = useMemo(() => {
    let u = customUrl.trim().replace(/\/+$/, '');
    if (u && !u.startsWith('http://') && !u.startsWith('https://')) u = 'http://' + u;
    return u;
  }, [customUrl]);
  /* ★ The favourite this box's address already is. With no scheme typed, the ♡ saves whichever
   *  scheme ANSWERED (GitHub #52), so the https form counts as a match too — otherwise the heart
   *  shows empty for a saved TLS receiver and a second tap saves it twice. */
  const customFav = useMemo(() => {
    const exact = favourites.find(f => f.url === normalisedCustomUrl);
    if (exact) return exact;
    const p = parseServerUrl(customUrl);
    if (!p || p.explicitScheme) return undefined;
    const tls = withScheme(p, 'https').url;
    return favourites.find(f => f.url === tls);
  }, [favourites, normalisedCustomUrl, customUrl]);
  // A pasted sdr:// / spyserver:// link connects but isn't an http receiver — the
  // http favourite/default stars don't apply; it favourites into the SpyServer
  // list (tcpFavs) instead. Non-null = the custom box holds a valid spy link.
  const customSpyTarget = useMemo(
    () => parseSdrUrl(customUrl.trim().replace(/^spyserver:\/\//i, 'sdr://')),
    [customUrl],
  );
  const fs = (base: number) => Math.round(base * scale);

  const isFav = useCallback((url: string) => favourites.some(f => f.url === url), [favourites]);

  const handleToggleFav = useCallback(async (fav: Favourite) => {
    const next = await toggleFavourite(fav, favourites);
    setFavourites(next);
  }, [favourites]);

  // Favourite a custom-URL server: DETECT the backend before saving so an OWRX/Kiwi
  // URL pasted into the box isn't stored (and iconed) as UberSDR — the default that
  // toggleFavourite falls back to. Detection returns null only when the host can't be
  // reached; then keep the old default. connectFav re-detects on connect regardless.
  const favouriteCustomUrl = useCallback(async (url: string, name: string) => {
    // ★★★ GitHub #52: with no scheme typed, `url` is a GUESSED http:// — save the address that
    //   actually ANSWERED (https first), or a TLS-only receiver is saved unreachable for ever.
    const typed = parseServerAddress(customUrl);
    const probed = typed ? await probeServer(typed.host, typed.port, null, typed.url, typed.explicitScheme).catch(() => null) : null;
    const saveUrl = probed && isHttpBackend(probed.type) ? probed.url : url;
    const detected = probed && isHttpBackend(probed.type) ? probed.type : await detectServerType(url).catch(() => null);
    const next = await toggleFavourite({ name, url: saveUrl, serverType: (detected ?? 'ubersdr') as Favourite['serverType'], custom: true }, favourites);
    setFavourites(next);
  }, [favourites, customUrl]);

  // Edit a custom server (pencil): open the sheet seeded from the favourite, and save the edits in
  // place. If the address changed, drop the stored serverType so connectFav re-detects it fresh.
  const openEditFav = useCallback((fav: Favourite) => {
    setEditFav(fav);
    setEditName(fav.name);
    setEditUrl(fav.url);
    setEditPin(null);
    pinForUrl(fav.url).then(setEditPin).catch(() => {});
  }, []);
  const forgetEditPin = useCallback(async () => {
    if (!editFav) return;
    await forgetPinForUrl(editFav.url);
    setEditPin(null);
  }, [editFav]);
  /** Long press on a custom server: Delete, plus Forget when a certificate is trusted for it (GitHub #52). */
  const tcpFavActions = useCallback(async (f: TcpFav) => {
    const pin = f.url ? await pinForUrl(f.url) : null;
    appAlert(f.name, `${f.host}:${f.port}${pin ? `\n\nTrusted certificate (SHA-256)\n${formatFingerprint(pin.sha256)}` : ''}`, [
      { text: 'Cancel', style: 'cancel' },
      ...(pin && f.url ? [{ text: 'Forget certificate', onPress: () => { void forgetPinForUrl(f.url!); } }] : []),
      { text: 'Delete', style: 'destructive' as const, onPress: () => removeTcpFav(f) },
    ]);
  // eslint-disable-next-line react-hooks/exhaustive-deps
  }, [tcpFavs]);
  const saveEditFav = useCallback(async () => {
    if (!editFav) return;
    const url = editUrl.trim();
    const name = editName.trim() || url;
    if (!url) { setEditFav(null); return; }
    const patch: Partial<Favourite> = { name, url, custom: true };
    if (url !== editFav.url) patch.serverType = undefined;   // re-detect on next connect
    const next = await updateFavourite(editFav.url, patch);
    setFavourites(next);
    setEditFav(null);
  }, [editFav, editUrl, editName]);

  // Manual-mode drag reorder: the dragged list mixes headers/directories, but only favourite rows
  // can be picked up, so we persist just the new favourite order (by url) and let listData rebuild
  // the rest into their canonical spots.
  const handleFavDragEnd = useCallback((data: ListItem[]) => {
    const order = data.filter((i): i is Extract<ListItem, { kind: 'custom' }> => i.kind === 'custom').map(i => i.fav.url);
    if (!order.length) return;
    const rank = new Map(order.map((u, i) => [u, i]));
    setFavourites(prev => {
      const next = [...prev].sort((a, b) => (rank.get(a.url) ?? 1e9) - (rank.get(b.url) ?? 1e9));
      saveFavourites(next).catch(() => {});
      return next;
    });
  }, []);

  // Live directory metrics for favourites (normUrl → {dist, snr}). Held in STATE, not written onto
  // the stored favourite — the focus effect reloads favourites from storage on every focus, which
  // used to clobber any snapshot we wrote. Distance here is the server-computed value (works with no
  // location permission — that's why the directory shows km but a client haversine can't).
  const [favMeta, setFavMeta] = useState<FavMeta>({});
  const mergeMeta = useCallback((list: SDRInstance[]) => {
    if (!list.length) return;
    setFavMeta(prev => {
      const next = { ...prev };
      for (const i of list) {
        const k = normUrl(i.url);
        const snr = i.bestSnr;
        const dist = i.distance ?? (i.latitude != null && i.longitude != null && userLocRef.current
          ? haversineKm(userLocRef.current.lat, userLocRef.current.lon, i.latitude, i.longitude) : null);
        const cur = next[k];
        next[k] = { dist: dist ?? cur?.dist ?? null, snr: snr ?? cur?.snr ?? null,
                    lat: i.latitude ?? cur?.lat ?? null, lon: i.longitude ?? cur?.lon ?? null };
      }
      return next;
    });
  }, []);

  // Merge whatever directory the user opens.
  useEffect(() => { mergeMeta(instances); }, [instances, mergeMeta]);

  /* ★★ beta94 MY LOCATION in use: the distances, the NEAR sort and the favourites' km follow it at once — worked out again
   *  here from each server's own position (no re-fetch, nothing sent anywhere). */
  const applyPlace = useCallback((p: LocalPlace | null) => {
    setMyPlace(p);
    const loc = p ? { lat: p.lat, lon: p.lon } : null;
    userLocRef.current = loc;
    setHasLocation(!!loc);
    setInstances(list => relocate(list, loc));
    setFavMeta(m => relocateMeta(m, loc));
  }, []);
  applyPlaceRef.current = applyPlace;
  // ★ Changed in the SATELLITE box or the spots map's city picker (or here): this list hears it, no restart.
  useEffect(() => onEnteredPlaceChange((e) => {
    if (e) { applyPlaceRef.current({ ...e, src: 'entered' }); return; }
    phoneLocationIfAllowed().then(g => applyPlaceRef.current(directoryPlace(null, g))).catch(() => {});
  }), []);
  const closePlace = useCallback(() => { setPlaceOpen(false); setPlaceText(''); }, []);
  /** A town or locator: a locator decodes offline; a town asks the geocoder once (resolveLocation, as everywhere). */
  const placeUseText = useCallback(async () => {
    const t = placeText.trim();
    if (!t || placeBusy) return;
    setPlaceBusy(true);
    try {
      const r = await resolveLocation(t);
      if (!r) { appAlert('Not found', MY_PLACE_NOT_FOUND); return; }
      await setEnteredPlace(r);   // → onEnteredPlaceChange → applyPlace
      closePlace();
    } finally { setPlaceBusy(false); }
  }, [placeText, placeBusy, closePlace]);
  /** The phone's location (the OS asks if it has not yet); an entered place is dropped — this is the user's choice now. */
  const placeUsePhone = useCallback(async () => {
    if (placeBusy) return;
    setPlaceBusy(true);
    try {
      const g = await getUserLocation();
      if (!g) { appAlert('Location not allowed', myPlaceDenied(Platform.OS)); return; }
      await setEnteredPlace(null);
      applyPlaceRef.current(directoryPlace(null, g));
      closePlace();
    } finally { setPlaceBusy(false); }
  }, [placeBusy, closePlace]);
  /** CLEAR an entered place: the phone's location where already allowed (no prompt), else none. */
  const placeClear = useCallback(async () => {
    await setEnteredPlace(null);
    closePlace();
  }, [closePlace]);

  // Eagerly harvest ALL directories once on mount so Nearest/SNR have data the moment the user taps
  // the chip — the chooser itself never opens a directory, so favourites would otherwise be blank.
  const enrichedRef = useRef(false);
  useEffect(() => {
    if (enrichedRef.current) return;
    enrichedRef.current = true;
    (async () => {
      await Promise.all(DIRECTORIES.map(async d => {
        try { mergeMeta(await fetchDirectory(d.id, userLocRef.current?.lat, userLocRef.current?.lon)); }
        catch { /* one directory failing must not abort the rest */ }
      }));
    })();
  }, [mergeMeta]);

  const connect = useCallback(async (url: string, name: string, password?: string, serverLongitude?: number | null, serverType?: 'ubersdr' | 'kiwi' | 'web888' | 'owrx' | 'fmdx', compatOnly?: boolean) => {
    if (!url) return;
    const cleaned = url.trim().replace(/\/$/, '');
    // ★★★ THE OWNER DOES NOT ALLOW THIRD-PARTY APPS — go straight to their web page. No ident
    //     prompt, no checkConnection, no socket: trying would take a slot on someone's radio and
    //     end in a silent close ten seconds later, arriving here anyway. Also skips the KiwiSDR
    //     ident prompt below, which would be asking for a callsign to use a path we are not taking.
    if (compatOnly) {
      registerFavouriteVisit(cleaned).then(setFavourites).catch(() => {});
      // serverType is narrowed here: 'fmdx' routes to the Tuner screen above and never reaches
      // this line, but the SDR route's own union does not include it.
      navigation.navigate('SDR', {
        baseUrl: cleaned, instanceName: name, viewMode, compatOnly: true,
        serverType: serverType === 'fmdx' ? undefined : serverType,
      });
      return;
    }
    // ★★ V12 two servers: the server already playing in the background, picked again — go BACK to it, BEFORE anything
    //   touches it (checkConnection registers a session on an UberSDR). A second session on the same receiver would be a
    //   second slot for the same person — UberSDR and Kiwi count listeners (dualMix.sameServer, by base URL).
    if (isSolo({ baseUrl: cleaned, serverType: serverType ?? 'ubersdr' })) { backToSolo(); return; }
    // Most-Used tally: connecting to a favourite (server or custom URL) bumps its visit count so
    // it floats to the top under the default sort. No-op if this isn't a favourite.
    registerFavouriteVisit(cleaned).then(setFavourites).catch(() => {});
    // FM-DX Webserver: distinct tuner screen, and checkConnection (UberSDR-shaped)
    // doesn't apply — the adapter opens the /text WS itself.
    if (serverType === 'fmdx') {
      navigation.navigate('Tuner', { baseUrl: cleaned, instanceName: name, viewMode });
      return;
    }
    // KiwiSDR: capture a name/callsign once (saved like the VibeServer PIN). Many Kiwis refuse
    // anonymous or require an ident — so ensure one exists before connecting. Prompt only when
    // it's empty; thereafter the adapter loads and sends it silently.
    // ★ Web-888 too — same server code, same `SET ident_user`, same owner restrictions.
    if (isKiwiProtocol(serverType)) {
      const id = await getKiwiIdent();
      if (!id) {
        setIdentPrefill('');
        setIdentModal({ connect: { url: cleaned, name, password, lon: serverLongitude, type: serverType } });
        return;
      }
    }
    setConnecting(true);
    try {
      const result = await checkConnection(cleaned, password);
      if (result.passwordRequired && !password) {
        setConnecting(false);
        setPwModal({ url: cleaned, name });
        return;
      }
      if (!result.allowed) {
        setConnecting(false);
        appAlert('Connection Refused', result.reason ?? 'Server refused connection');
        return;
      }
      setConnecting(false);
      navigation.navigate('SDR', { baseUrl: cleaned, instanceName: name, password, viewMode, serverLongitude, serverType });
    } catch (e: any) {
      setConnecting(false);
      appAlert('Connection Error', e.message ?? 'Could not reach server');
    }
  }, [navigation, viewMode]);

  // ★★★ NAME THE RADIO THAT IS ACTUALLY PLUGGED IN. This heading was the literal string
  //   "RTL-SDR", written when a dongle was the only thing we could open — so plugging in an
  //   Airspy HF+ announced "RTL-SDR", and with nothing attached the failures said "No RTL-SDR
  //   found" to someone who may never own one. ([[else_means_dongle_trap]] again: two supported
  //   radios means "a device we know" no longer implies "a dongle".)
  //
  //   listDevices() now reports `label` per device, so we ask instead of assuming. Empty until
  //   the answer arrives, and "USB SDR" if something is attached that we cannot name — never a
  //   guess at the model. Android only; iOS has no USB host SDR.
  const [localSdrLabel, setLocalSdrLabel] = useState('');
  /** ★★★ THE RADIO WAS JUST PLUGGED IN — SAID, NOT ASKED. See tryUsbLaunch(). */
  const [usbJustAttached, setUsbJustAttached] = useState('');
  /* ★★★ ASK AGAIN — A SINGLE ATTEMPT ON MOUNT SILENTLY LOSES THE DONGLE.
   *
   *  ★★★ THE FAULT THIS FIXES. This ran once, on mount, and began
   *          if (!Local?.listDevices) return;
   *      — so if the native module was not registered YET, the picker gave up for ever: no retry,
   *      no error, and `localSdrLabel` stayed empty, which is exactly how the screen says "there
   *      is no radio attached". Stuart, 2026-09-08: "it was not a thing before the radio always
   *      appeared and worked" — and it is intermittent, because it is a race with module
   *      registration. Seen on the Xcover straight after an install: the dongle was enumerated by
   *      the kernel (0bda:2838 Blog V4) and the app showed no local radio at all until it was
   *      relaunched. A user would conclude their dongle is not supported.
   *  ★★ TWO SEPARATE CAUSES, ONE SYMPTOM, so the fix has to cover both:
   *      · the module answering late  -> retry briefly rather than bail on the first miss;
   *      · a dongle plugged in AFTER this screen was built -> re-ask whenever it regains focus,
   *        which is also the moment somebody returns from plugging one in.
   *  ★ Bounded: ten tries, 300 ms apart. A module that has not appeared in three seconds is not
   *    coming, and a picker that polls for ever would keep a phone awake for nothing.
   *  ★ There is no USB-attach EVENT to subscribe to — the native side exposes only
   *    consumeUsbLaunch(), a one-shot flag for "this launch was caused by an attach" — so focus
   *    is the honest trigger rather than a listener that does not exist. */
  useFocusEffect(useCallback(() => {
    if (Platform.OS !== 'android') return;
    let alive = true;
    let tries = 0;
    let timer: ReturnType<typeof setTimeout> | null = null;
    const ask = () => {
      if (!alive) return;
      const Local = (NativeModules as any).VibeLocalSDR;
      if (!Local?.listDevices) {
        if (++tries <= 10) timer = setTimeout(ask, 300);
        return;
      }
      Local.listDevices()
        .then((devs: Array<{ label?: string }>) => {
          if (!alive) return;
          if (!devs?.length) { setLocalSdrLabel(''); return; }
          // More than one attached and we cannot say which the "Listen" row will open
          // (openAndProbe takes the first), so stay generic rather than name the wrong one.
          setLocalSdrLabel(devs.length === 1 ? (devs[0]?.label || 'USB SDR') : 'USB SDR');
        })
        .catch(() => { if (alive) setLocalSdrLabel(''); });
    };
    ask();
    return () => { alive = false; if (timer) clearTimeout(timer); };
  }, []));

  // V4 local hardware (Android only): start the on-device shim (an RTL-SDR or Airspy HF+ over
  // USB OTG) and connect to it on localhost. Audio rides /ws/audio (external
  // PCM); spectrum/control reuse the UberSDR path against ws://127.0.0.1.
  const connectLocal = useCallback(async (modeOverride?: typeof viewMode) => {
    const Local = (NativeModules as any).VibeLocalSDR;
    if (!Local?.startSpectrum) { appAlert('Local Hardware', 'Not available on this build.'); return; }
    setConnecting(true);
    try {
      // NB: the shim's WS stays bound to localhost (default). VibeServer will later
      // opt into LAN serving behind the sharing screen + PIN; until that auth path
      // exists we must NOT call setServeOnLan(true) — it would expose unauthenticated
      // tuning control to the whole network.
      const res = await Local.startSpectrum({
        // fftSize 8192 over 2.4 MHz ≈ 293 Hz/bin (sharp AM/SSB); fftRate 10 to
        // match UberSDR's line cadence so the waterfall interpolation lines up.
        centerFreq: 100_000_000, sampleRate: 2_400_000, fftSize: 8192, fftRate: 10, mode: 'wfm',
      }) as { port: number; wsBaseUrl: string; radioKind?: string; radioSerial?: string };
      setConnecting(false);
      navigation.navigate('SDR', {
        baseUrl: res.wsBaseUrl, instanceName: 'Local Hardware', viewMode: modeOverride ?? viewMode,
        // ★ The on-device shim IS a VibeServer — same binary as the LAN one. See the note
        //   at the connectVibeServer navigate() for why this used to say 'ubersdr'.
        serverType: 'vibeserver', isLocal: true, localPort: res.port,
        localGen: newLocalSession(),
        // ★ Which radio — the key its settings are remembered under (see SDRScreen localDeviceKey).
        localRadio: res.radioKind ? `${res.radioKind}:${res.radioSerial ?? ''}` : undefined,
      });
    } catch (e: any) {
      setConnecting(false);
      // ★ Same rule as the connect prompt: three radios are supported, so do not name one.
      appAlert('Local Hardware', e?.message ?? 'Could not start local SDR. Is a radio plugged in via USB OTG?');
    }
  }, [navigation, viewMode]);

  /* ★★ V12 TWO SERVERS AT ONCE — "Listen to a 2nd server" brought us here with the first one still playing
   *  (src/services/dualServer.ts). The banner at the top says so, and offers the way back to it and the way to stop it.
   *  Picking another server — any kind (dualMix.audioKindOf) — makes it server 2; picking something that cannot take part
   *  (this device's own radio, RTL-TCP) ends the first (its screen does, as it opens). */
  const dual = useDual();
  const dualSolo = dual.phase === 'picking' ? dual.sides[0] ?? null : null;
  /** Back to the server still playing — its screen comes back as the same listener and adopts the running audio. */
  const backToSolo = useCallback(() => {
    const p = returnToSolo();
    if (!p) return;
    // ★ No restorePlace: only connectVibeServer's reset builds a restoring picker (test_picker_return.ts).
    navigation.reset({ index: 1, routes: [
      { name: 'InstancePicker', params: { noAutoConnect: true } },
      { name: dualScreenOf(p), params: p },   // ★ an FM-DX side comes back on its own screen
    ] } as never);
  }, [navigation]);

  // Connect to a remote VibeServer (a shim shared over the LAN). Same client
  // wiring as Local Hardware (spectrum via /ws/user-spectrum, audio via /ws/audio)
  // but pointed at a LAN host, with the PIN resolved to an auth suffix. No local
  // shim is started — the radio lives on the serving phone.
  const connectVibeServer = useCallback(async (host: string, port: number, name: string, pin: string,
                                              base?: string, adminPw?: string,
                                              adminTakeover?: boolean, tune?: LinkTune,
                                              via?: { lan?: boolean }) => {
    setConnecting(true);
    /* ★★★ LISTENING TO OUR OWN SERVER GOES OVER LOOPBACK — Stuart: "loopback like the mac".
     *  mDNS advertises the LAN address, so without this a phone serving and listening to itself
     *  sends every waterfall frame out to the router and back: latency for nothing, and a session
     *  that dies the moment the Wi-Fi does. loopbackIfSelf is a no-op for every other server, and
     *  it reads the SAME cached status the SERVING pill draws from, so the two cannot disagree
     *  about whether this address is us. */
    host = loopbackIfSelf(host, port);
    // ★★ V12 two servers: the server already playing in the background, picked again — go BACK to it. A second
    //   session on the same receiver would be a second listener taking a second slot for the same person.
    if (isSolo({ localHost: host, localPort: port })) { setConnecting(false); backToSolo(); return; }
    // ★ The probed address wins — see the note in the router. `http://host:port` is only the
    //   fallback for the paths that never probed (mDNS discovery on a LAN).
    //   ★ ...except when we just rewrote the host to loopback: `base` was probed over the LAN and
    //     would send us straight back out to the router, defeating the rewrite above.
    const baseUrl = (host === '127.0.0.1') ? `http://127.0.0.1:${port}` : (base || `http://${host}:${port}`);
    let authSuffix = '';
    /* ★★ resolveVibeAuth is a LAN fetch, and it is the one step UberSDR's path does not have —
     *  named in the open-issue notes as part of what makes this route different. Bracketed by
     *  crumbs so a slow or failing auth is visible as a DURATION, not inferred. */
    crumb(`connectVibeServer ${baseUrl} — resolving auth`);
    try {
      authSuffix = await resolveVibeAuth(baseUrl, pin);
    } catch {
      crumb('connectVibeServer: AUTH FAILED');
      setConnecting(false);
      // ★ Same rule as the autoVibe probe above: a connect that ends in an alert on the phone must
      //   not leave a watch drawing "Starting VibeSDR…" for a session that will never begin.
      watchProvider.setPhoneStatus('pick');
      watchTargetPending.claimed = false;
      watchProvider.holdAwake(false);
      appAlert('VibeServer', `Could not reach ${host}:${port}. Is it on the same network?`);
      return;
    }
    crumb('connectVibeServer: auth resolved, resetting to SDR');
    setConnecting(false);
    /* ★★★ RESET, NOT navigate — AND THIS IS THE WHOLE OF "VIBESERVER PATH ONLY".
     *
     *  `navigate` PUSHES, and a push is an ANIMATED UIKit view-controller transition. UIKit does
     *  not run those while the app is in the background, and RNSScreenStack defers its update while
     *  a transitionCoordinator is live (RNSScreenStack.mm:599) with `didMoveToWindow` as its only
     *  retry — which never fires again, because the window does not change. So on a watch-driven
     *  connect the push was accepted by React, deferred by UIKit, and never applied: React reported
     *  "nav: [InstancePicker > SDR] index=1" while the native stack held an EMPTY
     *  UIViewControllerWrapperView. 12 views against a healthy 441.
     *
     *  ★★★ EVERY OTHER BACKEND ALREADY DOES IT THIS WAY. goTo() in App.tsx lands with a single
     *      reset — `index: 1, routes: [InstancePicker, target]` — which RN Screens applies as a
     *      wholesale setViewControllers with NO transition to defer. That is the entire reason
     *      UberSDR and FM-DX cold-boot from Buddy perfectly and only VibeServer went black.
     *      Stuart asked the question that found it: "why does this only affect VibeServer?"
     *  ★★ Same shape as this file's other resets, and the picker stays beneath so Back still goes
     *     somewhere. Identical result on a foreground connect, where a push would have worked
     *     anyway — so this is not a special case for the watch, it is the ONE way we navigate.
     *  ★ The session is untouched: this replaces the controller list, it does not remount the
     *    React tree, so nothing that is already playing is disturbed. */
    /* ★★★ …AND THE NEW PICKER COMES BACK TO THE SAME PLACE (Stuart, 2026-10-27). This reset builds a NEW picker, so
     *  the old one's directory, search and scroll went with it and Back landed at the top level. The place is saved
     *  now and the new picker adopts it (`restorePlace`) — see src/utils/pickerReturn.ts, including why keeping the
     *  old picker's key instead would bring back the very push this reset exists to avoid. */
    savePlaceRef.current();
    handedOffRef.current = true;
    navigation.reset({
      index: 1,
      routes: [
        { name: 'InstancePicker', params: { noAutoConnect: true, restorePlace: true } },
        { name: 'SDR', params: {
            baseUrl, instanceName: name, viewMode,
            /* ★★★ 'vibeserver', NOT 'ubersdr'. This line is where the type was flattened, and it
             *  is the source of a year of confusion: the app then built an UberSDRClient for a
             *  VibeServer, showed the UberSDR logo, offered UberSDR admin pages that 404, and let
             *  the client discover what it really was from a message that arrives after every
             *  connect-time decision has been made. createBackend() now has a 'vibeserver' arm and
             *  VibeServerClient knows what it is before a socket opens — see SdrWsClient.ts. */
            serverType: 'vibeserver', isLocal: true, localPort: port,
            localHost: host, authSuffix,
            localGen: newLocalSession(),
            /* ★ Loopback only: the owner listening to their own server is admin by definition, so
             *  the receiver screen unlocks itself instead of asking for a password the phone
             *  already holds. SDRScreen proves it against the server exactly as a typed one. */
            autoAdminPw: adminPw || undefined,
            /* ★ Only when the owner answered "Continue" to the in-use warning: the takeover flag
             *  is one-shot and deliberate, never a property of connecting over loopback. */
            autoTakeover: adminTakeover || undefined,
            // ★ A vibesdr:// link's tune (see linkVibe) — first connect only, as for any link.
            ...(tune ? { deepLink: true, initialFreq: tune.freq, initialMode: tune.mode, initialZoom: tune.zoom } : null),
            /* ★ V12 SAME NETWORK → GO DIRECT: a directory server reached at its LAN address instead of the tunnel
             *  (openDirectoryVibeServer) — the receiver screen says "local network" under the server's name. */
            ...(via?.lan ? { viaLan: true } : null),
          } },
      ],
    } as never);
  }, [navigation, viewMode, backToSolo]);

  /* ★★★ LISTEN TO OUR OWN RUNNING SERVER, OVER 127.0.0.1.
   *
   *  ★ Loopback, not the LAN address mDNS advertises — Stuart: "loopback like the mac". Otherwise
   *    every waterfall frame goes out to the router and back: latency for nothing, and a session
   *    that dies the moment the Wi-Fi does. Serving and listening on one phone has to keep working
   *    when the network does not.
   *
   *  ★★ THE OWNER GETS PRIORITY, but is ASKED first. On a single-user server, or one with every
   *     slot taken, connecting displaces somebody who is listening right now — so the warning is
   *     not a formality, it is the only notice that person's session is about to end. Cancel is
   *     the default-safe half of the pair.
   *
   *  ★★★ ADMIN COMES FROM THE PASSWORD, NOT FROM THE SOURCE ADDRESS. It is tempting to have the
   *      server simply trust 127.0.0.1 and hand it admin — and it would be a hole: a reverse proxy
   *      makes EVERY visitor look like 127.0.0.1, which has already silently disabled the session
   *      limit for us once, and local_sdr_shim.cpp carries its own note about the same address.
   *      We are the owner and we hold the admin password, so we prove it the ordinary way and the
   *      server's rule stays "whoever knows the secret", which is true from any address.
   */
  const connectLoopback = useCallback(async () => {
    const s = servingNow();
    if (!s.running) { connectLocal(); return; }
    const full = s.listeners > 0 && (s.maxUsers <= 1 || s.listeners >= s.maxUsers);
    const go = async (takeover: boolean) => {
      const pw = (await AsyncStorage.getItem('vs_adminpw')) || '';
      connectVibeServer('127.0.0.1', s.port, 'This phone (loopback)', '', undefined, pw, takeover);
    };
    if (!full) { void go(false); return; }
    appAlert(
      'Server in use',
      s.maxUsers <= 1
        ? 'This server allows one listener at a time. Connecting will disconnect the current user.'
        : `All ${s.maxUsers} slots are in use. Connecting will disconnect the current user.`,
      [{ text: 'Back', style: 'cancel' }, { text: 'Continue', onPress: () => { void go(true); } }],
    );
  }, [connectLocal, connectVibeServer]);

  /** Ask for a VibeServer PIN. Resolves with what was typed and whether to save it, or null on
   *  Cancel.
   *  ★★★ ANDROID HAS NO Alert.prompt (Stuart, 2026-10-16: "Android devices cannot connect to a PIN
   *      protected server as no popup for it shows"). The else-branch here used to connect with
   *      the saved PIN or none, so a PIN server could never be opened from an Android phone. iOS
   *      keeps its native prompt; everything else gets VibePinPrompt, the same question in the
   *      app's popup skin. */
  const askVibePin = useCallback((name: string, initial: string, note?: string) =>
    new Promise<{ pin: string; save: boolean } | null>((resolve) => {
      const body = `Enter the PIN for ${name}`;
      // ★★ NOT WITH A PAD OR KEYBOARD (controller audit, 2026-10-20): Alert.prompt is a native dead end for a pad, and
      //    the list behind it kept moving. Then iOS takes VibePinPrompt too — an overlay with keys of its own.
      if (Platform.OS === 'ios' && (Alert as any).prompt && !keyboardModeNow()) {
        (Alert as any).prompt(
          'VibeServer PIN', note ? `${note}\n\n${body}` : body,
          [{ text: 'Cancel', style: 'cancel', onPress: () => resolve(null) },
           { text: 'Connect', onPress: (pin?: string) => resolve({ pin: pin ?? '', save: false }) },
           { text: 'Save & Connect', onPress: (pin?: string) => resolve({ pin: pin ?? '', save: true }) }],
          'plain-text', initial, 'number-pad');
        return;
      }
      pinAskResolve.current?.(null);          // a stale box is a cancelled one
      pinAskResolve.current = resolve;
      setPinAsk({ name, initial, note });
    }), []);
  const finishPinAsk = useCallback((a: { pin: string; save: boolean } | null) => {
    const r = pinAskResolve.current;
    pinAskResolve.current = null;
    setPinAsk(null);
    r?.(a);
  }, []);

  // Tap a discovered/typed VibeServer: prompt for the PIN if it needs one, with a
  // saved PIN pre-filled (per host:port) so the user need not retype it. "Save &
  // Connect" persists the entered PIN; "Connect" uses it just this once.
  /* ★★★ A WRONG PIN ASKS AGAIN (2026-10-16). The PIN is checked with /vibeserver/auth/verify — a
   *  free GET, the same gate as the socket — BEFORE we leave the picker. It used to go straight to
   *  the receiver screen, where the server refuses the socket with a 401 and the listener sat on a
   *  radio that never started, with nowhere to type the right PIN. A saved PIN the server refuses
   *  is forgotten (the owner has changed it), and the box comes back saying so.
   *  ★★ A locked-out address is told it is locked out, not "wrong PIN" — retyping a correct PIN
   *     into the backoff only extends it. ★ Anything the check cannot answer (an older server
   *     with no /verify, a network blip) connects as before and lets connectVibeServer report. */
  const openVibeServer = useCallback(async (host: string, port: number, name: string, needsPin: boolean,
                                            base?: string, tune?: LinkTune, via?: { lan?: boolean }) => {
    if (!needsPin) { connectVibeServer(host, port, name, '', base, undefined, undefined, tune, via); return; }
    const key = `vs_pin:${host}:${port}`;
    let saved = '';
    try { saved = (await AsyncStorage.getItem(key)) ?? ''; } catch {}
    // ★ The address connectVibeServer will use, so the check asks the same door the socket will.
    const checkBase = loopbackIfSelf(host, port) === '127.0.0.1'
      ? `http://127.0.0.1:${port}` : (base || `http://${host}:${port}`);
    let initial = saved;
    let note: string | undefined;
    for (;;) {
      const ans = await askVibePin(name, initial, note);
      if (!ans) { crumb('openVibeServer: PIN cancelled'); return; }
      // ★ An empty Connect means "the one you already have", as the iOS prompt always did.
      const pin = (ans.pin || initial).trim();
      if (!pin) { initial = ''; note = 'Enter a PIN to connect.'; continue; }
      setConnecting(true);
      const chk = await checkVibePin(checkBase, pin);
      setConnecting(false);
      crumb(`openVibeServer: PIN check ${chk.result}`);
      if (chk.result === 'wrong') {
        if (saved && pin === saved) { AsyncStorage.removeItem(key).catch(() => {}); saved = ''; }
        initial = '';
        note = 'That PIN was not accepted.';
        continue;
      }
      if (chk.result === 'locked') {
        const mins = chk.lockedFor ? Math.max(1, Math.ceil(chk.lockedFor / 60)) : 0;
        appAlert('VibeServer',
          `Too many wrong PINs from this device. ${mins ? `Try again in about ${mins} minute${mins === 1 ? '' : 's'}.` : 'Try again later.'}`);
        return;
      }
      if (ans.save) AsyncStorage.setItem(key, pin).catch(() => {});
      connectVibeServer(host, port, name, pin, base, undefined, undefined, tune, via);
      return;
    }
  }, [connectVibeServer, askVibePin]);

  /**
   * ★★★ A VIBESERVER FROM THE DIRECTORY IS STILL A VIBESERVER. The generic `connect` path probes
   *     an unknown host and speaks the UberSDR wire; ours has its own route with the PIN prompt,
   *     the saved-PIN store and `resolveVibeAuth`. Sending a directory row down the generic path
   *     would have met a PIN-protected club receiver with a bare failure and no way to answer.
   * ★★ The listing's address is HTTPS on our own zone, so `base` carries it whole — host and port
   *    exist only to key the saved PIN, and 443 is right for every tunnelled listing.
   */
  /* ★★★ V12 SAME NETWORK → GO DIRECT (Stuart, 2026-10-30: his own Lenovo, opened from the directory, went out through
   *     the tunnel and back — ~80 ms, a 390 ms jitter buffer, 3-4 s drops — and he wants it to "work on the app too").
   *     The directory sends `lan` only when this phone is on that server's network; it is PROVED here first
   *     (src/utils/lanDirect.ts: the server's own HMAC answer, ~1.5 s at most) and only then used — host and port
   *     become the LAN ones, so the saved PIN, resolveVibeAuth and the radio list all ask the same box over the LAN,
   *     exactly as a server found by mDNS does. Not proved (guest Wi-Fi, a carrier NAT, a different box at that
   *     address, nothing there) → the tunnel, as it always was. */
  const openDirectoryVibeServer = useCallback(async (inst: SDRInstance) => {
    if (inst.lan) {
      setConnecting(true);
      const near = await proveLan(inst.lan, rnLanFetch).catch(() => null);
      setConnecting(false);
      crumb(`openDirectoryVibeServer: LAN ${near ? 'proved ' + near : 'not proved — tunnel'}`);
      const i = near ? near.lastIndexOf(':') : -1;
      if (near && i > 0) {
        openVibeServer(near.slice(0, i), parseInt(near.slice(i + 1), 10), inst.name, !!inst.needsPin,
                       `http://${near}`, undefined, { lan: true });
        return;
      }
    }
    let host = '', port = 443;
    try {
      const u = new URL(inst.url);
      host = u.hostname;
      port = u.port ? parseInt(u.port, 10) : (u.protocol === 'http:' ? 80 : 443);
    } catch { host = inst.url; }
    if (!host) return;
    openVibeServer(host, port, inst.name, !!inst.needsPin, inst.url);
  }, [openVibeServer]);

  // Route straight into Local Hardware when the app was launched/resumed by
  // plugging in an RTL-SDR (USB_DEVICE_ATTACHED). Returns true if it claimed the
  // launch, so the caller skips the default-instance auto-connect. Native flag is
  // read-and-cleared, so it fires once per attach.
  /* ★ No longer takes the view mode: nothing here connects any more, so there is no connection
   *  for it to steer. Callers pass it harmlessly; the signature keeps them compiling. */
  const tryUsbLaunch = useCallback(async (_modeArg?: typeof viewMode): Promise<boolean> => {
    const Local = (NativeModules as any).VibeLocalSDR;
    if (!Local?.consumeUsbLaunch) return false;
    let pending = false;
    try { pending = await Local.consumeUsbLaunch(); } catch { pending = false; }
    if (!pending) return false;
    splashBridge.dismiss();

    // ★★★ ASK NOW, DO NOT WAIT FOR THE EFFECT. This prompt's whole trigger is a COLD LAUNCH
    //   caused by plugging a radio in, and the `localSdrLabel` effect resolves asynchronously —
    //   so the one moment we most need the name is the moment least likely to have it yet.
    //   Reading the state alone would leave the Airspy owner on the generic wording almost
    //   every time, which is most of the bug still unfixed.
    let label = localSdrLabel;
    if (!label) {
      try {
        const devs = await Local.listDevices?.();
        if (devs?.length) label = devs.length === 1 ? (devs[0]?.label || 'USB SDR') : 'USB SDR';
      } catch { /* stay with the neutral wording */ }
    }

    // Let the user pick how to use the just-plugged-in radio: listen on this
    // device, or share it over the network as an RTL-TCP server. (Falls straight
    // through to listen if the server path isn't available on this build.)
    //
    // ★★ NAME THE RADIO THAT WAS ACTUALLY PLUGGED IN. This said "RTL-SDR connected" /
    //    "this dongle" unconditionally, so plugging in an Airspy HF+ — the very act that
    //    raised this prompt — was greeted by the name of a different radio. The heading a few
    //    hundred lines up was fixed for exactly this reason and THIS one was missed, which is
    //    the [[else_means_dongle_trap]] surviving in the one place a user cannot avoid seeing
    //    it (Stuart, 2026-08-01).
    // ★ listDevices() has already given us `localSdrLabel` (the USB product name, or "USB SDR"
    //   when it cannot be named). It is empty only if that lookup has not landed yet, so fall
    //   back to the neutral wording rather than to a guess at the model.
    /* ★★★ A QUESTION NOBODY IS THERE TO ANSWER IS A BLOCKED SERVER.
     *
     *  This used to be a modal: "how would you like to use this radio?", Listen / Share / Cancel.
     *  It read well with a person holding the phone, and it was a TRAP the rest of the time.
     *  ★★ THE XCOVER, 2026-09-22, COLD-BOOTING AFTER ITS BATTERY DIED. Android 11 enumerated the
     *     dongle on the way up, fired USB_DEVICE_ATTACHED, and launched us — everything needed for
     *     the server to come back by itself. What stopped it was this alert, sitting on screen
     *     waiting for a tap in a garage. (It also disproves the premise written in
     *     VibeServerRestore, that a phone's OTG stack never enumerates a dongle attached while it
     *     was off: this one does. The main app's start-on-boot follows separately.)
     *  ★★ AND EVEN "Listen" WOULD HAVE BLOCKED IT. connectLocal() opens the USB device, so
     *     defaulting to it — which the no-server branch did — takes the dongle the server wants.
     *     Nothing is auto-connected on an attach any more, on any build.
     *  ★ What replaces it is a LINE, not a question (Stuart's design): the radio's name over the
     *    two choices that are already on this screen. It confirms the app has seen the dongle —
     *    the one thing the alert was genuinely good for — and then gets out of the way.
     *    The user is where the decision belongs; an empty room is not a user. */
    setUsbJustAttached(label || 'SDR');
    return true;
    // ★ localSdrLabel IS A DEPENDENCY — without it this closure captures the empty first
    //   render and the line falls back to the generic wording forever.
  }, [localSdrLabel]);
  tryUsbLaunchRef.current = tryUsbLaunch;

  // RTL-TCP: connect to an rtl_tcp server (host:port) over the network and run the
  // same on-device shim against it — no USB, so this also works on iOS. Reuses the
  // local-SDR wiring (isLocal) with isTcp set for the RTL-TCP icon/labels.
  const connectTcp = useCallback(async (host: string, port: number, name: string) => {
    const Local = (NativeModules as any).VibeLocalSDR;
    if (!Local?.startTcp) { appAlert('RTL-TCP', 'Not available on this build.'); return; }
    setConnecting(true);
    try {
      // Default to 20m USB — most rtl_tcp sources people add are HF (e.g. UberSDR
      // 0–30 MHz); the persisted last-tune overrides this on the SDR screen.
      const res = await Local.startTcp({
        host, port,
        centerFreq: 14_100_000, sampleRate: 2_400_000, fftSize: 8192, fftRate: 10, mode: 'usb',
      }) as { port: number; wsBaseUrl: string };
      setConnecting(false);
      navigation.navigate('SDR', {
        baseUrl: res.wsBaseUrl, instanceName: name || `${host}:${port}`, viewMode,
        // ★ The on-device shim IS a VibeServer — same binary as the LAN one. See the note
        //   at the connectVibeServer navigate() for why this used to say 'ubersdr'.
        serverType: 'vibeserver', isLocal: true, isTcp: true, localPort: res.port,
        tcpHost: host, tcpPort: port, localGen: newLocalSession(),
      });
    } catch (e: any) {
      setConnecting(false);
      appAlert('RTL-TCP', e?.message ?? `Could not connect to ${host}:${port}. Is rtl_tcp running and reachable?`);
    }
  }, [navigation, viewMode]);

  // SpyServer-compatible: same wiring as connectTcp (network IQ -> on-device shim),
  // so demod/decoders/audio work unchanged, on iOS too. The server dictates the
  // sample rate, so we don't ask for one.
  const connectSpy = useCallback(async (host: string, port: number, name: string,
                                       sessionLimitMins?: number) => {
    const Local = (NativeModules as any).VibeLocalSDR;
    if (!Local?.startSpyServer) { appAlert('SpyServer', 'Not available on this build.'); return; }
    setConnecting(true);
    try {
      const res = await Local.startSpyServer({
        host, port,
        centerFreq: 100_000_000, fftSize: 8192, fftRate: 10, mode: 'wfm',
      }) as { port: number; wsBaseUrl: string };
      setConnecting(false);
      navigation.navigate('SDR', {
        baseUrl: res.wsBaseUrl, instanceName: name || `${host}:${port}`, viewMode,
        // ★ The on-device shim IS a VibeServer — same binary as the LAN one. See the note
        //   at the connectVibeServer navigate() for why this used to say 'ubersdr'.
        serverType: 'vibeserver', isLocal: true, isTcp: true, localPort: res.port,
        tcpHost: host, tcpPort: port, localGen: newLocalSession(),
        sessionLimitMins,
      });
    } catch (e: any) {
      setConnecting(false);
      appAlert('SpyServer', e?.message ?? `Could not connect to ${host}:${port}.`);
    }
  }, [navigation, viewMode]);

  /**
   * THE ROUTER. One place that turns a BackendType into the right connect call.
   *
   * Every backend used to be reached by its own hard-coded entry point, which is
   * why the Custom-server box could only ever produce an http receiver: there was
   * nowhere to say "this turned out to be a VibeServer, open it as one". Probe
   * once, route here, and a single typed address can reach anything we support.
   */
  const connectDetected = useCallback(async (
    type: BackendType, host: string, port: number, name: string, baseUrl?: string,
  ) => {
    const label = name || `${host}:${port}`;
    switch (type) {
      case 'rtltcp':   connectTcp(host, port, label); return;
      case 'spyserver': connectSpy(host, port, label); return;
      case 'vibeserver': {
        // ★★★ THE ADDRESS THAT ANSWERED, NOT `http://host:port`. This branch hard-coded http, so
        //     a VibeServer reached over HTTPS — a Cloudflare tunnel, a reverse proxy, anything
        //     public — was probed at `http://host:443`, which cannot answer. The user was told
        //     "Could not reach … Is it on the same network?" about a server that was plainly up
        //     and had ALREADY identified itself over https during detection (Stuart, 2026-08-12:
        //     demo.vibesdr.net would not connect while his own http server did).
        //     ★★ This is the exact bug the ProbeResult.url comment describes — "detection
        //        succeeding on one address and the connection being made to another" — and the
        //        winning URL was being passed into this function all along, unused here.
        const vsBase = baseUrl || `http://${host}:${port}`;
        // Ask the server itself whether it wants a PIN — a typed host has no mDNS
        // TXT record to tell us. See vibeServerNeedsPin().
        let needsPin = true;
        try { needsPin = await vibeServerNeedsPin(vsBase); }
        catch {
          appAlert('VibeServer', `Could not reach ${vsBase}. Is it on the same network?`);
          return;
        }
        openVibeServer(host, port, label, needsPin, vsBase);
        return;
      }
      default: {
        // The HTTP receivers (ubersdr / kiwi / owrx / fmdx) all go through connect(),
        // which routes fmdx to the tuner screen and the rest to the waterfall.
        // ★★ USE THE URL WE WERE GIVEN. Rebuilding it from host+port hardcoded `http://` and
        // dropped any subfolder, so an https receiver — or one living at /OpenWebRX/ — was
        // handed an address it does not answer on. That is why Fabian's FM-DX server was
        // detected correctly and then died on the WebSocket (2026-07-27).
        const url = baseUrl || `http://${host}:${port}`;
        connect(url, label, undefined, null, type);
      }
    }
  }, [connect, connectTcp, connectSpy, openVibeServer]);

  // sdr:// deep link → auto-connect once. Guard with a ref + clear the param so a
  // failed connect leaves the user on the picker (connectSpy's own Alert is the
  // error UX) instead of a retry loop. markDeepLinkActive() (set by useDeepLinks)
  // already suppresses the default-instance auto-connect.
  const autoSpyFired = useRef(false);
  const autoSpy = route.params?.autoSpy;
  useEffect(() => {
    if (!autoSpy) { autoSpyFired.current = false; return; }
    if (autoSpyFired.current || connecting) return;
    autoSpyFired.current = true;
    navigation.setParams({ autoSpy: undefined });
    connectSpy(autoSpy.host, autoSpy.port, `${autoSpy.host}:${autoSpy.port}`);
  }, [autoSpy, connecting, connectSpy, navigation]);

  /* ★★★ "OTHER SERVERS I HOST" — see RootStackParamList.linkServer. One shot, the same shape as autoSpy. */
  const linkServerFired = useRef(false);
  const linkServer = route.params?.linkServer;
  useEffect(() => {
    if (!linkServer) { linkServerFired.current = false; return; }
    if (linkServerFired.current || connecting) return;
    linkServerFired.current = true;
    navigation.setParams({ linkServer: undefined });
    void connect(linkServer.url, linkServer.name, undefined, null, linkServer.serverType);
  }, [linkServer, connecting, navigation, connect]);

  /* ★★ vibesdr:// LINK TO A VIBESERVER (2026-10-16) — see RootStackParamList.linkVibe. Asks the
   *  server whether it wants a PIN, then opens it the ONE way the picker opens a VibeServer, PIN
   *  box and all. Same one-shot shape as autoSpy. */
  const linkVibeFired = useRef(false);
  const linkVibe = route.params?.linkVibe;
  useEffect(() => {
    if (!linkVibe) { linkVibeFired.current = false; return; }
    if (linkVibeFired.current || connecting) return;
    linkVibeFired.current = true;
    navigation.setParams({ linkVibe: undefined });
    (async () => {
      // ★ A link may say ws(s)://; the PIN probe and the connect both speak http(s).
      const base = linkVibe.url.replace(/\/+$/, '').replace(/^ws(s?):/i, 'http$1:');
      let host = '', port = 443;
      try {
        const u = new URL(base);
        host = u.hostname;
        port = u.port ? parseInt(u.port, 10) : (u.protocol === 'http:' ? 80 : 443);
      } catch { host = ''; }
      if (!host) { appAlert('VibeServer', 'That link does not name a server.'); return; }
      let needsPin = true;
      try { needsPin = await vibeServerNeedsPin(base); }
      catch { appAlert('VibeServer', `Could not reach ${base}. Is it still up?`); return; }
      const tune: LinkTune = { freq: linkVibe.freq, mode: linkVibe.mode, zoom: linkVibe.zoom };
      openVibeServer(host, port, linkVibe.name || `${host}:${port}`, needsPin, base, tune);
    })();
  }, [linkVibe, connecting, navigation, openVibeServer]);

  /* ★★★ THE WATCH CHOSE A VIBESERVER (or one of its radios) — connect it the ONE way this app
   *   connects a VibeServer. App.tsx resolves the address (favourite, browsed-directory cache, or
   *   the /r/<id> Buddy sends back after picking a radio) and hands it here, because the PIN probe,
   *   the saved-PIN store and resolveVibeAuth all live on this screen. Before this it went through
   *   the generic goTo → SDR with serverType 'vibeserver', a screen that does not speak the
   *   protocol: the phone never connected and the wrist waited for rows that were never coming.
   * ★★ THE PIN IS ASKED OF WHAT WE CONNECT TO — the radio, when the address names one (a radio may have a PIN of its
   *   own; see the probe below, 2026-10-09). The DOOR is the fallback for an older server whose /r/<id> cannot
   *   answer. host:port still keys the saved PIN by the door.
   * ★ Same one-shot shape as autoSpy — fire once, clear the param, so a failed connect leaves the
   *   user on the picker rather than in a retry loop. */
  const autoVibeFired = useRef(false);
  const autoVibe = route.params?.autoVibe;
  useEffect(() => {
    if (!autoVibe) { autoVibeFired.current = false; return; }
    /* ★★★ THE TWO SILENT SWALLOWS. `connecting` being true bounces the trigger and — because the
     *   param is cleared below only on the paths that RUN — a bounced autoVibe is simply gone: the
     *   wrist waits on a phone that has forgotten it was asked. Both are prime candidates for
     *   "VibeServer needs several attempts", so both get a crumb naming WHICH guard ate it. */
    if (autoVibeFired.current || connecting) {
      crumb(`autoVibe SWALLOWED (fired=${autoVibeFired.current} connecting=${connecting})`);
      return;
    }
    crumb(`autoVibe start url=${autoVibe.url}`);
    autoVibeFired.current = true;
    /* ★★★ THIS EFFECT USED TO CANCEL ITSELF, EVERY TIME. It cleared its own trigger param here and
     *   guarded the async work with a `cancelled` flag set from the cleanup — but clearing the
     *   param CHANGES route.params, which re-runs the effect, which runs the previous run's
     *   cleanup, which set cancelled BEFORE the first await had returned. So the probe completed,
     *   the guard tripped, and openVibeServer was never called: Stuart, 2026-08-28, "phone never
     *   starts the connection either."
     * ★★ THE PARAM IS CLEARED AFTER THE WORK, and there is no cleanup flag at all — the fired ref
     *   is the whole guard, which is what autoSpy has always relied on. autoSpy never met this
     *   because it calls connectSpy SYNCHRONOUSLY; the moment there is an await between clearing
     *   the trigger and using it, the two mechanisms fight and the quiet one wins.
     * ★★ CLEARED IMMEDIATELY, and that is safe ONLY because there is no cleanup flag any more —
     *   the values this needs are already captured in the closure. It has to happen on EVERY exit
     *   path, including the failures below: leaving the param set leaves `fired` latched, and the
     *   next attempt from the wrist would be swallowed by the guard at the top. A retry that is
     *   silently ignored is indistinguishable from a phone that has stopped listening. */
    navigation.setParams({ autoVibe: undefined });
    (async () => {
      const door = autoVibe.url.replace(/\/r\/[^/]+\/?$/, '');
      let host = '', port = 443;
      try {
        const u = new URL(door);
        host = u.hostname;
        port = u.port ? parseInt(u.port, 10) : (u.protocol === 'http:' ? 80 : 443);
      } catch { host = door; }
      if (!host) { crumb('autoVibe: NO HOST parsed, giving up'); return; }
      let needsPin = true;
      crumb(`autoVibe: probing PIN at ${door}`);
      /* ★★★ ASK THE RADIO, NOT THE DOOR (Stuart, 2026-10-09: Buddy opened the Pi 500's Airspy — which has a PIN of
       *  its own — without asking, and the phone showed an SDR screen with no waterfall and no audio). This asked the
       *  front door only; a door with no master PIN says "not required", so the radio's own PIN was never asked
       *  for and every socket was refused. /r/<id>/vibeserver/auth DOES answer (measured: required:true on the
       *  Airspy while the door said false). The door is asked only when the radio cannot answer (an older server). */
      const target = autoVibe.url.replace(/\/+$/, '');
      try {
        needsPin = target !== door ? await vibeServerNeedsPin(target).catch(() => vibeServerNeedsPin(door))
                                   : await vibeServerNeedsPin(door);
      }
      catch {
        /* ★★★ AND TELL THE WATCH, or it waits for ever. applyInstance set the phone to "starting"
         *   before handing over, and Buddy draws "Starting VibeSDR…" for exactly as long as that
         *   lasts — so a connect that dies HERE, in an alert on the phone, leaves the wrist saying
         *   the phone is busy starting something it gave up on minutes ago. Stuart, 2026-08-28:
         *   "it gets stuck waiting for VibeSDR and never recovers."
         * ★★ 'pick' rather than a bare stop: it puts Buddy back on the server list, which is both
         *   true (that is where this phone now is) and the one place the wearer can act. */
        crumb(`autoVibe: PIN PROBE FAILED for ${door} — attempt over`);
        watchProvider.setPhoneStatus('pick');
        watchTargetPending.claimed = false;
        watchProvider.holdAwake(false);   // the attempt is over — see watchProvider.holdAwake
        appAlert('VibeServer', `Could not reach ${door}. Is it still up?`);
        return;
      }
      /* ★★ A PIN PROMPT IS A DEAD END FOR THE WRIST. openVibeServer puts an Alert on the PHONE and
       *  waits for typing; the watch cannot help and must not sit on "Starting…" while it happens.
       *  Say where the phone actually is — the wearer picks the phone up, or chooses again. */
      /* ★★★ ASK THE WRIST FOR THE PIN RATHER THAN THE POCKET. openVibeServer's Alert.prompt is the
       *   right thing when somebody is holding the phone and a dead end when they are not — which
       *   is every watch-driven connect. Stuart, 2026-08-28: "we need to be able to enter the pin
       *   without having to pull the iPhone out."
       * ★★ THE SAVED PIN STILL WINS, silently, exactly as it does on the phone: we only ask when
       *   there is nothing stored. A receiver you have used before should never ask twice.
       * ★ And what the wearer types is SAVED, because they went to the trouble on a watch keypad;
       *   asking again next time would waste that. Same store, same key, as the phone's own prompt. */
      if (needsPin) {
        const key = `vs_pin:${host}:${port}`;
        let saved = '';
        try { saved = (await AsyncStorage.getItem(key)) ?? ''; } catch {}
        /* ★★ A REFUSED PIN ASKS THE WRIST AGAIN (2026-10-16). Checked with the free verify GET
         *  against the address we will connect to. A saved PIN the server refuses is forgotten
         *  and the wrist is asked; a wrist PIN the server refuses is NOT saved, and the wrist is
         *  asked again. 'unknown' (older server, network) connects as before. */
        const endAttempt = () => {
          watchProvider.setPhoneStatus('pick');
          watchTargetPending.claimed = false;
          watchProvider.holdAwake(false);
        };
        // ★ Our own server is reached over loopback, which never needs the PIN — nothing to check.
        const isSelf = loopbackIfSelf(host, port) === '127.0.0.1';
        const check = (p: string) => isSelf ? Promise.resolve({ result: 'ok' as const })
                                            : checkVibePin(autoVibe.url, p);
        const lockedOut = (lockedFor?: number) => {
          endAttempt();
          const mins = lockedFor ? Math.max(1, Math.ceil(lockedFor / 60)) : 0;
          appAlert('VibeServer',
            `Too many wrong PINs from this device. ${mins ? `Try again in about ${mins} minute${mins === 1 ? '' : 's'}.` : 'Try again later.'}`);
        };
        if (saved) {
          const chk: { result: string; lockedFor?: number } = await check(saved);
          crumb(`autoVibe: saved PIN check ${chk.result}`);
          if (chk.result === 'locked') { lockedOut(chk.lockedFor); return; }
          if (chk.result !== 'wrong') { connectVibeServer(host, port, autoVibe.name, saved, autoVibe.url); return; }
          AsyncStorage.removeItem(key).catch(() => {});
        }
        crumb('autoVibe: PIN needed, asking the wrist');
        const askWrist = () => {
          watchProvider.setPinHandler((pin) => {
            const p = (pin || '').trim();
            if (!p) { endAttempt(); return; }   // cancelled on the wrist — end the attempt cleanly
            void (async () => {
              const chk: { result: string; lockedFor?: number } = await check(p);
              crumb(`autoVibe: wrist PIN check ${chk.result}`);
              if (chk.result === 'wrong') { askWrist(); return; }
              if (chk.result === 'locked') { lockedOut(chk.lockedFor); return; }
              AsyncStorage.setItem(key, p).catch(() => {});
              connectVibeServer(host, port, autoVibe.name, p, autoVibe.url);
            })();
          });
          watchProvider.requestPin(autoVibe.name);
        };
        askWrist();
        return;
      }
      crumb('autoVibe: no PIN needed, opening');
      openVibeServer(host, port, autoVibe.name, needsPin, autoVibe.url);
    })();
  }, [autoVibe, connecting, navigation, openVibeServer]);

  // Parse the add-RTL-TCP modal: accept "host", "host:port", separate fields, or a
  // pasted "sdr://host:port" / "spyserver://host:port" (strips the scheme + flips
  // to the SpyServer proto — Airspy's map hands out copy-text, so paste must work
  // where tapping can't). Returns the detected proto so the connect routing below
  // doesn't depend on the async setTcpProto having landed yet.
  const parseTcpEntry = useCallback((): { host: string; port: number; proto: BackendType | 'auto'; url: string; explicitScheme: boolean } | null => {
    let h = tcpHost.trim();
    let proto: BackendType | 'auto' = tcpProto;
    const schemeM = /^(sdr|spyserver):\/\//i.exec(h);
    if (schemeM) {
      h = h.slice(schemeM[0].length).replace(/[/?#].*$/, '');   // drop scheme + any path/query junk
      proto = 'spyserver';
      if (tcpProto !== 'spyserver') setTcpProto('spyserver');   // flip the toggle for feedback
    }
    // ★★★ THE PORT FIELD HAS TO REACH THE URL, NOT JUST THE PORT NUMBER. This used to parse the
    // host WITHOUT the typed port, then patch `port` afterwards and return `u.url` untouched — so
    // "web-888.local" + "8073" produced port 8073 and the url `http://web-888.local`, which is
    // port 80. Detection still found the receiver (probeServer also tries host:port directly) and
    // saved a correctly-typed favourite, but the connect used the portless url and was REFUSED.
    // Reported 2026-08-03; it affected every backend, not just Web-888, and the saved favourite
    // working on the second tap is what disguised it.
    //
    // ★ Feed the port in as the parser's default instead. parseServerAddress already prefers a
    //   port written into the host text over the default, so "a port typed into the HOST field
    //   wins" still holds — and now `port` and `url` cannot disagree, because both come out of the
    //   same parse. Do not reintroduce a separate `p`.
    const typed = parseInt(tcpPort.trim(), 10);
    const portField = Number.isFinite(typed) && typed > 0 && typed < 65536 ? typed : undefined;
    // ★ Same parser as the paste box: a named server may equally live behind TLS or in a
    // subfolder, and the two entry points must not disagree about what an address IS.
    // ★★★ GitHub #52: the port FIELD is an explicit port; the type's default port only fills a bare
    //   host. An explicit https:// with no port is 443, not the type's default.
    const u = parseServerAddress(h, { port: portField,
                                      defaultPort: proto === 'auto' ? undefined : DEFAULT_PORT[proto] });
    if (!u) return null;
    return { host: u.host, port: u.port, proto, url: u.url, explicitScheme: u.explicitScheme };
  }, [tcpHost, tcpPort, tcpProto]);

  const tcpModalConnect = useCallback(async (save: boolean) => {
    const parsed = parseTcpEntry();
    if (!parsed) { appAlert('Custom server', 'Enter a host (and optional :port).'); return; }
    const name = tcpName.trim() || `${parsed.host}:${parsed.port}`;

    // On AUTO, probe before saving — so the favourite remembers what it actually is
    // and reconnects straight to the right backend next time, with no second probe.
    let type: BackendType | null = parsed.proto === 'auto' ? null : parsed.proto;
    // ★ Connect to the address that ANSWERED, not the one typed — see ProbeResult.url.
    let url = parsed.url;
    if (!type) {
      setConnecting(true);
      let probed: Awaited<ReturnType<typeof probeServer>>;
      try { probed = await probeServer(parsed.host, parsed.port, null, parsed.url, parsed.explicitScheme); }
      catch (e) { setConnecting(false); tlsHandled(e); return; }
      setConnecting(false);
      if (!probed) {
        appAlert('Custom server',
          `Nothing answered at ${parsed.host}:${parsed.port}.\n\nIf it's an rtl_tcp or SpyServer on a non-standard port, pick the type instead of Auto — raw TCP can't be detected.`);
        return;
      }
      type = probed.type; url = probed.url;
    } else if (isHttpBackend(type) && !parsed.explicitScheme) {
      // ★★★ GitHub #52 — THE BUG. Picking "OpenWebRX" skipped the probe, and with no scheme typed
      //   the address was GUESSED to be http:// — so an OWRX+ with its own certificate on 8073 was
      //   dialled as ws://host:8073, closed in 50 ms, and showed "server stopped responding".
      //   The type is the user's to choose; the scheme is still found out, never guessed.
      setConnecting(true);
      try { url = await resolveServerScheme(parsed.url, false); }
      catch (e) { setConnecting(false); tlsHandled(e); return; }
      setConnecting(false);
    }
    if (save) {
      // ★ The URL is saved WITH the favourite (scheme, port and path) — host+port alone cannot say
      //   https, and every reconnect rebuilt http://host:port (GitHub #52).
      const next = [...tcpFavs.filter(f => !(f.host === parsed.host && f.port === parsed.port)),
                    { name, host: parsed.host, port: parsed.port, proto: type,
                      ...(isHttpBackend(type) ? { url } : {}) }];
      setTcpFavs(next); saveTcpFavs(next).catch(() => {});
    }
    setTcpModal(false); setTcpName(''); setTcpHost(''); setTcpPort('');
    connectDetected(type, parsed.host, parsed.port, name, url);
  }, [parseTcpEntry, tcpName, tcpFavs, connectDetected]);

  const removeTcpFav = useCallback((fav: TcpFav) => {
    const next = tcpFavs.filter(f => !(f.host === fav.host && f.port === fav.port));
    setTcpFavs(next); saveTcpFavs(next).catch(() => {});
  }, [tcpFavs]);

  // Favourite a pasted SpyServer link into the SpyServer/RTL-TCP fav list (where
  // it becomes reconnectable), asking for a name on iOS. Toggles off if present.
  const toggleSpyFav = useCallback((host: string, port: number) => {
    const exists = tcpFavs.some(f => f.proto === 'spyserver' && f.host === host && f.port === port);
    if (exists) {
      const next = tcpFavs.filter(f => !(f.proto === 'spyserver' && f.host === host && f.port === port));
      setTcpFavs(next); saveTcpFavs(next).catch(() => {});
      return;
    }
    const fallback = `${host}:${port}`;
    const add = (name: string) => {
      const next = [...tcpFavs.filter(f => !(f.host === host && f.port === port)),
                    { name, host, port, proto: 'spyserver' as const }];
      setTcpFavs(next); saveTcpFavs(next).catch(() => {});
    };
    // ★ With a pad or keyboard: no native prompt (a pad cannot answer it) — saved under its address, as on Android.
    if (Platform.OS === 'ios' && (Alert as any).prompt && !keyboardModeNow()) {
      (Alert as any).prompt('Name this SpyServer', fallback,
        [{ text: 'Cancel', style: 'cancel' },
         { text: 'Save', onPress: (t?: string) => add((t && t.trim()) || fallback) }],
        'plain-text', fallback);
    } else add(fallback);
  }, [tcpFavs]);

  // Pin a discovered (mDNS) server into the custom-server favourites so it survives
  // even when it's not currently advertising.
  // ★★★ WITH ITS PROTOCOL. This wrote `{ name, host, port }` and nothing else, and every reader of
  //   a TcpFav says `proto ?? 'rtltcp'` — so a starred VibeServer came back as rtl_tcp and never
  //   connected (Stuart, 2026-09-29). See services/discoveredFavs.ts.
  const saveDiscovered = useCallback((s: DiscoveredServer) => {
    const next = [...tcpFavs.filter(f => !(f.host === s.host && f.port === s.port)),
                  favFromDiscovered(s)];
    setTcpFavs(next);
    saveTcpFavs(next).catch((e) => console.warn('[favourites] saving a discovered server failed', e));
  }, [tcpFavs]);

  // ★ REPAIR what the old ☆ saved: while discovery can SEE a favourite's host:port advertising
  //   `_vibesdr._tcp`, a proto-less (or rtl_tcp) favourite there is corrected on the spot. No
  //   probe needed — the advert is the evidence. Favourites whose server is not advertising right
  //   now are repaired on connect instead (connectTcpFav).
  useEffect(() => {
    const repaired = repairFromDiscovery(tcpFavs, discovered);
    if (!repaired) return;
    setTcpFavs(repaired);
    saveTcpFavs(repaired).catch((e) => console.warn('[favourites] repairing discovered favourites failed', e));
  }, [discovered, tcpFavs]);

  // Tap a custom-server favourite. A favourite with a proto connects as that, exactly as before.
  // ★ An AMBIGUOUS one (no proto — what the old ☆ wrote, or a pre-SpyServer rtl_tcp favourite) is
  //   first asked whether it is a VibeServer; `/vibeserver.json` answers that definitively. A yes is
  //   written back so it is asked once. A no/no-answer is NOT written as rtl_tcp: a VibeServer that
  //   is merely switched off must not be stamped rtl_tcp for ever — it just stays as it was.
  const connectTcpFav = useCallback(async (f: TcpFav) => {
    let proto: BackendType = (f.proto ?? 'rtltcp') as BackendType;
    // ★★★ GitHub #52: a saved HTTP receiver connects to its SAVED URL. One saved before the URL
    //   was kept has only host+port, so its scheme is probed once (https first) and written back —
    //   never rebuilt as http://host:port, which is what made Reconnect repeat the failure.
    let favUrl = f.url;
    if (!favUrl && isHttpBackend(proto) && proto !== 'vibeserver') {
      setConnecting(true);
      try { favUrl = await resolveServerScheme(buildServerUrl('http', f.host, f.port), false); }
      catch (e) { setConnecting(false); tlsHandled(e); return; }
      setConnecting(false);
      const healed = favUrl;
      const next = tcpFavs.map(t => (t.host === f.host && t.port === f.port ? { ...t, url: healed } : t));
      setTcpFavs(next);
      saveTcpFavs(next).catch((e) => console.warn('[favourites] saving a favourite\'s address failed', e));
    }
    if (needsVibeProbe(f)) {
      setConnecting(true);
      const occ = await fetchOccupancy(tcpFavHttpBase(f), 2000);
      setConnecting(false);
      if (occ) {
        proto = 'vibeserver';
        const next = tcpFavs.map(t => (t.host === f.host && t.port === f.port ? { ...t, proto } : t));
        setTcpFavs(next);
        saveTcpFavs(next).catch((e) => console.warn('[favourites] saving a repaired favourite failed', e));
      }
    }
    connectDetected(proto, f.host, f.port, f.name, favUrl);
  }, [tcpFavs, connectDetected]);

  // Discovered servers not already saved as a favourite (dedupe by host:port).
  const discoveredNew = useMemo(
    () => discovered.filter(s => !tcpFavs.some(f => f.host === s.host && f.port === s.port)),
    [discovered, tcpFavs]);

  // Connect a saved favourite: use its stored backend type, or detect it once
  // (and remember it) so an OpenWebRX/Kiwi favourite doesn't reconnect as UberSDR.
  const connectFav = useCallback(async (favIn: Favourite) => {
    anchorRef.current = favIn.url;   // ★ the row Back comes back to (pickerReturn.ts)
    let fav = favIn;
    // FM-DX isn't sniffable by detectServerType (which only knows ubersdr/kiwi/
    // owrx) and letting it "detect" would mis-open an FM-DX fav as UberSDR
    // (waterfall) — trust the stored type and route straight to the tuner.
    if (fav.serverType === 'fmdx') { connect(fav.url, fav.name, undefined, null, 'fmdx'); return; }
    // SpyServer speaks a raw TCP protocol — detectServerType only sniffs HTTP
    // backends and would mis-open it as UberSDR. Route on the stored type.
    if (fav.serverType === 'spyserver') {
      const m = /^spyserver:\/\/([^:]+):(\d+)$/.exec(fav.url);
      if (m) connectSpy(m[1], parseInt(m[2], 10), fav.name);
      return;
    }
    // Re-detect on every connect. A SUCCESSFUL detection is authoritative and
    // self-heals a wrong stored type (e.g. an UberSDR-with-kiwi-emulation that a
    // previous build mis-saved as kiwi). Detection returns null only when the
    // host can't be reached — then keep the stored type rather than guessing.
    // ★ Hand it what we already believe this server is — a known Kiwi is not asked for our files.
    // ★ GitHub #52: an https favourite refused for its certificate asks the person (detectWithTls); a decline stops.
    let detected: BackendType | null;
    try { detected = await detectWithTls(fav.url, fav.serverType); }
    catch (e) { tlsHandled(e); return; }

    // ★★★ GitHub #52 SELF-HEAL. Earlier builds saved a typed `host:8073` as http://host:8073 — a
    //   guess. If nothing answers there, ask the SAME host, port and path over https; if that
    //   answers, the favourite is rewritten to it. Probed, never inferred from the port, and only
    //   ever http → https (a favourite that says https is never downgraded).
    if (!detected && /^http:\/\//i.test(fav.url) && fav.serverType !== 'vibeserver') {
      const p = parseServerUrl(fav.url);
      const tls = p ? withScheme(p, 'https').url : null;
      let tlsType: BackendType | null = null;
      try { tlsType = tls ? await detectWithTls(tls, fav.serverType) : null; }
      catch (e) { tlsHandled(e); return; }
      if (tls && tlsType) {
        await updateFavourite(fav.url, { url: tls }).catch(() => {});
        setFavourites(await getFavourites());
        fav = { ...fav, url: tls };
        detected = tlsType;
      }
    }

    // ★★ A SAVED VibeServer PORT GOES STALE ON ITS OWN. The server takes "the
    // first free port" from 48000 up, so if something else holds 48000 at launch
    // it lands on 48001 — and when that clash clears it moves back. The saved
    // favourite still points at the old port and simply stops working, with
    // nothing on screen to explain why. (Hit for real, 2026-07-26: the Mac moved
    // 48000→48001→48000 and the watch's favourite was stranded.)
    //
    // So: if a favourite we believe is a VibeServer no longer answers, look for
    // it on the rest of the range and REWRITE the favourite. One typed host,
    // not a subnet scan — see findVibeServerPort.
    if (!detected && fav.serverType === 'vibeserver') {
      const u = parseHostPort(fav.url, 'vibeserver');
      if (u) {
        const port = await findVibeServerPort(u.host).catch(() => null);
        if (port && port !== u.port) {
          const url = `http://${u.host}:${port}`;
          await updateFavourite(fav.url, { url }).catch(() => {});
          setFavourites(await getFavourites());
          connectDetected('vibeserver', u.host, port, fav.name);
          return;
        }
      }
    }
    const type = detected ?? fav.serverType ?? 'ubersdr';
    if (type !== fav.serverType) setFavouriteServerType(fav.url, type).catch(() => {});
    // A favourite can now detect as a VibeServer (it serves a web page, so it IS
    // sniffable) — that must open through the router, not connect(), or it would be
    // opened as a plain UberSDR receiver with no PIN handshake.
    if (type === 'vibeserver') {
      const u = parseHostPort(fav.url, 'vibeserver');
      // ★ With the favourite's own URL — rebuilt from host+port it became http://host:443 for a
      //   tunnelled https VibeServer (the GitHub #52 family: scheme and port are a pair).
      if (u) { connectDetected('vibeserver', u.host, u.port, fav.name, fav.url.replace(/\/+$/, '')); return; }
    }
    connect(fav.url, fav.name, undefined, null, type as ServerType | 'fmdx');
  }, [connect, connectDetected, setFavourites]);
  connectFavRef.current = connectFav;

  const connectCustom = useCallback(async () => {
    if (!customUrl.trim()) return;
    const raw = customUrl.trim();
    // A pasted SpyServer link (Airspy's directory only offers copy, no tappable
    // anchor) — this single-field box is where people naturally paste it. Route
    // it to the SpyServer path instead of treating it as an http(s) receiver.
    const spy = parseSdrUrl(raw.replace(/^spyserver:\/\//i, 'sdr://'));
    if (spy) { setCustomUrl(''); connectSpy(spy.host, spy.port, `${spy.host}:${spy.port}`); return; }

    const u = parseServerAddress(raw);
    if (!u) { appAlert('Custom server', `Couldn't read an address from "${raw}".`); return; }

    // Probe, then route. Plain HTTP to public-internet servers IS allowed
    // (NSAllowsArbitraryLoads) — most Kiwi/OpenWebRX receivers are hobbyist HTTP
    // boxes with no TLS, so we don't block them.
    setConnecting(true);
    let probed: Awaited<ReturnType<typeof probeServer>>;
    try { probed = await probeServer(u.host, u.port, null, u.url, u.explicitScheme); }
    catch (e) { setConnecting(false); tlsHandled(e); return; }
    setConnecting(false);
    if (!probed) {
      // Typed a bare host with no port? DEFAULT_PORT guessed 80/8073, which is
      // never where a VibeServer lives. Sweep its range before giving up, so
      // "just type the IP" works however the server numbered itself today.
      if (!/:\d+\s*$/.test(raw.replace(/^\w+:\/\//, ''))) {
        setConnecting(true);
        const port = await findVibeServerPort(u.host).catch(() => null);
        setConnecting(false);
        if (port) { connectDetected('vibeserver', u.host, port, raw); return; }
      }
      appAlert('Custom server',
        `Nothing answered at ${u.host}:${u.port}.\n\nIf this is an rtl_tcp or SpyServer on a non-standard port, add it with the + button and pick the type — raw TCP servers can't be auto-detected.`);
      return;
    }
    connectDetected(probed.type, u.host, u.port, raw, probed.url);
  }, [customUrl, connectSpy, connectDetected]);
  connectCustomRef.current = connectCustom;

  const handleSetDefault = useCallback((inst: DefaultInstance) => {
    appAlert('Set Default', `Auto-connect to "${inst.name}" on startup?`, [
      { text: 'Cancel', style: 'cancel' },
      { text: 'Set Default', onPress: async () => { await setDefaultInstance(inst); setDefaultInst(inst); } },
    ]);
  }, []);

  const handleClearDefault = useCallback(() => {
    appAlert('Remove Default', 'Stop auto-connecting on startup?', [
      { text: 'Cancel', style: 'cancel' },
      { text: 'Remove', style: 'destructive', onPress: async () => { await clearDefaultInstance(); setDefaultInst(null); } },
    ]);
  }, []);

  // Master factory reset — wipes ALL settings and stored data (display
  // prefs, per-instance tunes, favourites, default instance, callsigns…),
  // asking about bookmarks first (never cleared silently).
  const handleMasterReset = useCallback(() => {
    appAlert(
      'Factory Reset',
      'Clears ALL settings and stored data and returns the app to a fresh-install state. Recordings already saved to your device are not affected.',
      [
        { text: 'Cancel', style: 'cancel' },
        { text: 'Reset Everything', style: 'destructive', onPress: async () => {
          const bms = await loadUserBookmarks().catch(() => [] as UserBookmark[]);
          const wipe = async (keepBms: boolean) => {
            await AsyncStorage.clear().catch(() => {});
            forgetListenerId();   // ★ a fresh install has a fresh listener id (listenerIdCore.ts)
            if (keepBms && bms.length) await saveUserBookmarks(bms).catch(() => {});
            navigation.replace('InstancePicker');
          };
          if (bms.length > 0) {
            appAlert(
              'Bookmarks',
              `Keep your ${bms.length} saved bookmark${bms.length !== 1 ? 's' : ''}?`,
              [
                { text: 'Keep', style: 'default', onPress: () => wipe(true) },
                { text: 'Clear All', style: 'destructive', onPress: () => wipe(false) },
              ],
            );
          } else {
            wipe(false);
          }
        } },
      ],
    );
  }, [navigation]);

  // Which sort modes are actually usable right now. 'nearest' needs a location; 'snr' needs a
  // directory that reports SNR (Receiverbook doesn't); 'country' always works (we derive it).
  const hasSnr = useMemo(() => instances.some(i => Number.isFinite(i.bestSnr as number)), [instances]);
  const availModes = useMemo<SortMode[]>(() => {
    const m: SortMode[] = [];
    if (hasLocation) m.push('nearest');
    if (hasSnr)      m.push('snr');
    m.push('country');
    return m;
  }, [hasLocation, hasSnr]);
  // The user's saved preference may be unavailable in the current context — fall back to the
  // first available mode for display WITHOUT overwriting their preference (so it returns when
  // they open an SNR-capable directory or grant location).
  const effectiveSort: SortMode = availModes.includes(sortMode) ? sortMode : availModes[0];

  // The group that should open by default for the current mode: the user's country (COUNTRY),
  // the closest distance band (NEAR), or the best SNR tier (SNR).
  const defaultOpenKey = useMemo(() => {
    if (effectiveSort === 'country') return userCountry ?? '';
    if (!instances.length) return '';
    if (effectiveSort === 'nearest') {
      const closest = instances.reduce((m, i) => (i.distance != null && i.distance < m ? i.distance : m), Infinity);
      return distanceBand(Number.isFinite(closest) ? closest : null).key;
    }
    const best = instances.reduce((m, i) => (Number.isFinite(i.bestSnr as number) && (i.bestSnr as number) > m ? (i.bestSnr as number) : m), -Infinity);
    return snrTier(best === -Infinity ? null : best).key;
  }, [effectiveSort, instances, userCountry]);

  // Re-seed the open group when the mode or directory changes (or once data resolves the default).
  // Anti-overload: only the best band is open; the user's own toggles then persist within the mode.
  useEffect(() => {
    setOpenGroups(new Set(defaultOpenKey ? [defaultOpenKey] : []));
  }, [effectiveSort, selectedDir, defaultOpenKey]);

  // Build the list as explicit sections with collapsible HEADER items. Favourites first
  // (never collapsible), then the directory grouped by the current sort mode. In 'country'
  // mode each country is its own collapsible group (user's country open, rest collapsed);
  // 'nearest'/'snr' remain a single flat "OTHER SERVERS" section for now.
  /** The owner has switched third-party API access off — apps like ours get ~10 s and a silent
   *  close. Only the kiwisdr.com directory publishes this, so `undefined` means "not known", never
   *  "allowed": we must not paint a receiver red on a guess. */
  const blocksApps = (i: SDRInstance) => i.extApi === 0;

  const listData = useMemo((): ListItem[] => {
    const q = filter.toLowerCase().trim();
    const mFav  = (f: Favourite) => !q || f.name.toLowerCase().includes(q) || f.url.toLowerCase().includes(q);
    const mInst = (i: SDRInstance) => !q || i.name.toLowerCase().includes(q) || (i.location ?? '').toLowerCase().includes(q) || (i.callsign ?? '').toLowerCase().includes(q);

    // Favourites live ONLY on the first screen (the directory chooser). Inside a directory
    // they just get in the way of that directory's actual server list (Stuart 2026-07-17).
    const showFavs = selectedDir === null;
    const instanceUrls = new Set(instances.map(i => i.url));
    // Split favourites into CUSTOM SERVERS (typed by the user) and FAVOURITES (saved from a
    // directory), each under its own subheading so the two are distinguishable. Directory-listing
    // instances that happen to be favourited always belong with the directory group.
    const sortedStored = showFavs
      ? sortFavs(favourites.filter(f => !instanceUrls.has(f.url)).filter(mFav), favSort, userLocRef.current, favMeta)
      : [];
    const customFavItems: ListItem[] = sortedStored.filter(favIsCustom)
      .map(f => ({ kind: 'custom' as const, fav: f }));
    const dirFavItems: ListItem[] = showFavs ? [
      ...sortedStored.filter(f => !favIsCustom(f)).map(f => ({ kind: 'custom' as const, fav: f })),
      ...instances.filter(i => isFav(i.url)).filter(mInst).map(i => ({ kind: 'instance' as const, data: i })),
    ] : [];
    // In a directory, a favourited server still shows in its OWN group (don't vanish it) —
    // we only pull favourites out of `rest` when they're shown separately (on the chooser).
    let rest = instances.filter(i => showFavs ? !isFav(i.url) : true).filter(mInst)
      .filter(i => showRestricted || !blocksApps(i));

    const out: ListItem[] = [];
    if (customFavItems.length) {
      out.push({ kind: 'header', groupKey: '__custom', label: 'CUSTOM SERVERS', count: customFavItems.length, collapsible: false, collapsed: false });
      out.push(...customFavItems);
    }
    if (dirFavItems.length) {
      out.push({ kind: 'header', groupKey: '__fav', label: 'FAVOURITES', count: dirFavItems.length, collapsible: false, collapsed: false });
      out.push(...dirFavItems);
    }

    if (effectiveSort === 'country') {
      const groups = new Map<string, SDRInstance[]>();
      for (const i of rest) {
        const key = (i.countryCode || '').toUpperCase() || 'ZZ';   // unknown → sorts last
        (groups.get(key) ?? groups.set(key, []).get(key)!).push(i);
      }
      const keys = [...groups.keys()].sort((a, b) => {
        if (a === userCountry) return -1; if (b === userCountry) return 1;   // your country first
        if (a === 'ZZ') return 1; if (b === 'ZZ') return -1;                 // unknown last
        return countryName(a).localeCompare(countryName(b));                 // rest alphabetical
      });
      for (const key of keys) {
        const rows = groups.get(key)!;
        const open = openGroups.has(key);
        const label = key === 'ZZ' ? 'Unknown location' : `${flagEmoji(key)} ${countryName(key)}`.trim();
        out.push({ kind: 'header', groupKey: key, label, count: rows.length, collapsible: true, collapsed: !open });
        if (open) out.push(...rows.map(i => ({ kind: 'instance' as const, data: i })));
      }
    } else {
      // NEAR = distance bands; SNR = signal tiers. Collapsible groups; the closest/best band is
      // seeded open (see defaultOpenKey effect), the rest collapsed to avoid overload.
      const bandOf = effectiveSort === 'snr'
        ? (i: SDRInstance) => snrTier(i.bestSnr as number | null)
        : (i: SDRInstance) => distanceBand(i.distance);
      const groups = new Map<string, { label: string; order: number; rows: SDRInstance[] }>();
      for (const i of rest) {
        const b = bandOf(i);
        (groups.get(b.key) ?? groups.set(b.key, { label: b.label, order: b.order, rows: [] }).get(b.key)!).rows.push(i);
      }
      const bands = [...groups.entries()].sort((a, b) => a[1].order - b[1].order);
      bands.forEach(([, g]) => g.rows.sort((a, b) => effectiveSort === 'snr'
        ? (b.bestSnr ?? -Infinity) - (a.bestSnr ?? -Infinity)
        : (a.distance ?? Infinity) - (b.distance ?? Infinity)));
      for (const [key, g] of bands) {
        const open = openGroups.has(key);
        out.push({ kind: 'header', groupKey: key, label: g.label, count: g.rows.length, collapsible: true, collapsed: !open });
        if (open) out.push(...g.rows.map(i => ({ kind: 'instance' as const, data: i })));
      }
    }
    return out;
  }, [instances, favourites, filter, effectiveSort, isFav, userCountry, openGroups, selectedDir, favSort, favMeta]);

  // Expand/Collapse-ALL — the escape hatch for a user who wants the whole flat list.
  const collapsibleKeys = useMemo(
    () => listData.flatMap(d => (d.kind === 'header' && d.collapsible ? [d.groupKey] : [])),
    [listData],
  );
  const allGroupsOpen = collapsibleKeys.length > 0 && collapsibleKeys.every(k => openGroups.has(k));
  const toggleAllGroups = useCallback(() => {
    setOpenGroups(allGroupsOpen ? new Set() : new Set(collapsibleKeys));
  }, [allGroupsOpen, collapsibleKeys]);


  // ★★ HOOKS MUST SIT ABOVE THE EARLY RETURN BELOW. These were originally added just
  // before renderItem — i.e. AFTER `if (!modeReady) return` — so on the first render
  // they did not run and on the next they did: "Rendered more hooks than during the
  // previous render", which took the whole screen down. An early return part-way down a
  // long component is exactly where this is easy to miss.
  // ★ The hint appears WHEN A KEY IS PRESSED and goes away on touch (Stuart). It is a
  // subtitle in style — quiet prose under the title — but not a permanent one: a touch user
  // never needs it, and showing it to them would be teaching a lesson nobody asked for.
  const [kbHint, setKbHint] = useState(false);
  // ★ …in the words of what was pressed: a game controller has no Enter or W A S D to be told about.
  const [kbHintPad, setKbHintPad] = useState(false);

  // ★★ OCCUPANCY OF SAVED VibeSERVERS. One client per radio means a public receiver is a
  // queue of one, so a busy server MUST say so before it is tapped — otherwise "in use" is
  // indistinguishable from "broken", and the conclusion people reach is that our software
  // does not work (Stuart, 2026-07-27).
  // ★ Absent from the map = UNKNOWN (old server, or unreachable). Never rendered as "free":
  // claiming a server is available and then failing to connect is worse than saying nothing.
  const [occupancy, setOccupancy] = useState<Record<string, ServerOccupancy>>({});
  /* ★★★ ONLY WHILE THIS LIST IS ON SCREEN. The picker stays MOUNTED under the radio screen (a
   *   native stack keeps it), so this went on asking every saved VibeServer every 20 s, and
   *   re-rendering the whole list with a fresh object per answer, for the entire time anyone
   *   listened — locked in a pocket included (power audit, 2026-10-01). Nobody can see a badge on
   *   a list that is not showing. Coming back to it re-focuses the screen and polls at once.
   *  ★ Same "mounted is not on screen" rule as screenFocused below — one hook, read by both. */
  const screenFocused = useIsFocused();
  useEffect(() => {
    if (!screenFocused) return;
    let cancelled = false;
    const poll = async () => {
      // ★ Nor behind a locked screen: the interval survives backgrounding while audio plays.
      if (AppState.currentState !== 'active') return;
      const targets = favourites.filter(f => (f.serverType ?? '') === 'vibeserver');
      if (!targets.length) return;
      // Sequential, not parallel: this is a courtesy poll of somebody else's receiver, and
      // firing a burst at every saved server each cycle is the kind of thing that gets a
      // client blocked. The list is short.
      for (const f of targets) {
        if (cancelled) return;
        const occ = await fetchOccupancy(f.url).catch(() => null);
        if (cancelled) return;
        setOccupancy(prev => {
          if (!occ) {
            if (!(f.url in prev)) return prev;      // ★ already unknown — nothing to re-render
            const { [f.url]: _drop, ...rest } = prev; return rest;
          }
          // ★ An unchanged answer keeps the same map, so a quiet server costs no render.
          const cur = prev[f.url];
          if (cur && JSON.stringify(cur) === JSON.stringify(occ)) return prev;
          return { ...prev, [f.url]: occ };
        });
      }
    };
    void poll();
    // 20s: fast enough that a freed radio is noticed while you are still looking at the
    // list, slow enough not to be a nuisance to a server that is already busy serving.
    const t = setInterval(poll, 20_000);
    return () => { cancelled = true; clearInterval(t); };
  }, [favourites, screenFocused]);

  useEffect(() => {
    const sub = addKeyListener('down', (e) => { setKbHint(true); setKbHintPad(!!e.pad); });
    return () => sub.remove();
  }, []);

  // ── Keyboard / D-pad navigation of the server list ──────────────────────────
  //
  // ★ This is the screen that has to work with NO TOUCH AT ALL: mirrored to a TV over
  // AirPlay with the phone face-down, this is where you choose a receiver, so a list you
  // cannot reach by keyboard makes the whole shack-mode idea moot.
  //
  // Scrolling uses the FlatList's own scrollToIndex, which sidesteps the measurement
  // problem the panels hit entirely — the list already knows where its rows are.
  /** How many of the CURRENTLY LISTED receivers the owner has closed to third-party apps. Counted
   *  off `instances` rather than the filtered list, so the banner does not vanish the moment you
   *  hide them — which would take away the only way back. */
  const restrictedCount = useMemo(() => instances.filter(blocksApps).length, [instances]);

  const listRef = useRef<FlatList<ListItem> | null>(null);
  /** ★ The optional high-detail map pack, for the footer line (installed / size / download progress). */
  const detailMaps = useDetailMaps();
  // ★★ The DEFAULT screen is the DraggableFlatList, with the whole chooser (custom URL,
  // discovered, directories) as its ListHeaderComponent — so `listData` is the server rows
  // BELOW that header. reveal() only ever had the plain FlatList's ref, so on the screen the
  // user actually sees, scrollToIndex did nothing and the highlight moved off-screen below
  // the fold. Focus was working the whole time; it simply could not be seen.
  const dragRef = useRef<any>(null);
  const listScrollY = useRef(0);
  const onListScroll = useCallback((e: any) => {
    listScrollY.current = e?.nativeEvent?.contentOffset?.y ?? 0;
  }, []);
  // ★ Two lists share this offset (the chooser and a directory), and a list that has not scrolled reports nothing — so
  //   a new view starts it at 0, or leaving a directory unscrolled would save the chooser's offset as its place.
  useEffect(() => { listScrollY.current = 0; }, [selectedDir]);
  // Each footer row's own view, so reveal can measure it rather than guessing.
  const ftrViews = useRef<Array<any>>([]);
  // ★★★ GATED ON SCREEN FOCUS, and this is not optional. A stack navigator keeps this
  // screen MOUNTED behind SDRScreen, so without the gate its key listener stayed live: an
  // Enter meant for the frequency box ALSO activated whichever row this list still had
  // focused, and the app silently connected to a stranger's receiver. Stuart hit exactly
  // that — "went to enter a frequency and suddenly found myself connected to M9PSY".
  //
  // ★ Any screen-level key listener needs this. Mounted is not the same as on screen, which
  // is the second time that distinction has bitten in this work.
  // ★★★ ONE OVERLAY RULE (controller audit, 2026-10-20 — PanelNav useOverlay): this was a hand-kept list
  //     (`!tcpModal && !editFav`) that missed IdentModal, PasswordModal, the PIN prompt, Recordings and the tour, so
  //     keys went on moving and pressing the list beneath them. Every pop-up now registers itself; the list yields
  //     while ANY is open.
  const overlayUp = useOverlayOpen();
  const listNavActive = screenFocused && !overlayUp && !connecting;

  // ── Add custom server / Edit favourite, by pad and keyboard (audit group B) ──
  // ★ Both had no keys and, on Android, no way out at all (a pad's B is consumed natively). Now: Back = Cancel, the
  //   protocol chips on the first row, then each field, then the keys on one row.
  const tcpNameRef = useRef<TextInput | null>(null);
  const tcpHostRef = useRef<TextInput | null>(null);
  const tcpPortRef = useRef<TextInput | null>(null);
  // ★★ The controller keyboard on this screen's fields (decided 10-20): Enter on a field with a PAD opens it — url mode
  //    for addresses, digits for a port, search (live) for the directory, text for names; a keyboard or touch puts
  //    the cursor in the field as before. A pad press while a field has the system keyboard hands it over.
  const customUrlRef = useRef(customUrl); customUrlRef.current = customUrl;
  const filterRef = useRef(filter); filterRef.current = filter;
  const tcpVals = useRef({ tcpName, tcpHost, tcpPort, editName, editUrl });
  tcpVals.current = { tcpName, tcpHost, tcpPort, editName, editUrl };
  const customField = usePadField({
    ref: customInputRef, mode: 'url', title: 'Custom server address',
    getValue: () => customUrlRef.current, setValue: setCustomUrl,
    onSubmit: () => { setTimeout(() => connectCustomRef.current(), 60); },
  });
  const filterField = usePadField({
    ref: filterInputRef, mode: 'search', title: 'Search the directory', live: true,
    getValue: () => filterRef.current, setValue: setFilter,
  });
  const tcpNameField = usePadField({ ref: tcpNameRef, mode: 'text', title: 'Name', getValue: () => tcpVals.current.tcpName, setValue: setTcpName });
  const tcpHostField = usePadField({ ref: tcpHostRef, mode: 'url', title: 'Host, IP or URL', getValue: () => tcpVals.current.tcpHost, setValue: setTcpHost });
  const tcpPortField = usePadField({ ref: tcpPortRef, mode: 'pin', title: 'Port', getValue: () => tcpVals.current.tcpPort, setValue: setTcpPort });
  const editNameField = usePadField({ ref: editNameRef, mode: 'text', title: 'Name', getValue: () => tcpVals.current.editName, setValue: setEditName });
  const editUrlField = usePadField({ ref: editUrlRef, mode: 'url', title: 'Address', getValue: () => tcpVals.current.editUrl, setValue: setEditUrl });
  const tcpNav = useFieldPopupNav(tcpModal, {
    name: 'add server', fields: PROTO_CHOICES.length + 3,
    fieldRow: (i) => (i < PROTO_CHOICES.length ? 0 : i - PROTO_CHOICES.length + 1),
    startAt: PROTO_CHOICES.length,   // the name box: Auto is already chosen
    keys: [() => setTcpModal(false), () => tcpModalConnect(false), () => tcpModalConnect(true)],
    onField: (i) => {
      if (i < PROTO_CHOICES.length) {
        const id = PROTO_CHOICES[i][0];
        setTcpProto(id);
        if (id !== 'auto') setTcpPort(String(DEFAULT_PORT[id as BackendType]));
        return;
      }
      [tcpNameField, tcpHostField, tcpPortField][i - PROTO_CHOICES.length]?.open();
    },
    onBack: () => setTcpModal(false),
  });
  const editNav = useFieldPopupNav(!!editFav, {
    // ★ GitHub #52: with a trusted certificate, its FORGET key is a third row under the address (Enter presses it).
    name: 'edit favourite', fields: editPin ? 3 : 2,
    keys: [() => setEditFav(null), () => { void saveEditFav(); }],
    onField: (i) => { if (i === 2) { void forgetEditPin(); return; } [editNameField, editUrlField][i]?.open(); },
    onBack: () => setEditFav(null),
  });
  // ★★ beta94 MY LOCATION's box: the town / locator field, then THIS PHONE'S LOCATION (a second row, as FORGET is above),
  //    then the keys — Close, Clear (only with an entered place), Use.
  const placeTextRef = useRef(placeText); placeTextRef.current = placeText;
  const placeUseRef = useRef(placeUseText); placeUseRef.current = placeUseText;
  const placeField = usePadField({
    ref: placeInputRef, mode: 'text', title: 'Town or locator',
    getValue: () => placeTextRef.current, setValue: setPlaceText,
    onSubmit: () => { setTimeout(() => { void placeUseRef.current(); }, 60); },
  });
  const placeEntered = myPlace?.src === 'entered';
  const placeNav = useFieldPopupNav(placeOpen, {
    name: 'my location', fields: 2,
    keys: placeEntered
      ? [closePlace, () => { void placeClear(); }, () => { void placeUseText(); }]
      : [closePlace, () => { void placeUseText(); }],
    onField: (i) => { if (i === 1) { void placeUsePhone(); return; } placeField.open(); },
    onBack: closePlace,
  });
  // ★ Recordings over the list: it has its own list nav; this makes the list beneath yield and Back close it.
  useOverlay(recordingsOpen, { name: 'recordings', onBack: () => setRecordingsOpen(false) });

  // ★★ ONE index space for the WHOLE screen. The chooser (custom URL, discovered,
  // DIRECTORIES) is the list's ListHeaderComponent, so it was never in `listData` and none
  // of it was reachable — Stuart could only get to favourites and custom servers. Two
  // separate navigations would mean two focus rings and a rule for moving between them; a
  // single space means Down simply walks off the header into the list, which is what a
  // reader expects because that is how the screen is laid out.
  //
  // The header rows append their action DURING RENDER, in JSX order, exactly as PanelNav's
  // rows do — so the order cannot drift from what is on screen the way a parallel array can.
  // ★ THREE zones, because the screen has three: the header chooser, the server list, then
  // the footer (call sign + DIRECTORIES). The footer renders AFTER the items, so a single
  // counter would have handed footer rows the same indices as list rows. Header rows are
  // numbered first, the list keeps the middle, and the footer is offset past both.
  //
  // ★★★ CLAIM INTO THE STAGE, READ THE COMMITTED BANK (V12 489 — src/utils/renderBank.ts). These were plain refs emptied
  // at the top of this render. A setState with an unchanged value (setRowSub(0) after every move) makes React call this
  // function again and then bail out WITHOUT rendering the rows — so the bank the key handlers read held only the slots
  // claimed here (RECORDINGS, the cog, the URL box…), never the rows claimed by ChooserRow / ChooserKey. The highlight
  // drawn on a DISCOVERED server was treated as a list row: the list scrolled away from it and Enter pressed another row.
  // `hdrActions` / `ftrActions` are the STAGE (render only); `hdrDone` / `ftrDone` are what is on screen (handlers).
  // ★★ The LENGTH comes from state too: published on each commit, so the nav's range follows the rows (it once stuck at
  // focus=12 of rows=13, unable to reach Manchester or the directories below it).
  const [zoneCounts, setZoneCounts] = useState({ h: 0, f: 0 });
  const zoneCountsRef = useRef(zoneCounts); zoneCountsRef.current = zoneCounts;
  const publishZones = () => {
    const h = hdrDone.current.length, f = ftrDone.current.length;
    if (h !== zoneCountsRef.current.h || f !== zoneCountsRef.current.f) setZoneCounts({ h, f });
  };
  const hdrBank = useRenderBank<() => void>();
  const ftrBank = useRenderBank<() => void>(() => publishZones());   // declared second: its commit runs after hdrBank's
  const hdrActions = hdrBank.stage, ftrActions = ftrBank.stage;
  const hdrDone = hdrBank.committed, ftrDone = ftrBank.committed;
  // Each header and footer row's own view (set as it commits), so reveal can measure it rather than guess.
  const hdrViews = useRef<Array<any>>([]);
  /** The list's own box (both lists), for measuring a header or footer row against what is actually visible. */
  const listBoxRef = useRef<View | null>(null);
  const selectedDirRef = useRef(selectedDir); selectedDirRef.current = selectedDir;
  /**
   * ★ scrollToIndex on a row the list has not laid out yet (a long directory, a held D-pad outrunning the windowing)
   *   throws without getItemLayout — reveal swallowed it and the highlight went on below the fold. Jump to the estimate,
   *   which makes the list lay that row out, then centre it properly — once, so a row that never lays out cannot loop.
   */
  const indexRetried = useRef(-1);
  const onScrollToIndexFailed = useCallback((info: { index: number; averageItemLength: number }) => {
    const target: any = selectedDirRef.current !== null ? listRef.current : dragRef.current;
    const again = indexRetried.current === info.index;
    indexRetried.current = again ? -1 : info.index;
    if (again) return;                                   // the second try failed too: the estimate stands
    try { target?.scrollToOffset?.({ offset: Math.max(0, info.averageItemLength * info.index), animated: false }); } catch {}
    setTimeout(() => {
      if (navFocusRef.current - hdrDone.current.length !== info.index) return;   // the highlight has moved on
      try { target?.scrollToIndex?.({ index: info.index, viewPosition: 0.5, animated: true }); } catch {}
    }, 80);
  }, []);   // eslint-disable-line react-hooks/exhaustive-deps

  /** ★ A directory row's press — the tap AND Enter (src/utils/pickerNav.ts directoryRowAction). */
  const pressDirectoryRow = (inst: SDRInstance) => {
    anchorRef.current = inst.url;   // ★ the row Back comes back to (pickerReturn.ts)
    const a = directoryRowAction(inst, blocksApps(inst));
    // SpyServer isn't a web backend: its "url" is spyserver://host:port and
    // it runs through the on-device shim, not a WebSocket to a page.
    if (a.do === 'spy') { connectSpy(a.host, a.port, inst.name, inst.sessionLimitMins); return; }
    if (a.do === 'vibeserver') { openDirectoryVibeServer(inst); return; }
    if (a.do === 'connect') connect(inst.url, inst.name, undefined, inst.longitude, inst.serverType as Exclude<SDRInstance['serverType'], 'vibeserver' | 'spyserver'>, a.compatOnly);
  };
  const pressDirectoryRowRef = useRef(pressDirectoryRow); pressDirectoryRowRef.current = pressDirectoryRow;

  /** ★ Lets the return from a radio put the pad's highlight on the receiver just left (pickerReturn.ts). */
  const listNavHandle = useRef<{ setFocus(index: number): void } | null>(null);
  const navFocus = useListNav(
    listNavActive,
    zoneCounts.h + listData.length + zoneCounts.f,
    (i) => {
      // Header, then the list, then the footer — the order they appear on screen.
      const hdr = hdrDone.current, ftr = ftrDone.current;
      if (i < hdr.length) { hdr[i]?.(); return; }
      if (i >= hdr.length + listData.length) { ftr[i - hdr.length - listData.length]?.(); return; }
      const it = listData[i - hdr.length];
      if (!it) return;
      if (it.kind === 'header') { if (it.collapsible) toggleGroup(it.groupKey); return; }
      if (it.kind === 'custom') { if (!connecting) connectFav(it.fav); return; }
      // ★★ ENTER = TAP (controller audit group H, 2026-10-20): the row's own press. Enter used to skip SpyServer
      //    rows, open a FULL receiver the tap refuses, and drop blocksApps — a restricted receiver opened outside
      //    compatibility mode.
      if (!connecting) pressDirectoryRowRef.current(it.data);
    },
    (i) => {
      // viewPosition 0.5 keeps focus mid-screen, which reads far better from across a
      // room than nudging it just inside the edge. Whichever list is actually mounted.
      // ★★ The COMMITTED counts (what is on screen), never the render stage — see useRenderBank above.
      const hdrLen = hdrDone.current.length;
      const target: any = selectedDir !== null ? listRef.current : dragRef.current;
      // ★ Header and footer rows sit outside the data: MEASURE the row and centre it in the list's own box. NOT
      //   scrollToEnd for the footer (the call sign and the UberSDR directory scrolled off the top: "it's reachable but
      //   as the list scrolls it's just out of view"), and NOT the top for the header (seven DISCOVERED servers and
      //   SEARCH AGAIN make it taller than a phone's list — the bottom ones sat below the fold, highlighted).
      const measureInto = (v: any) => {
        const box: any = listBoxRef.current;
        if (!v?.measureInWindow || !box?.measureInWindow) return false;
        box.measureInWindow((_bx: number, by: number, _bw: number, bh: number) => {
          v.measureInWindow((_x: number, y: number, _w: number, h: number) => {
            const to = revealOffset(listScrollY.current, { y: by, h: bh }, { y, h });
            if (to !== null) { try { target?.scrollToOffset?.({ offset: to, animated: true }); } catch {} }
          });
        });
        return true;
      };
      if (i < hdrLen) {
        // A control above the list (RECORDINGS, the cog, the URL box) has no view here: the list goes to its top.
        if (!measureInto(hdrViews.current[i])) { try { target?.scrollToOffset?.({ offset: 0, animated: true }); } catch {} }
        return;
      }
      if (i >= hdrLen + listData.length) { measureInto(ftrViews.current[i - hdrLen - listData.length]); return; }
      try { target?.scrollToIndex?.({ index: i - hdrLen, viewPosition: 0.5, animated: true }); }
      catch { /* index briefly out of range while the list rebuilds — harmless */ }
    },
    undefined,
    // ★ BACK STEPS OUT ONE LEVEL. Deepest first: inside a DIRECTORY it leaves it and returns to the chooser — without
    //   this a directory could be entered by keyboard and only left by touch. Otherwise it collapses the group the
    //   focus is standing in, walking BACK to the nearest header so it works from any row inside the group.
    () => {
      if (selectedDir !== null) {
        setSelectedDir(null); setInstances([]); setFilter(''); setError(null); setLoading(false);
        return true;
      }
      // ★ From the LIST position, not the global index (controller audit group H): it walked listData from the global
      //   index, so with header controls above it collapsed the wrong group (pickerZone, scripts/test_picker_nav.ts).
      const z = pickerZone(navFocusRef.current, hdrDone.current.length, listData.length, ftrDone.current.length);
      if (z?.zone !== 'list') return true;
      const j = headerAbove(listData.map((x) => x.kind), z.at);
      const h = j >= 0 ? listData[j] : undefined;
      if (h?.kind === 'header' && h.collapsible && !h.collapsed) toggleGroup(h.groupKey);
      return true;
    },
    { handle: listNavHandle },
  );

  // ★★★ ONE SCHEME (Stuart, 2026-10-18): the row letters (F favourite, D default, E edit, S sort) are gone — the row's
  // own buttons do those. Back (Backspace / Escape) is the only key with a meaning of its own here: step out one level.
  const navFocusRef = useRef(navFocus); navFocusRef.current = navFocus;

  // ── A row's own buttons by pad (controller audit group C) — see renderItem's `subOn`. ──
  const [rowSub, setRowSub] = useState(0);
  /** ★★ V12 beta98 a directory row's GALLERY (the server's own gallery, no radio taken): the server it reads */
  const [dirGallery, setDirGallery] = useState<{ base: string; name: string } | null>(null);
  const rowSubRef = useRef(0); rowSubRef.current = rowSub;
  const rowSubs = useRef<Record<number, Array<() => void>>>({});
  const listLenRef = useRef(listData.length); listLenRef.current = listData.length;
  // ★ Only when it is not already 0: a same-value setState still makes React call this screen once more (that bailed-out
  //   render is what emptied the old banks). Harmless now, but there is no reason to ask for it on every move.
  useEffect(() => { if (rowSubRef.current !== 0) setRowSub(0); }, [navFocus]);
  useEffect(() => {
    if (!listNavActive) return;
    // Above the list's own nav (priority 0): Left / Right / Enter / Back on a row that HAS buttons are the row's.
    const sub = addKeyListener('down', (e) => {
      if (e.typing) return;
      const li = navFocusRef.current - hdrDone.current.length;
      if (li < 0 || li >= listLenRef.current) return;
      const subsHere = rowSubs.current[li];
      if (!subsHere || !subsHere.length) return;
      const cur = rowSubRef.current;
      if (e.key === 'ArrowRight') { if (cur < subsHere.length) setRowSub(cur + 1); return true; }
      if (e.key === 'ArrowLeft') { if (cur > 0) { setRowSub(cur - 1); return true; } return; }
      if (e.key === 'Enter' && cur > 0) { subsHere[cur - 1]?.(); return true; }
      if (e.key === 'Back' && cur > 0) { setRowSub(0); return true; }
    }, { priority: 1 });
    return () => sub.remove();
  }, [listNavActive]);

  // ── ★★★ BACK FROM A RADIO LANDS WHERE YOU LEFT (Stuart, 2026-10-27) — src/utils/pickerReturn.ts ──────────────────
  /** A list row's receiver URL, or null for a header — the anchor's currency. */
  const rowUrl = (it: ListItem): string | null => (it.kind === 'custom' ? it.fav.url : it.kind === 'instance' ? it.data.url : null);
  /** Everything savePlace reads, current as of the last render. */
  const placeRef = useRef({ selectedDir, filter, openGroups, showRestricted, instances, listData });
  placeRef.current = { selectedDir, filter, openGroups, showRestricted, instances, listData };
  savePlaceRef.current = () => {
    const s = placeRef.current;
    const urls = s.listData.map(rowUrl);
    // ★ Consumed: one press, one departure. An anchor no longer in this list (pressed in a directory since left)
    //   is no anchor at all — the scroll alone is the place.
    const a = anchorRef.current; anchorRef.current = null;
    const at = a ? urls.indexOf(a) : -1;
    pickerPlace.save({
      owner: ownerRef.current, dir: s.selectedDir, filter: s.filter, openGroups: [...s.openGroups],
      showRestricted: s.showRestricted, instances: s.instances, scrollY: listScrollY.current,
      anchor: at >= 0 ? a : null, anchorIndex: at,
    });
  };
  /** The group a directory row is listed under in the current sort — the same keys listData groups by. */
  const groupOf = (i: SDRInstance): string => effectiveSort === 'country'
    ? ((i.countryCode || '').toUpperCase() || 'ZZ')
    : effectiveSort === 'snr' ? snrTier(i.bestSnr as number | null).key : distanceBand(i.distance).key;
  const groupOfRef = useRef(groupOf); groupOfRef.current = groupOf;
  /** ★ A touch user's highlight: the row just left, outlined for a few seconds. (A pad's is its focus ring.) */
  const [justLeft, setJustLeft] = useState<string | null>(null);
  useEffect(() => {
    if (!justLeft) return;
    const t = setTimeout(() => setJustLeft(null), 4000);
    return () => clearTimeout(t);
  }, [justLeft]);
  const [returning, setReturning] = useState<{ p: PickerPlace; remounted: boolean } | null>(null);
  /* ★★ ON FOCUS — the moment the listener is actually back, by whatever route: the menu's ← BACK, a lost-connection
   *  card's BACK TO SERVERS, the tuner's menu, a server-mode exit. Leaving saves; coming back takes it (once).
   *  ★ The groups are applied HERE, not at mount: a picker built under the radio re-seeds its open group as its
   *    location and data arrive, and that must be over before the saved groups go back on. */
  useFocusEffect(useCallback(() => {
    const p = pickerPlace.take(ownerRef.current);
    if (p) {
      const remounted = adoptedRef.current != null;
      adoptedRef.current = null;   // the adopted place is spent: a later return is an ordinary one
      const s = placeRef.current;
      const inst = p.anchor && s.selectedDir !== null ? s.instances.find((i) => i.url === p.anchor) : undefined;
      const base = remounted && s.selectedDir === p.dir ? p.openGroups : [...s.openGroups];
      setOpenGroups(new Set(groupsToRestore(base, inst ? groupOfRef.current(inst) : null)));
      setReturning({ p, remounted });
    }
    return () => { if (!handedOffRef.current) savePlaceRef.current(); };
  }, []));
  /* ★ Once the list has been rebuilt with those groups: scroll, highlight, focus. If the receiver has gone, the top of
   *  THIS list — the directory's, never the app's (planReturn). Not while a directory with no rows is still loading. */
  useEffect(() => {
    if (!returning || (loading && selectedDir !== null)) return;
    const { p, remounted } = returning;
    setReturning(null);
    const urls = listData.map(rowUrl);
    const plan = planReturn(p, urls, remounted);
    const target: any = selectedDir !== null ? listRef.current : dragRef.current;
    const go = () => {
      try {
        const sc = plan.scroll;
        if (sc.kind === 'offset') target?.scrollToOffset?.({ offset: sc.y, animated: false });
        else if (sc.kind === 'top') target?.scrollToOffset?.({ offset: 0, animated: false });
        else if (sc.kind === 'index') target?.scrollToIndex?.({ index: sc.index, viewPosition: 0.5, animated: false });
      } catch { /* a row not laid out yet: onScrollToIndexFailed estimates it */ }
    };
    requestAnimationFrame(go);
    // ★ A NEW list has laid out only its first rows: once more when the rest has been measured, so the offset lands.
    if (remounted && plan.scroll.kind !== 'stay') setTimeout(go, 160);
    if (plan.focus >= 0) {
      setJustLeft(urls[plan.focus]);
      if (keyboardModeNow()) listNavHandle.current?.setFocus(hdrDone.current.length + plan.focus);
    }
  }, [returning, listData, loading, selectedDir]);   // eslint-disable-line react-hooks/exhaustive-deps
  /* ★ An adopted directory left before its rows arrived has none to show: fetch them, keeping the search. */
  useEffect(() => {
    if (!adoptedDir || adopted?.instances.length) return;
    setLoading(true);
    fetchDirectory(adoptedDir, userLocRef.current?.lat, userLocRef.current?.lon)
      .then((list) => setInstances(list))
      .catch((e: any) => setError(e?.message || 'Failed to load this directory'))
      .finally(() => setLoading(false));
  }, []);   // eslint-disable-line react-hooks/exhaustive-deps

  if (!modeReady) return <SafeAreaView style={{ flex: 1, backgroundColor: '#0A0A12' }} />;

  /**
   * Claim a place in the focus order for something that ISN'T a row — the custom URL field
   * and its CONNECT button. Called during render, in JSX order, exactly like ChooserRow.
   *
   * ★ The URL box is the one control on this screen you MOST want a keyboard for — it is
   * where an IP address gets typed — and it was the one thing focus walked straight past,
   * because it is a TextInput rather than a Touchable. Enter on it focuses the field.
   */
  const chooserSlot = (onPress: () => void, zone?: 'footer') => {
    const foot = zone === 'footer';
    const bank = foot ? ftrActions.current : hdrActions.current;
    const i = bank.length;
    bank.push(onPress);
    // A slot is a control ABOVE the list (or a box inside it with no row of its own): nothing to measure — reveal sends
    // the list to its top, as it always did. Cleared so a row's view left at this index is never measured instead.
    (foot ? ftrViews : hdrViews).current[i] = null;
    const globalIndex = foot ? hdrActions.current.length + listData.length + i : i;
    return navFocus === globalIndex;
  };

  /** ★ The highlight on a header control (controller audit group C): the same ring the rows use. */
  const slotRing = (on: boolean) => (on ? { borderColor: focusC.ring, borderWidth: 2 } : null);

  /** A chooser row that takes part in the screen's single focus order. */
  const ChooserRow = ({ style, onPress, zone, children, ...rest }: any) => {
    const foot = zone === 'footer';
    const bank = foot ? ftrActions.current : hdrActions.current;
    const myIndex = bank.length;
    bank.push(onPress ?? (() => {}));
    // The footer is numbered past the header AND the whole list — by the time it renders,
    // the header count is final, because React renders the header first.
    const globalIndex = foot ? hdrActions.current.length + listData.length + myIndex : myIndex;
    const on = navFocus === globalIndex;
    return (
      <TouchableOpacity onPress={onPress}
        ref={(r: any) => { (foot ? ftrViews : hdrViews).current[myIndex] = r; }}
        style={[style, on && { borderColor: focusC.ring, borderWidth: 2 }]} {...rest}>
        {children}
      </TouchableOpacity>
    );
  };

  /** ★ A small key INSIDE a chooser row (a saved server's ✕, a discovered one's ☆) — its own stop in the header's
   *  order, straight after its row (React renders a row's children before its next sibling). Controller audit group C. */
  const ChooserKey = ({ style, onPress, children, ...rest }: any) => {
    const bank = hdrActions.current;
    const myIndex = bank.length;
    bank.push(onPress ?? (() => {}));
    const on = navFocus === myIndex;
    return (
      <TouchableOpacity onPress={onPress} ref={(r: any) => { hdrViews.current[myIndex] = r; }}
        style={[{ borderRadius: 6 }, style, on && { borderColor: focusC.ring, borderWidth: 2 }]} {...rest}>
        {children}
      </TouchableOpacity>
    );
  };

  const renderItem = ({ item, index, getIndex, drag, isActive }: {
    item: ListItem; index?: number; getIndex?: () => number | undefined;
    drag?: () => void; isActive?: boolean;
  }) => {
    // ★★ DraggableFlatList hands renderItem `getIndex()`, NOT `index` — so on the DEFAULT
    // screen (which is the draggable list) `index` was always undefined and the highlight
    // could never render, however correct the focus was. The plain FlatList passes `index`.
    // Two list components, two contracts, one renderItem shared between them.
    const idx = index ?? getIndex?.();
    // ★ The COMMITTED header count: a row can re-render on its own (the list windowing in as it scrolls), after a
    //   bailed-out render has emptied the stage. Publishing a new count re-renders the screen, so this catches up.
    const navOn = idx != null && (idx + hdrDone.current.length) === navFocus;
    // ★★ THE ROW'S OWN BUTTONS (controller audit group C, 2026-10-20): ✎ ☆ ♥ on a saved server, ☆ ♡ on a directory
    //    row, the favourites' sort chip — none were reachable by pad. On the highlighted row, Right walks onto them and
    //    Left back to the row; Enter presses the one lit; Back returns to the row (see the listener by useListNav).
    const subs: Array<() => void> = [];
    if (idx != null) rowSubs.current[idx] = subs;
    const subOn = (fn: () => void) => { subs.push(fn); return navOn && rowSub === subs.length; };
    const subRing = (on: boolean) => (on ? { borderWidth: 2, borderColor: focusC.ring, borderRadius: 6 } : null);
    // Explicit collapsible section headers (favourites / country groups / OTHER).
    if (item.kind === 'header') {
      // ★ Headers are navigable (Enter collapses them) but had NO focus styling, so the
      // caret walked through them invisibly and the keys looked dead until it happened to
      // land on a server row. A header is often the FIRST row, so that was the usual case.
      const hdrFocus = navOn ? { borderWidth: 2, borderColor: focusC.ring, borderRadius: 4 } : null;
      // The FAVOURITES header carries a tappable sort chip (Most Used / A–Z / Nearest / SNR / Manual).
      if (item.groupKey === '__fav') {
        return (
          <View style={hdrFocus}>
            <View style={{ flexDirection: 'row', alignItems: 'center', justifyContent: 'space-between', paddingRight: 6 }}>
              <View style={{ flex: 1 }}>
                <SectionHeader label={item.count > 0 ? `${item.label}  (${item.count})` : item.label} fs={fs} F={F} C={C} />
              </View>
              <TouchableOpacity onPress={cycleFavSort} style={[styles.sortBtn, { borderColor: C.border }, subRing(subOn(cycleFavSort))]} activeOpacity={0.7}>
                <Text style={{ fontFamily: F, fontSize: fs(10.5), color: C.key, letterSpacing: 1 }}>⇅ {FAV_SORT_LABEL[favSort]}</Text>
              </TouchableOpacity>
            </View>
            {favSort === 'manual' && (
              <Text style={{ fontFamily: F, fontSize: fs(10.5), color: C.textDim, letterSpacing: 0.5, paddingHorizontal: 2, marginTop: 2, marginBottom: 4 }}>
                ≡ Tap and hold a server to drag it into order
              </Text>
            )}
          </View>
        );
      }
      return (
        <View style={hdrFocus}><SectionHeader
          label={item.count > 0 ? `${item.label}  (${item.count})` : item.label}
          fs={fs} F={F} C={C}
          collapsible={item.collapsible}
          collapsed={item.collapsed}
          onToggle={item.collapsible ? () => toggleGroup(item.groupKey) : undefined}
        /></View>
      );
    }

    if (item.kind === 'custom') {
      const fav = item.fav;
      const isDefault = defaultInst?.url === fav.url;
      const canDrag = favSort === 'manual' && !!drag;
      const body = (
          <TouchableOpacity
            style={[styles.row, { borderColor: navOn ? focusC.ring : justLeft === fav.url ? C.key : C.borderBright,
                                  borderWidth: navOn || justLeft === fav.url ? 2 : 1,
                                  backgroundColor: isActive ? C.keyBgAct : 'rgba(255,100,100,0.06)' }]}
            onPress={() => connectFav(fav)}
            onLongPress={canDrag ? drag : undefined}
            delayLongPress={180}
            disabled={connecting}
          >
            <View style={styles.rowMain}>
              <View style={styles.nameRow}>
                <View style={fav.serverType === 'owrx' ? styles.logoChip : undefined}>
                  {TYPE_LOGOS[fav.serverType ?? 'ubersdr']
                    ? <Image source={TYPE_LOGOS[fav.serverType ?? 'ubersdr']} style={styles.typeLogo} resizeMode="contain" />
                    : <Text style={{ fontFamily: F, fontSize: fs(14), color: C.text }}>📻</Text>}
                </View>
                <Text style={{ fontFamily: F, fontSize: fs(16), color: C.text, flex: 1 }} numberOfLines={1}>
                  {isDefault ? '★ ' : ''}{fav.name}
                </Text>
              </View>
              <Text style={{ fontFamily: F, fontSize: fs(10), color: C.textDim }} numberOfLines={1}>{fav.url}</Text>
              {(() => {
                // ★ IN USE, with a time when we can give one. "in use" alone leaves someone
                // refreshing forever; "free in 4 min" tells them whether to wait or move on.
                // ★ No badge at all when occupancy is UNKNOWN — silence is honest, a green
                // "free" that then fails to connect is not.
                const occ = occupancy[fav.url];
                if (!occ || !occ.busy) return null;
                const left = occ.freeInSec;
                const txt = left > 60 ? `IN USE · free in ~${Math.ceil(left / 60)} min`
                          : left >= 0 ? 'IN USE · free shortly'
                          : 'IN USE';
                return (
                  <Text style={{ fontFamily: F, fontSize: fs(9.5), color: C.warn,
                                 letterSpacing: 0.5, marginTop: 2 }}>
                    {txt}{occ.admin ? '  ·  admin can override' : ''}
                  </Text>
                );
              })()}
              {(() => {
                const bits: string[] = [];
                if (favSort === 'nearest') {
                  const d = favDist(fav, favMeta, userLocRef.current);
                  bits.push(Number.isFinite(d) ? `◍ ${Math.round(d).toLocaleString()} km` : '◍ distance unknown');
                } else if (favSort === 'snr') {
                  const s = favSnr(fav, favMeta);
                  bits.push(s != null ? `▲ SNR ${Math.round(s)} dB` : '▽ no SNR data');
                } else if (favSort === 'type') {
                  bits.push(`▣ ${TYPE_NAME[favType(fav)] ?? 'Custom'}`);
                }
                if (favSort !== 'snr' && favSort !== 'nearest' && (fav.visits ?? 0) > 0)
                  bits.push(`★ ${fav.visits} visit${fav.visits === 1 ? '' : 's'}`);
                return bits.length ? (
                  <Text style={{ fontFamily: F, fontSize: fs(9.5), color: C.textDim, letterSpacing: 0.5 }}>{bits.join('   ')}</Text>
                ) : null;
              })()}
            </View>
            <View style={styles.rowRight}>
              {favIsCustom(fav) && (
                <TouchableOpacity style={[{ padding: 4 }, subRing(subOn(() => openEditFav(fav)))]} onPress={() => openEditFav(fav)}>
                  <Text style={{ fontSize: fs(16), color: C.keyDim }}>✎</Text>
                </TouchableOpacity>
              )}
              <TouchableOpacity style={[{ padding: 4 }, subRing(subOn(() => isDefault ? handleClearDefault() : handleSetDefault({ name: fav.name, url: fav.url })))]}
                onPress={() => isDefault ? handleClearDefault() : handleSetDefault({ name: fav.name, url: fav.url })}>
                <Text style={{ fontSize: fs(18), color: isDefault ? C.key : C.keyDim }}>{isDefault ? '★' : '☆'}</Text>
              </TouchableOpacity>
              <TouchableOpacity style={[{ padding: 4 }, subRing(subOn(() => handleToggleFav(fav)))]} onPress={() => handleToggleFav(fav)}>
                <Text style={{ fontSize: fs(18), color: C.red }}>♥</Text>
              </TouchableOpacity>
              {canDrag && (
                <TouchableOpacity /* nav-skip: the drag handle is a gesture (reorder by pad is on the NICE list) */ style={{ paddingLeft: 6, paddingVertical: 4 }} onPressIn={drag} delayLongPress={0}>
                  <Text style={{ fontSize: fs(20), color: C.keyDim }}>≡</Text>
                </TouchableOpacity>
              )}
            </View>
          </TouchableOpacity>
      );
      return canDrag ? <ScaleDecorator>{body}</ScaleDecorator> : body;
    }

    const inst = item.data;
    const isDefault = defaultInst?.url === inst.url;
    const versionOld = isVersionOld(inst.version);
    const favoured = isFav(inst.url);
    // Full receiver — greyed out + unselectable. The two directories report the
    // count with OPPOSITE meaning: UberSDR's `users` = FREE slots (20/20 = empty,
    // 0/20 = full); KiwiSDR's `users` = IN-USE (4/4 = full). So full-ness flips.
    const st = inst.serverType ?? 'ubersdr';
    const isFull = inst.maxUsers > 0 && (st === 'ubersdr'
      ? inst.users <= 0              // ubersdr: 0 free slots = full
      : inst.users >= inst.maxUsers); // kiwi: all in use = full

    return (
        <TouchableOpacity
          style={[
            styles.row,
            { borderColor: C.border },
            isDefault && { borderColor: C.borderBright, backgroundColor: C.keyBgAct },
            favoured && !isDefault && { borderColor: 'rgba(255,80,80,0.4)' },
            isFull && { opacity: 0.4 },
            // ★ The receiver just left (pickerReturn.ts) — under the focus ring, which still wins.
            justLeft === inst.url && { borderColor: C.key, borderWidth: 2 },
            // Focus LAST so it wins over default/favourite colouring — the caret must never
            // be hidden by the very rows you are most likely to be standing on.
            navOn && { borderColor: focusC.ring, borderWidth: 2 },
          ]}
          onPress={() => pressDirectoryRow(inst)}
          disabled={connecting || isFull}
        >
          <View style={styles.rowMain}>
            <View style={styles.nameRow}>
              <View style={(inst.serverType ?? 'ubersdr') === 'owrx' ? styles.logoChip : undefined}>
                {TYPE_LOGOS[inst.serverType ?? 'ubersdr']
                  ? <Image source={TYPE_LOGOS[inst.serverType ?? 'ubersdr']} style={styles.typeLogo} resizeMode="contain" />
                  : <Text style={{ fontFamily: F, fontSize: fs(14), color: C.text }}>📻</Text>}
              </View>
              <Text style={{ fontFamily: F, fontSize: fs(16), ...meaningText(C.m, blocksApps(inst) ? C.bad : C.text), flex: 1 }} numberOfLines={1}>
                {isDefault ? '★ ' : ''}{flagEmoji(inst.countryCode) ? flagEmoji(inst.countryCode) + ' ' : ''}{inst.name}
              </Text>
              {/* ★★★ A PADLOCK WHEN NOTHING HERE IS OPEN — a master PIN, or every radio holding its
                  own. Stuart, 2026-09-24. It is a statement of fact, not a refusal: the row still
                  opens, and the receiver asks for the PIN. What it saves is the tap that finds out.
                  ★ A server with one public radio shows NO padlock, deliberately — see allLocked. */}
              {inst.allLocked ? (
                <Text style={{ fontFamily: F, fontSize: fs(13), color: C.textDim, marginLeft: 6 }}>
                  {'\u{1F512}'}
                </Text>
              ) : null}
              {inst.version ? (
                <Text style={{ fontFamily: F, fontSize: fs(11), ...meaningText(C.m, versionOld ? C.bad : C.textDim), marginLeft: 6 }}>
                  v{inst.version}
                </Text>
              ) : null}
            </View>
            {versionOld && (
              <Text style={{ fontFamily: F, fontSize: fs(11), ...meaningText(C.m, C.bad), marginTop: 2 }}>
                ⚠ Older than v{MIN_RECOMMENDED_VERSION} — may have visual glitches
              </Text>
            )}
            {/* ★★★ THE OWNER DOES NOT PERMIT THIRD-PARTY APPS (ext_api = 0). Say so HERE, before
                anyone spends a connection on it: the receiver admits you, streams audio, then closes
                at ~10 s without a word, which for months read as our bug. It is a policy, not a
                fault — so name it plainly, do not offer a retry, and point at the one thing that
                DOES work: the owner's own web page, which is public. */}
            {blocksApps(inst) && (
              <Text style={{ fontFamily: F, fontSize: fs(11), ...meaningText(C.m, C.bad), marginTop: 2 }}>
                ⚠ Owner does not allow third-party apps — opens in compatibility mode
              </Text>
            )}
            {/* ★★★ A RADIO ANOTHER PROGRAM ON THAT SERVER IS HOLDING (Stuart, 2026-10-18: "make it so the
                directory shows the server but shows the radio in use in another app"). The server stays
                listed — it is up, and its other radios may be free — but the row says so BEFORE the tap,
                rather than letting somebody walk into a radio that cannot start. The server's word only
                (inUseElsewhere); an older server never sends it and its row is unchanged. */}
            {(() => {
              const rs = inst.serverType === 'vibeserver' ? (inst.radios ?? []) : [];
              const held = rs.filter((r) => r.inUseElsewhere === true);
              if (!held.length) return null;
              const txt = rs.length === 1
                ? 'Radio in use by another app on that server — try again later'
                : held.length === rs.length
                  ? `All ${rs.length} radios in use by another app on that server`
                  : `${held.map((r) => r.label).join(', ')} in use by another app on that server`;
              return (
                <Text style={{ fontFamily: F, fontSize: fs(11), ...meaningText(C.m, C.bad), marginTop: 2 }} numberOfLines={2}>
                  ⚠ {txt}
                </Text>
              );
            })()}
            {/* ★★ b103 A TEF RADIO HAS NO SPECTRUM — said plainly before the tap, so a newcomer does not read the missing
                waterfall as a broken server (Stuart 12-06). The radio's own `driver` (vibeserverRadios.isAudioOnlyRadio). */}
            {(() => {
              const rs = inst.serverType === 'vibeserver' ? (inst.radios ?? []) : [];
              const ao = rs.filter((r) => isAudioOnlyRadio(r));
              if (!ao.length) return null;
              const txt = ao.length === rs.length ? AUDIO_ONLY_TAG : `${ao.map((r) => r.label).join(', ')}: ${AUDIO_ONLY_TAG.toLowerCase()}`;
              return (
                <Text style={{ fontFamily: F, fontSize: fs(11), color: C.textDim, marginTop: 2 }} numberOfLines={2}>{txt}</Text>
              );
            })()}
            {/* The hardware as the receiver itself reports it — "KiwiSDR 2 v1.902", "Web-888 …". */}
            {inst.hardware ? (
              <Text style={{ fontFamily: F, fontSize: fs(11), color: C.textDim, marginTop: 2 }} numberOfLines={1}>
                {inst.hardware}
              </Text>
            ) : null}
            <View style={styles.metaRow}>
              {inst.location ? (
                <Text style={{ fontFamily: F, fontSize: fs(12.5), color: C.value }} numberOfLines={1}>{inst.location}</Text>
              ) : null}
              {inst.callsign ? (
                <Text style={{ fontFamily: F, fontSize: fs(12.5), color: C.textDim }}>
                  {inst.location ? '  ·  ' : ''}{inst.callsign}
                </Text>
              ) : null}
              {inst.distance != null ? (
                <Text style={{ fontFamily: F, fontSize: fs(12.5), color: C.textDim }}>
                  {'  ·  '}{inst.distance < 1 ? '<1' : Math.round(inst.distance)} km
                </Text>
              ) : null}
            </View>
            {/* ★★ V12 beta98 MAPS AND GALLERY STRAIGHT FROM THE DIRECTORY (Stuart 11-28) — the owner chose "Landing screen
                and VibeSDR.net directory" and the server has something to show (its dirMaps / dirGallery). Each opens the
                same viewer as the landing's keys, with no radio taken: the AIR & SEA MAP screen, or the gallery over this
                list. Never on a server behind a whole-server PIN (directoryLinksOf). */}
            {(() => {
              if (inst.serverType !== 'vibeserver') return null;
              const dl = directoryLinksOf(inst);
              if (!dl.maps && !dl.gallery) return null;
              const openMap = () => openAirSeaScreen(navigation, { baseUrl: inst.url, name: inst.name, authSuffix: '' });
              const openGal = () => setDirGallery({ base: inst.url, name: inst.name });
              const key = (label: string, fn: () => void, id: string) => (
                <TouchableOpacity key={id} testID={id} accessibilityRole="button"
                  accessibilityLabel={label === 'MAPS' ? `Open ${inst.name}'s air and sea map — no radio is used` : `Open ${inst.name}'s gallery — no radio is used`}
                  style={[{ borderWidth: 1, borderColor: C.key, borderRadius: 6, paddingHorizontal: 10, paddingVertical: 3, marginRight: 8 }, subRing(subOn(fn))]}
                  onPress={fn} disabled={connecting}>
                  <Text style={{ fontFamily: F, fontSize: fs(11.5), color: C.key, letterSpacing: 1 }}>{label}</Text>
                </TouchableOpacity>
              );
              return (
                <View style={{ flexDirection: 'row', marginTop: 6 }}>
                  {dl.maps && key('MAPS', openMap, 'dirMaps')}
                  {dl.gallery && key('GALLERY', openGal, 'dirGallery')}
                </View>
              );
            })()}
            {inst.bestSnr != null ? (
              <Text style={{ fontFamily: F, fontSize: fs(11), color: snrColor(inst.bestSnr, C), marginTop: 2 }}>
                {snrLabel(inst.bestSnr)}
              </Text>
            ) : null}
          </View>
          <View style={styles.rowRight}>
            {(inst.users != null && inst.maxUsers) ? (
              <Text style={{ fontFamily: F, fontSize: fs(12), color: isFull ? C.bad : C.textDim, fontWeight: isFull ? 'bold' : 'normal' }}>
                {isFull ? 'FULL ' : ''}{inst.users}/{inst.maxUsers}
              </Text>
            ) : null}
            <TouchableOpacity style={[{ padding: 4 }, subRing(subOn(() => isDefault ? handleClearDefault() : handleSetDefault({ name: inst.name, url: inst.url })))]}
              onPress={() => isDefault ? handleClearDefault() : handleSetDefault({ name: inst.name, url: inst.url })}>
              <Text style={{ fontSize: fs(18), color: isDefault ? C.key : C.keyDim }}>{isDefault ? '★' : '☆'}</Text>
            </TouchableOpacity>
            <TouchableOpacity style={[{ padding: 4 }, subRing(subOn(() => handleToggleFav({ name: inst.name, url: inst.url, serverType: inst.serverType,
                latitude: inst.latitude ?? undefined, longitude: inst.longitude ?? undefined, bestSnr: inst.bestSnr ?? undefined,
                custom: false })))]}
              onPress={() => handleToggleFav({ name: inst.name, url: inst.url, serverType: inst.serverType,
                latitude: inst.latitude ?? undefined, longitude: inst.longitude ?? undefined, bestSnr: inst.bestSnr ?? undefined,
                custom: false })}>
              <Text style={{ fontSize: fs(18), color: favoured ? C.red : C.keyDim }}>{favoured ? '♥' : '♡'}</Text>
            </TouchableOpacity>
          </View>
        </TouchableOpacity>
    );
  };

  return (
    <SafeAreaView style={[styles.safe, { backgroundColor: C.bg }]}
                    onTouchStart={() => { setKbHint(false); noteTouchInteraction(); }}>
      {/* ★★ V12 TWO SERVERS — the first server is still in your ear while you pick the second. */}
      {!!dualSolo && (
        <View style={[styles.dualBanner, { borderColor: C.borderBright }]} accessibilityLiveRegion="polite">
          <Text style={{ fontFamily: F, fontSize: fs(13), color: dualSolo.ended ? C.bad : C.text, lineHeight: fs(18) }}>
            {dualSolo.ended
              ? `${dualSolo.name} has ended — ${dualSolo.ended}.`
              : `${dual.note ? `${dual.note} ` : ''}${dualSolo.name} is still playing. Pick another server — VibeServer, UberSDR, KiwiSDR, Web-888, OpenWebRX${dualSolo.kind === 'fmdx' ? '' : ' or FM-DX'}${dualSolo.radioKey ? ', or this one again for another of its radios,' : ''} — to hear both: this one in your left ear, the new one in your right.`}
          </Text>
          {!dualSolo.ended && (
            <View style={{ flexDirection: 'row', gap: 18, marginTop: 8 }}>
              <TouchableOpacity onPress={backToSolo} hitSlop={8} accessibilityRole="button"
                                style={[{ borderRadius: 6, paddingHorizontal: 4 }, slotRing(chooserSlot(backToSolo))]}
                                accessibilityLabel={`Back to ${dualSolo.name}`}>
                <Text style={{ fontFamily: F, fontSize: fs(14), color: C.key }} numberOfLines={1}>‹ Back to {dualSolo.name}</Text>
              </TouchableOpacity>
              <TouchableOpacity onPress={() => abandonDual()} hitSlop={8} accessibilityRole="button"
                                style={[{ borderRadius: 6, paddingHorizontal: 4 }, slotRing(chooserSlot(() => abandonDual()))]}
                                accessibilityLabel={`Stop listening to ${dualSolo.name}`}>
                <Text style={{ fontFamily: F, fontSize: fs(14), color: C.key }}>✕ Stop</Text>
              </TouchableOpacity>
            </View>
          )}
        </View>
      )}
      <IdentModal
        visible={!!identModal}
        initial={identPrefill}
        onSubmit={async (id) => {
          const m = identModal; setIdentModal(null);
          await setKiwiIdent(id);
          setKiwiIdentValue(id);
          const c = m?.connect;
          if (c) connect(c.url, c.name, c.password, c.lon, c.type);
        }}
        onCancel={() => setIdentModal(null)}
      />
      <PasswordModal
        visible={!!pwModal}
        serverUrl={pwModal?.url ?? ''}
        onSubmit={pw => { const m = pwModal; setPwModal(null); if (m) connect(m.url, m.name, pw); }}
        onCancel={() => setPwModal(null)}
      />
      <VibePinPrompt
        visible={!!pinAsk}
        name={pinAsk?.name ?? ''}
        initial={pinAsk?.initial ?? ''}
        note={pinAsk?.note}
        onSubmit={(pin, save) => finishPinAsk({ pin, save })}
        onCancel={() => finishPinAsk(null)}
      />

      {/* Add RTL-TCP server: friendly name + host:port; Connect, or Save & Connect. */}
      <Modal visible={tcpModal} transparent animationType="fade" onRequestClose={() => setTcpModal(false)}>
        <View style={styles.tcpBackdrop}>
          <View style={[styles.tcpCard, { borderColor: C.borderBright }]}>
            <Text style={{ fontFamily: F, fontSize: fs(16), color: C.text, letterSpacing: 1, marginBottom: 10 }}>CUSTOM SERVER</Text>
            {/* AUTO is the default and handles almost everything — the probe reads the
                server's own landing page. The explicit choices exist for rtl_tcp and
                SpyServer on NON-STANDARD ports: they're raw TCP with no HTTP to sniff,
                so nothing can identify them but the user. */}
            <View style={{ flexDirection: 'row', flexWrap: 'wrap', gap: 6, marginBottom: 10 }}>
              {PROTO_CHOICES.map(([id, label], ci) => (
                <NavWrap key={id} on={tcpNav.field(ci)} color={tcpNav.ring}>
                <TouchableOpacity onPress={() => {
                    setTcpProto(id);
                    if (id !== 'auto') setTcpPort(String(DEFAULT_PORT[id as BackendType]));
                  }}
                  style={[styles.tcpBtnAlt, { alignItems: 'center',
                          borderColor: tcpProto === id ? C.borderBright : C.border,
                          backgroundColor: tcpProto === id ? C.keyBgAct : 'transparent' }]}>
                  <Text style={{ fontFamily: F, fontSize: fs(12), color: tcpProto === id ? C.key : C.keyIdle }}>{label}</Text>
                </TouchableOpacity>
                </NavWrap>
              ))}
            </View>
            <Text style={{ fontFamily: F, fontSize: fs(11), color: C.textDim, marginBottom: 10 }}>
              {tcpProto === 'auto'
                ? 'We probe the address and work out what it is. Leave this on Auto unless you\'re adding an rtl_tcp or SpyServer on an unusual port — those speak raw TCP and can\'t be detected.'
                : tcpProto === 'spyserver'
                ? 'Low bandwidth — works over hotspots and mobile data. Speaks the SpyServer protocol used by SDR# and SDR++.'
                : tcpProto === 'rtltcp'
                ? 'Raw full-rate IQ — needs a fast local network. Works with virtually all SDR software.'
                : `Connect as ${PROTO_LABEL[tcpProto as BackendType]}, without probing.`}
            </Text>
            <TextInput ref={tcpNameRef} style={[styles.tcpInput, { color: C.value, borderColor: C.border, fontFamily: F }, tcpNav.field(PROTO_CHOICES.length) && { borderColor: tcpNav.ring, borderWidth: 2 }]}
              placeholder="Name (e.g. Shack Pi)" placeholderTextColor={C.textDim}
              value={tcpName} onChangeText={setTcpName} autoCorrect={false} {...tcpNameField.fieldProps} />
            <TextInput ref={tcpHostRef} style={[styles.tcpInput, { color: C.value, borderColor: C.border, fontFamily: F }, tcpNav.field(PROTO_CHOICES.length + 1) && { borderColor: tcpNav.ring, borderWidth: 2 }]}
              placeholder="Host, IP or URL (e.g. stuey3d.freemyip.com)" placeholderTextColor={C.textDim}
              value={tcpHost} onChangeText={setTcpHost} autoCapitalize="none" autoCorrect={false} keyboardType="url" {...tcpHostField.fieldProps} />
            <TextInput ref={tcpPortRef} style={[styles.tcpInput, { color: C.value, borderColor: C.border, fontFamily: F }, tcpNav.field(PROTO_CHOICES.length + 2) && { borderColor: tcpNav.ring, borderWidth: 2 }]}
              placeholder={tcpProto === 'auto' ? 'Port' : `Port (default ${DEFAULT_PORT[tcpProto as BackendType]})`}
              placeholderTextColor={C.textDim}
              value={tcpPort} onChangeText={setTcpPort} keyboardType="number-pad" {...tcpPortField.fieldProps} />
            <View style={{ flexDirection: 'row', justifyContent: 'flex-end', marginTop: 14, gap: 8, flexWrap: 'wrap' }}>
              <NavWrap on={tcpNav.key(0)} color={tcpNav.ring}>
              <TouchableOpacity style={[styles.tcpBtnAlt, { borderColor: C.border }]} onPress={() => setTcpModal(false)}>
                <Text style={{ fontFamily: F, fontSize: fs(13), color: C.keyIdle }}>Cancel</Text>
              </TouchableOpacity>
              </NavWrap>
              <NavWrap on={tcpNav.key(1)} color={tcpNav.ring}>
              <TouchableOpacity style={[styles.tcpBtnAlt, { borderColor: C.borderBright }]} onPress={() => tcpModalConnect(false)}>
                <Text style={{ fontFamily: F, fontSize: fs(13), color: C.key }}>Connect</Text>
              </TouchableOpacity>
              </NavWrap>
              <NavWrap on={tcpNav.key(2)} color={tcpNav.ring}>
              <TouchableOpacity style={[styles.tcpBtn, { backgroundColor: C.keyFill }]} onPress={() => tcpModalConnect(true)}>
                <Text style={{ fontFamily: F, fontSize: fs(13), color: '#1a1205', fontWeight: '600' }}>Save & Connect</Text>
              </TouchableOpacity>
              </NavWrap>
            </View>
          </View>
        </View>
      </Modal>

      {/* Edit a saved custom server (pencil): change its name / address in place. Type re-detects on
          the next connect if the address changed, so no type picker is needed here. */}
      <Modal visible={!!editFav} transparent animationType="fade" onRequestClose={() => setEditFav(null)}>
        <View style={styles.tcpBackdrop}>
          <View style={[styles.tcpCard, { borderColor: C.borderBright }]}>
            <Text style={{ fontFamily: F, fontSize: fs(16), color: C.text, letterSpacing: 1, marginBottom: 10 }}>EDIT SERVER</Text>
            <TextInput ref={editNameRef} style={[styles.tcpInput, { color: C.value, borderColor: C.border, fontFamily: F }, editNav.field(0) && { borderColor: editNav.ring, borderWidth: 2 }]}
              placeholder="Name" placeholderTextColor={C.textDim}
              value={editName} onChangeText={setEditName} autoCorrect={false} {...editNameField.fieldProps} />
            <TextInput ref={editUrlRef} style={[styles.tcpInput, { color: C.value, borderColor: C.border, fontFamily: F }, editNav.field(1) && { borderColor: editNav.ring, borderWidth: 2 }]}
              placeholder="Address (host, IP or URL)" placeholderTextColor={C.textDim}
              value={editUrl} onChangeText={setEditUrl} autoCapitalize="none" autoCorrect={false} keyboardType="url" {...editUrlField.fieldProps} />
            {/* ★ GitHub #52: a certificate trusted on first use for this server's host:port — and the way to forget it. */}
            {editPin && (
              <View style={{ marginTop: 10, gap: 6 }}>
                <Text style={{ fontFamily: F, fontSize: fs(11), color: C.textDim, letterSpacing: 1 }}>TRUSTED CERTIFICATE (SHA-256)</Text>
                <Text selectable style={{ fontFamily: Platform.select({ ios: 'Courier', default: 'monospace' }), fontSize: fs(11), color: C.value }}>
                  {formatFingerprint(editPin.sha256)}
                </Text>
                <NavWrap on={editNav.field(2)} color={editNav.ring} style={{ alignSelf: 'flex-start' }}>
                <TouchableOpacity style={[styles.tcpBtnAlt, { borderColor: C.border, alignSelf: 'flex-start' }]} onPress={forgetEditPin}>
                  <Text style={{ fontFamily: F, fontSize: fs(13), color: C.keyIdle }}>Forget certificate</Text>
                </TouchableOpacity>
                </NavWrap>
              </View>
            )}
            <View style={{ flexDirection: 'row', justifyContent: 'flex-end', marginTop: 14, gap: 8, flexWrap: 'wrap' }}>
              <NavWrap on={editNav.key(0)} color={tcpNav.ring}>
              <TouchableOpacity style={[styles.tcpBtnAlt, { borderColor: C.border }]} onPress={() => setEditFav(null)}>
                <Text style={{ fontFamily: F, fontSize: fs(13), color: C.keyIdle }}>Cancel</Text>
              </TouchableOpacity>
              </NavWrap>
              <NavWrap on={editNav.key(1)} color={tcpNav.ring}>
              <TouchableOpacity style={[styles.tcpBtn, { backgroundColor: C.keyFill }]} onPress={saveEditFav}>
                <Text style={{ fontFamily: F, fontSize: fs(13), color: '#1a1205', fontWeight: '600' }}>Save changes</Text>
              </TouchableOpacity>
              </NavWrap>
            </View>
          </View>
        </View>
      </Modal>
      {/* ★★ beta94 MY LOCATION (Stuart 11-25): a town or locator, or this phone's location, or CLEAR. The same stored place
          as the SATELLITE box and the spots map; it stays on this phone and never reaches a server (myPlace.ts). */}
      <Modal visible={placeOpen} transparent animationType="fade" onRequestClose={closePlace}>
        <KeyboardAvoidingView style={styles.flex} behavior={Platform.OS === 'ios' ? 'padding' : undefined}>
        <View style={styles.tcpBackdrop}>
          <View style={[styles.tcpCard, { borderColor: C.borderBright }]}>
            <Text style={{ fontFamily: F, fontSize: fs(16), color: C.text, letterSpacing: 1, marginBottom: 6 }}>{MY_PLACE_TITLE}</Text>
            <Text style={{ fontFamily: F, fontSize: fs(13), color: myPlace ? C.value : C.textDim, marginBottom: 10 }}>
              In use: {myPlaceLine(myPlace)}
            </Text>
            <TextInput ref={placeInputRef} style={[styles.tcpInput, { color: C.value, borderColor: C.border, fontFamily: F }, placeNav.field(0) && { borderColor: placeNav.ring, borderWidth: 2 }]}
              placeholder={MY_PLACE_ENTRY_HINT} placeholderTextColor={C.textDim}
              value={placeText} onChangeText={setPlaceText} autoCorrect={false} autoCapitalize="words"
              returnKeyType="done" onSubmitEditing={() => { void placeUseText(); }} editable={!placeBusy}
              accessibilityLabel="Nearest town or Maidenhead locator" {...placeField.fieldProps} />
            <NavWrap on={placeNav.field(1)} color={placeNav.ring} style={{ alignSelf: 'flex-start' }}>
            <TouchableOpacity style={[styles.tcpBtnAlt, { borderColor: C.border, alignSelf: 'flex-start' }]} disabled={placeBusy}
              onPress={() => { void placeUsePhone(); }} accessibilityRole="button"
              accessibilityLabel="Use this phone's location (approximate)">
              <Text style={{ fontFamily: F, fontSize: fs(13), color: C.key }}>
                {placeBusy ? 'Asking…' : (IS_TV ? '⌖ Use this device’s location' : '⌖ Use this phone’s location')}
              </Text>
            </TouchableOpacity>
            </NavWrap>
            <Text style={{ fontFamily: F, fontSize: fs(11), color: C.textDim, marginTop: 10, lineHeight: fs(16) }}>{MY_PLACE_HELP}</Text>
            <View style={{ flexDirection: 'row', justifyContent: 'flex-end', marginTop: 14, gap: 8, flexWrap: 'wrap' }}>
              <NavWrap on={placeNav.key(0)} color={placeNav.ring}>
              <TouchableOpacity style={[styles.tcpBtnAlt, { borderColor: C.border }]} onPress={closePlace}>
                <Text style={{ fontFamily: F, fontSize: fs(13), color: C.keyIdle }}>Close</Text>
              </TouchableOpacity>
              </NavWrap>
              {placeEntered && (
                <NavWrap on={placeNav.key(1)} color={placeNav.ring}>
                <TouchableOpacity style={[styles.tcpBtnAlt, { borderColor: C.border }]} onPress={() => { void placeClear(); }}
                  accessibilityLabel="Clear the entered place">
                  <Text style={{ fontFamily: F, fontSize: fs(13), color: C.keyIdle }}>Clear</Text>
                </TouchableOpacity>
                </NavWrap>
              )}
              <NavWrap on={placeNav.key(placeEntered ? 2 : 1)} color={placeNav.ring}>
              <TouchableOpacity style={[styles.tcpBtn, { backgroundColor: C.keyFill, opacity: placeText.trim() && !placeBusy ? 1 : 0.5 }]}
                disabled={!placeText.trim() || placeBusy} onPress={() => { void placeUseText(); }}>
                <Text style={{ fontFamily: F, fontSize: fs(13), color: '#1a1205', fontWeight: '600' }}>Use</Text>
              </TouchableOpacity>
              </NavWrap>
            </View>
          </View>
        </View>
        </KeyboardAvoidingView>
      </Modal>
      <KeyboardAvoidingView style={styles.flex} behavior={Platform.OS === 'ios' ? 'padding' : undefined}>

        {/* Header */}
        <View style={[styles.header, { borderBottomColor: C.border }]}>
          <View style={styles.headerLeft}>
            <Text style={{ fontFamily: F, fontSize: fs(24), fontWeight: 'bold', color: C.brand, letterSpacing: 3,
              textShadowColor: C.brandGlow, textShadowOffset: { width: 0, height: 0 }, textShadowRadius: 8 }}>
              VibeSDR
            </Text>
            <Text style={{ fontFamily: F, fontSize: fs(10), color: C.textDim, letterSpacing: 1 }}>v{APP_VERSION}</Text>
            {/* ★ Keyboard hint as a SUBTITLE (Stuart) — prose under the title rather than a
                bordered strip of glyphs. It reads as part of the page instead of an alert,
                and it costs no list rows. Scoped to THIS screen's actions; the full
                scrollable shortcut reference lives in the main menu. */}
          </View>
          {/* ★★ RECORDINGS, WITHOUT OPENING A RECEIVER (NickB / Stuart, 2026-10-10: "Top of the directory page can we
              have a recordings button … lists it by server name and then chronologically"). The same list as the
              audio menu's, all servers equal here. */}
          {/* ★ RECORDINGS and the cog take part in the pad's order (controller audit group C, 2026-10-20). */}
          <TouchableOpacity onPress={() => setRecordingsOpen(true)} hitSlop={8} accessibilityRole="button"
                            accessibilityLabel="Recordings"
                            style={[{ paddingVertical: 6, paddingHorizontal: 10, marginRight: 4, borderWidth: 1,
                                     borderColor: C.border, borderRadius: 6 }, slotRing(chooserSlot(() => setRecordingsOpen(true)))]}>
            <Text style={{ fontFamily: F, fontSize: fs(11), color: C.key, letterSpacing: 1 }}>⏺ RECORDINGS</Text>
          </TouchableOpacity>
          {/* ⚙ = factory reset (the mode-change badge is gone — single skin now) */}
          <TouchableOpacity style={[{ padding: 10, borderRadius: 6 }, slotRing(chooserSlot(handleMasterReset))]} onPress={handleMasterReset} hitSlop={8}>
            <Text style={{ fontSize: fs(22), color: C.keyIdle }}>⚙</Text>
          </TouchableOpacity>
        </View>

        {/* ★ Full width, BELOW the title row — inside headerLeft it competed with the cog
            for space and was clipped underneath it in portrait. (Stuart, 2026-07-25.) */}
        {kbHint && (
          <Text style={[styles.kbHint, { color: C.textDim }]} numberOfLines={2}>
            {kbHintPad
              ? 'Controller: the D-pad moves · enter connects · back goes back · SELECT shows the guide'
              : 'Keyboard: arrows or W A S D move · Enter connects · Backspace or Esc goes back'}
          </Text>
        )}

        {/* Default banner */}
        {defaultInst && (
          <View style={[styles.defaultBanner, { borderBottomColor: C.borderBright, backgroundColor: C.keyBgAct }]}>
            <Text style={{ fontFamily: F, fontSize: fs(9), color: C.text, letterSpacing: 2, flexShrink: 0 }}>★ AUTO-CONNECT</Text>
            <Text style={{ fontFamily: F, fontSize: fs(12), color: C.text, flex: 1 }} numberOfLines={1}>{defaultInst.name}</Text>
            <TouchableOpacity onPress={handleClearDefault} style={[{ paddingHorizontal: 8, paddingVertical: 4, borderRadius: 6 }, slotRing(chooserSlot(handleClearDefault))]}>
              <Text style={{ fontFamily: F, fontSize: fs(14), color: C.red }}>✕</Text>
            </TouchableOpacity>
          </View>
        )}

        {/* Directory back row — only inside an open directory */}
        {selectedDir !== null && (
          <TouchableOpacity
            style={[styles.backRow, { borderBottomColor: C.border }, slotRing(chooserSlot(() => { setSelectedDir(null); setInstances([]); setFilter(''); setError(null); setLoading(false); }))]}
            onPress={() => { setSelectedDir(null); setInstances([]); setFilter(''); setError(null); setLoading(false); }}
          >
            <Text style={{ fontFamily: F, fontSize: fs(13), color: C.key }}>‹ Directories</Text>
            <Text style={{ fontFamily: F, fontSize: fs(11), color: C.textDim, letterSpacing: 1 }}>
              {DIRECTORIES.find(d => d.id === selectedDir)?.name ?? ''}
            </Text>
          </TouchableOpacity>
        )}

        {/* Custom URL — chooser only */}
        {selectedDir === null && (() => {
        const urlFocused = chooserSlot(() => customField.open());
        return (
        <View ref={tourRef('customUrl')} collapsable={false} style={styles.customRow}>
          {/* ★ THE EXAMPLE MUST SHOW A PORT. Without one it reads as "hostname only", and a bare
              hostname resolves to port 80 — where essentially no receiver listens. KiwiSDR,
              Web-888, OpenWebRX and UberSDR all default to 8073. Reported 2026-08-03: this box
              gave no clue what belonged in it, so the + modal got used instead — and that path
              then hit the port-dropped-from-the-URL bug in parseTcpEntry. */}
          <TextInput
            ref={customInputRef}
            style={[styles.urlInput, { fontFamily: F, fontSize: fs(12), color: C.value, borderColor: urlFocused ? focusC.ring : C.border },
                    urlFocused && { borderWidth: 2 }]}
            placeholder="Custom URL  e.g. sdr.example.com:8073"
            placeholderTextColor={C.textDim}
            value={customUrl}
            onChangeText={setCustomUrl}
            autoCapitalize="none"
            autoCorrect={false}
            keyboardType="url"
            returnKeyType="go"
            onSubmitEditing={connectCustom}
            {...customField.fieldProps}
          />
          {customSpyTarget ? (
            /* SpyServer link pasted — favourite into the SpyServer list (no http
               default-star; SpyServer isn't a default-instance auto-connect). */
            <TouchableOpacity
              style={[styles.connectBtn, { borderColor: C.border, paddingHorizontal: 10 }, slotRing(chooserSlot(() => toggleSpyFav(customSpyTarget.host, customSpyTarget.port)))]}
              onPress={() => toggleSpyFav(customSpyTarget.host, customSpyTarget.port)}
            >
              {(() => {
                const fav = tcpFavs.some(f => f.proto === 'spyserver'
                  && f.host === customSpyTarget.host && f.port === customSpyTarget.port);
                return <Text style={{ fontSize: fs(18), color: fav ? C.red : C.keyDim }}>{fav ? '♥' : '♡'}</Text>;
              })()}
            </TouchableOpacity>
          ) : normalisedCustomUrl ? (
            <>
              {/* Heart — favourite this custom URL */}
              <TouchableOpacity
                style={[styles.connectBtn, { borderColor: C.border, paddingHorizontal: 10 }, slotRing(chooserSlot(() => urlHeartPress.current()))]}
                onPress={() => urlHeartPress.current()}
              >
                <Text style={{ fontSize: fs(18), color: customFav ? C.red : C.keyDim }}>
                  {customFav ? '♥' : '♡'}
                </Text>
              </TouchableOpacity>
              {(() => { urlHeartPress.current = () => {
                  const url     = normalisedCustomUrl;
                  const fallback = url.replace(/^https?:\/\//, '');
                  // Already a favourite → just un-favourite. Otherwise ask for a name.
                  if (customFav) { handleToggleFav({ name: fallback, url: customFav.url }); return; }
                  // ★ With a pad or keyboard: no native prompt — saved under its address, as on Android.
                  if (Platform.OS === 'ios' && (Alert as any).prompt && !keyboardModeNow()) {
                    (Alert as any).prompt(
                      'Name this favourite',
                      url,
                      [
                        { text: 'Cancel', style: 'cancel' },
                        { text: 'Save', onPress: (text?: string) =>
                            favouriteCustomUrl(url, (text && text.trim()) || fallback) },
                      ],
                      'plain-text',
                      fallback,
                    );
                  } else {
                    favouriteCustomUrl(url, fallback);
                  }
                }; return null; })()}
              {/* Star — set as default */}
              <TouchableOpacity
                style={[styles.connectBtn, { borderColor: C.border, paddingHorizontal: 10 }, slotRing(chooserSlot(() => urlStarPress.current()))]}
                onPress={() => urlStarPress.current()}
              >
                <Text style={{ fontSize: fs(18), color: defaultInst?.url === normalisedCustomUrl ? C.key : C.keyDim }}>
                  {defaultInst?.url === normalisedCustomUrl ? '★' : '☆'}
                </Text>
              </TouchableOpacity>
              {(() => { urlStarPress.current = () => {
                  const url  = normalisedCustomUrl;
                  const name = url.replace(/^https?:\/\//, '');
                  if (defaultInst?.url === url) {
                    handleClearDefault();
                  } else {
                    appAlert('Set as Default', `Auto-connect to "${name}" on every startup?`, [
                      { text: 'Cancel', style: 'cancel' },
                      { text: 'Set Default', onPress: async () => {
                          await setDefaultInstance({ name, url });
                          setDefaultInst({ name, url });
                        },
                      },
                    ]);
                  }
                }; return null; })()}
            </>
          ) : null}
          <TouchableOpacity
            style={[styles.connectBtn, { borderColor: C.borderBright }, connecting && { opacity: 0.5 }, slotRing(chooserSlot(() => { if (!connecting) connectCustom(); }))]}
            onPress={connectCustom}
            disabled={connecting}
          >
            <Text style={{ fontFamily: F, fontSize: fs(11), fontWeight: 'bold', color: C.key, letterSpacing: 1 }}>
              {connecting ? '...' : 'CONNECT'}
            </Text>
          </TouchableOpacity>
        </View>
        ); })()}

        {/* Filter + Sort toggle — directory view only */}
        {selectedDir !== null && (
        <View style={styles.filterRow}>
          <TextInput
            ref={filterInputRef}
            style={[styles.filterInput, { fontFamily: F, fontSize: fs(11), color: C.value, borderColor: C.border, flex: 1 },
                    slotRing(chooserSlot(() => filterField.open()))]}
            placeholder="Search name, location or callsign…"
            placeholderTextColor={C.textDim}
            value={filter}
            onChangeText={setFilter}
            autoCapitalize="none"
            autoCorrect={false}
            {...filterField.fieldProps}
          />
          <TouchableOpacity
            style={[styles.sortBtn, { borderColor: effectiveSort !== 'nearest' ? C.borderBright : C.border },
                    availModes.length < 2 && { opacity: 0.5 }, availModes.length >= 2 && slotRing(chooserSlot(() => sortPress.current()))]}
            disabled={availModes.length < 2}
            onPress={() => sortPress.current()}
          >
            <Text style={{ fontFamily: F, fontSize: fs(11), color: effectiveSort !== 'nearest' ? C.key : C.keyIdle, letterSpacing: 1 }}>
              {effectiveSort === 'snr' ? '📶 SNR' : effectiveSort === 'country' ? '🌍 COUNTRY' : '📍 NEAR'}
            </Text>
          </TouchableOpacity>
          {(() => { sortPress.current = () => {
              // Cycle only through the modes usable right now (skips SNR on Receiverbook, NEAR
              // with no location). Persist so it sticks when the mode becomes available again.
              const next = availModes[(availModes.indexOf(effectiveSort) + 1) % availModes.length];
              setSortMode(next);
              AsyncStorage.setItem('vibe.picker.sort', next).catch(() => {});
            }; return null; })()}
          {collapsibleKeys.length > 0 && (
            <TouchableOpacity style={[styles.sortBtn, { borderColor: C.border }, slotRing(chooserSlot(toggleAllGroups))]} onPress={toggleAllGroups}>
              <Text style={{ fontFamily: F, fontSize: fs(11), color: C.keyIdle, letterSpacing: 1 }}>
                {allGroupsOpen ? '▾ ALL' : '▸ ALL'}
              </Text>
            </TouchableOpacity>
          )}
        </View>
        )}

        {/* Body: directory list when one is open, else the chooser.
            ★ In a box of its own, so reveal can measure a row against what the list actually shows (V12 489). */}
        <View ref={listBoxRef} collapsable={false} style={{ flex: 1 }}>
        {selectedDir !== null ? (
          loading ? (
            <View style={styles.centred}>
              <Text style={{ fontFamily: F, fontSize: fs(12), color: C.textDim }}>Loading…</Text>
            </View>
          ) : error ? (
            <View style={styles.centred}>
              <Text style={{ fontFamily: F, fontSize: fs(12), ...meaningText(C.m, C.bad), textAlign: 'center' }}>{error}</Text>
              <TouchableOpacity onPress={() => openDirectory(selectedDir)}
                style={[{ borderRadius: 6, paddingHorizontal: 6, paddingVertical: 2 }, slotRing(chooserSlot(() => openDirectory(selectedDir)))]}>
                <Text style={{ fontFamily: F, fontSize: fs(12), color: C.key, textDecorationLine: 'underline' }}>Retry</Text>
              </TouchableOpacity>
            </View>
          ) : (
            <FlatList
              ref={listRef}
              onScroll={onListScroll}
              scrollEventThrottle={16}
              data={listData}
              onScrollToIndexFailed={onScrollToIndexFailed}
              // ★★ WITHOUT THIS THE SELECTION BOX NEVER APPEARS. FlatList only re-renders
              // rows when `data` or `extraData` changes, and the focused index is external
              // state — so focus was moving correctly and invisibly, which is exactly what
              // Stuart saw, and why an Enter could connect to a server he could not see.
              extraData={[navFocus, showRestricted, rowSub, justLeft]}
              style={{ flex: 1 }}
              /* ★★★ THE RED-ROW EXPLANATION, WITH ITS OWN SHOW/HIDE. Only appears when this
                 directory actually lists receivers whose owner has switched third-party access off
                 — a banner about a situation you are not in is just noise. The button is IN the
                 banner because that is where the question arises (Stuart). */
              ListHeaderComponent={
                /* ★ Not on tvOS: there the restricted receivers are hidden and cannot be revealed
                   (no compatibility mode without a WebView), so a banner offering to SHOW them
                   would be an offer we cannot honour. Nothing is lost — they are unusable there. */
                restrictedCount > 0 && !IS_TV ? (
                  <View style={{ borderWidth: 1, borderColor: C.bad, borderRadius: 8,
                                 paddingHorizontal: 10, paddingVertical: 8, marginBottom: 8,
                                 flexDirection: 'row', alignItems: 'center', gap: 10 }}>
                    <Text style={{ fontFamily: F, fontSize: fs(11.5), ...meaningText(C.m, C.bad), flex: 1, lineHeight: fs(16) }}>
                      {/* ★ "in red" is only true while `bad` IS red — red text makes it white bold (meaningsFor). */}
                      {restrictedCount} receiver{restrictedCount === 1 ? '' : 's'} shown {C.m.badBold ? 'in bold white' : 'in red'} do not allow
                      third-party apps like VibeSDR — their owner has turned that off. They need
                      compatibility mode, which opens the receiver's own web page.
                    </Text>
                    <TouchableOpacity
                      onPress={() => setShowRestricted(v => !v)}
                      style={[{ borderWidth: 1, borderColor: C.bad, borderRadius: 6,
                               paddingHorizontal: 10, paddingVertical: 6 }, slotRing(chooserSlot(() => setShowRestricted(v => !v)))]}
                    >
                      <Text style={{ fontFamily: F, fontSize: fs(11), ...meaningText(C.m, C.bad) }}>
                        {showRestricted ? 'HIDE' : 'SHOW'}
                      </Text>
                    </TouchableOpacity>
                  </View>
                ) : null
              }
              keyExtractor={item => item.kind === 'header' ? 'hdr:' + item.groupKey : item.kind === 'custom' ? 'custom:' + item.fav.url : 'inst:' + item.data.url}
              renderItem={renderItem}
              contentContainerStyle={{ paddingHorizontal: 12, paddingBottom: 40 + insets.bottom }}
              ItemSeparatorComponent={() => <View style={{ height: 6 }} />}
              ListEmptyComponent={
                <Text style={{ fontFamily: F, fontSize: fs(12), color: C.textDim, textAlign: 'center', marginTop: 40 }}>
                  No servers found
                </Text>
              }
            />
          )
        ) : (
          <DraggableFlatList
            ref={dragRef}
            onScrollOffsetChange={(y: number) => { listScrollY.current = y; }}
            extraData={[navFocus, rowSub, justLeft]}   // same reason as the FlatList above
            data={listData}
            onScrollToIndexFailed={onScrollToIndexFailed}
            containerStyle={{ flex: 1 }}
            onDragEnd={({ data }) => handleFavDragEnd(data)}
            activationDistance={12}
            keyExtractor={item => item.kind === 'header' ? 'hdr:' + item.groupKey : item.kind === 'custom' ? 'custom:' + item.fav.url : 'inst:' + item.data.url}
            renderItem={renderItem as any}
            contentContainerStyle={{ paddingHorizontal: 12, paddingBottom: 40 + insets.bottom }}
            ItemSeparatorComponent={() => <View style={{ height: 6 }} />}
            ListHeaderComponent={
              <View style={{ marginBottom: 4 }}>
                {/* RTL-SDR — the dongle plugged into THIS phone. Two things you can do
                    with it, so it reads as one heading with two choices rather than a
                    "Local Hardware" row with a share action bolted underneath.
                    Android only: iOS has no USB host SDR. */}
                {Platform.OS === 'android' && (<>
                  <SectionHeader label={localSdrLabel || 'USB SDR'} fs={fs} F={F} C={C} />
                  {/* ★ "…detected" — see tryUsbLaunch. Shown only for a radio plugged in during
                      THIS session: as a permanent line it would say nothing the heading above it
                      does not already say. */}
                  {!!usbJustAttached && (
                    <Text style={{ fontFamily: F, fontSize: fs(12), color: C.green, marginBottom: 6 }}
                          numberOfLines={1}>
                      {usbJustAttached} detected
                    </Text>
                  )}
                  {/* ★★★ WHILE SERVING, THIS ROW IS A LOOPBACK CLIENT — NOT A SECOND SHIM.
                      connectLocal() opens the USB device and calls stopSpectrumInternal() first,
                      so pressing Listen with a server running would tear down the very radio the
                      server is sharing and drop everybody on it. The dongle is one resource; the
                      way to hear it while serving is to be an ordinary listener on our own server,
                      over 127.0.0.1. See connectLoopback. */}
                  <ChooserRow
                    style={[styles.row, { borderColor: serving.running ? C.green : C.borderBright }]}
                    onPress={() => (serving.running ? connectLoopback() : connectLocal())}
                  >
                    <View style={styles.rowMain}>
                      <Text style={{ fontFamily: F, fontSize: fs(16), color: serving.running ? C.green : C.text }} numberOfLines={1}>Listen</Text>
                      <Text style={{ fontFamily: F, fontSize: fs(11.5), color: C.textDim, marginTop: 2 }} numberOfLines={1}>
                        {serving.running
                          ? `server via local loopback · ${serving.listeners}/${serving.maxUsers} connected`
                          : 'tune the dongle plugged into this phone (USB-C OTG)'}
                      </Text>
                    </View>
                    <View style={{ marginLeft: 4 }}><UsbSdrIcon size={26} color={serving.running ? C.green : C.key} strokeWidth={2.4} /></View>
                    <Text style={{ fontFamily: F, fontSize: fs(20), color: C.keyDim, marginLeft: 8 }}>›</Text>
                  </ChooserRow>
                  {/* ★★★ THE SERVING INDICATOR IS THE SAFETY OF THE FEATURE, not decoration.
                        On 2026-09-02 this phone sat at 3x its normal CPU for an hour and the
                        reason was invisible — a server had been left running. A background job
                        with no indicator is a trap, so the row that STARTS serving is also the
                        row that says it is still happening, and it is the only green thing on the
                        page. keepOnExit: this is a "let me look at it" tap, so backing out of the
                        server screen must not silently stop the server. */}
                  {rtlTcpServerSupported && (
                    <ChooserRow
                      style={[styles.row, { borderColor: serving.running ? C.green : C.borderBright }]}
                      onPress={() => navigation.navigate('ServerChoice', {} as never)}   // ★★★ beta96 the entry: remembered type, or the choice
                    >
                      <View style={styles.rowMain}>
                        <Text style={{ fontFamily: F, fontSize: fs(16), color: serving.running ? C.green : C.text }} numberOfLines={1}>
                          {serving.running ? '● Currently serving' : '⇆ Use as server'}
                        </Text>
                        <Text style={{ fontFamily: F, fontSize: fs(11.5), color: C.textDim, marginTop: 2 }} numberOfLines={1}>
                          {serving.running
                            ? `${serving.listeners}/${serving.maxUsers} connected — tap for the server screen`
                            : 'serve this radio to other devices on your Wi-Fi'}
                        </Text>
                      </View>
                      <Text style={{ fontFamily: F, fontSize: fs(20), color: C.keyDim, marginLeft: 8 }}>›</Text>
                    </ChooserRow>
                  )}
                </>)}

                {/* CUSTOM SERVER — any address you type. The probe works out what's
                    actually listening (VibeServer, OWRX, Kiwi, UberSDR, FM-DX,
                    rtl_tcp, SpyServer), so one box reaches every backend. */}
                <View style={{ marginTop: Platform.OS === 'android' ? 10 : 0 }}>
                  <SectionHeader label="CUSTOM SERVER" fs={fs} F={F} C={C} />
                  {tcpFavs.map((f) => (
                    <ChooserRow key={`${f.host}:${f.port}`}
                      style={[styles.row, { borderColor: C.borderBright }]}
                      onPress={() => { void connectTcpFav(f); }}
                      onLongPress={() => { void tcpFavActions(f); }}
                    >
                      <Image source={require('../../assets/rtltcp.png')}
                        style={{ width: 26, height: 26, tintColor: C.key, marginRight: 8 }} resizeMode="contain" />
                      <View style={styles.rowMain}>
                        <Text style={{ fontFamily: F, fontSize: fs(16), color: C.text }} numberOfLines={1}>{f.name}</Text>
                        <Text style={{ fontFamily: F, fontSize: fs(11.5), color: C.textDim, marginTop: 2 }} numberOfLines={1}>
                          {PROTO_LABEL[(f.proto ?? 'rtltcp') as BackendType] ?? 'auto'} · {f.host}:{f.port}
                        </Text>
                      </View>
                      <ChooserKey hitSlop={{ top: 10, bottom: 10, left: 10, right: 10 }}
                        onPress={() => appAlert('Delete', `Remove "${f.name}"?`, [
                          { text: 'Cancel', style: 'cancel' },
                          { text: 'Delete', style: 'destructive', onPress: () => removeTcpFav(f) },
                        ])}>
                        <Text style={{ fontFamily: F, fontSize: fs(18), color: C.keyDim, paddingHorizontal: 8 }}>✕</Text>
                      </ChooserKey>
                    </ChooserRow>
                  ))}
                  <ChooserRow
                    style={[styles.row, { borderColor: C.keyDim, borderStyle: 'dashed' }]}
                    onPress={() => setTcpModal(true)}
                  >
                    <View style={styles.rowMain}>
                      <Text style={{ fontFamily: F, fontSize: fs(15), color: C.key }} numberOfLines={1}>+ Add custom server</Text>
                      <Text style={{ fontFamily: F, fontSize: fs(11.5), color: C.textDim, marginTop: 2 }} numberOfLines={1}>
                        name + address of any SDR server — we work out the type
                      </Text>
                    </View>
                  </ChooserRow>
                </View>

                {/* DISCOVERED — RTL-TCP servers found automatically on the local
                    network via mDNS/Bonjour. ★ Shown wherever the app can browse, even
                    with nothing found: its SEARCH AGAIN row is most needed exactly then. */}
                {(mdnsDiscoverySupported || discoveredNew.length > 0) && (
                  <View style={{ marginTop: 10 }}>
                    <SectionHeader label="DISCOVERED" fs={fs} F={F} C={C} />
                    {discoveredNew.map((s) => (
                      <ChooserRow key={`disc-${s.host}:${s.port}`}
                        style={[styles.row, { borderColor: C.borderBright }]}
                        onPress={() => s.proto === 'vibeserver'
                          ? openVibeServer(s.host, s.port, s.name, s.pin)
                          : connectTcp(s.host, s.port, s.name)}
                      >
                        <Image source={require('../../assets/rtltcp.png')}
                          style={{ width: 26, height: 26, tintColor: C.key, marginRight: 8 }} resizeMode="contain" />
                        <View style={styles.rowMain}>
                          <Text style={{ fontFamily: F, fontSize: fs(16), color: C.text }} numberOfLines={1}>{s.name}</Text>
                          <Text style={{ fontFamily: F, fontSize: fs(11.5), color: C.textDim, marginTop: 2 }} numberOfLines={1}>
                            {s.proto === 'vibeserver'
                              ? `VibeServer · ${s.host}:${s.port}${s.pin ? ' · 🔒' : ''}`
                              : `rtl_tcp · ${s.host}:${s.port} · on your network`}
                          </Text>
                        </View>
                        <ChooserKey hitSlop={{ top: 10, bottom: 10, left: 10, right: 10 }}
                          onPress={() => saveDiscovered(s)}>
                          <Text style={{ fontFamily: F, fontSize: fs(20), color: C.keyDim, paddingHorizontal: 8 }}>☆</Text>
                        </ChooserKey>
                      </ChooserRow>
                    ))}
                    {/* ★★ SEARCH AGAIN (Stuart, 2026-10-20: "sometimes it wont find a server until I close and open
                        again"). A real restart of the network browse — stop, start, rows not found again within a few
                        seconds dropped — not a re-render. A ChooserRow, so the pad and keyboard reach it like any row;
                        dashed like "+ Add custom server", the other row that is an action rather than a server. */}
                    {mdnsDiscoverySupported && (
                      <ChooserRow
                        style={[styles.row, { borderColor: C.keyDim, borderStyle: 'dashed' }]}
                        onPress={() => mdnsRef.current?.refresh()}
                        accessibilityRole="button"
                        accessibilityLabel="Search again for servers on this network"
                      >
                        <View style={styles.rowMain}>
                          <Text style={{ fontFamily: F, fontSize: fs(15), color: C.key }} numberOfLines={1}>
                            {mdnsSearching ? '↻ Searching…' : '↻ Search again'}
                          </Text>
                          <Text style={{ fontFamily: F, fontSize: fs(11.5), color: C.textDim, marginTop: 2 }} numberOfLines={1}>
                            {mdnsSearching
                              ? 'looking for servers on this network'
                              : discoveredNew.length > 0
                                ? 'look again for servers on this network'
                                : discovered.length > 0
                                  ? 'the servers found here are already in your list'
                                  : 'none found on this network — tap to look again'}
                          </Text>
                        </View>
                      </ChooserRow>
                    )}
                  </View>
                )}
              </View>
            }
            ListFooterComponent={
              <View style={{ marginTop: 14 }}>
                {/* ★★ beta94 MY LOCATION — where the list's distances (and Local Hardware's satellites, spots and maps)
                    are worked out from. Shows which is in use; tap to type a town / locator, use the phone's, or clear. */}
                <ChooserRow zone="footer"
                  style={[styles.row, { borderColor: C.border, marginBottom: 6 }]}
                  onPress={() => { setPlaceText(''); setPlaceOpen(true); }}
                  accessibilityRole="button"
                  accessibilityLabel={`My location: ${myPlaceLine(myPlace)}. Tap to change.`}
                >
                  <View style={styles.rowMain}>
                    <Text style={{ fontFamily: F, fontSize: fs(10.5), color: C.section, letterSpacing: 1 }} numberOfLines={1}>{MY_PLACE_TITLE}</Text>
                    <Text style={{ fontFamily: F, fontSize: fs(16), color: myPlace ? C.value : C.textDim, marginTop: 3 }} numberOfLines={1}>
                      {myPlaceLine(myPlace)}
                    </Text>
                  </View>
                  <View style={styles.rowRight}>
                    <Text style={{ fontFamily: F, fontSize: fs(18), color: C.keyDim }}>✎</Text>
                  </View>
                </ChooserRow>
                {/* KiwiSDR call sign — saved once, sent automatically on every Kiwi connect.
                    Sits above the directories because that's where Kiwi lives; tap to add/edit. */}
                <ChooserRow zone="footer"
                  style={[styles.row, { borderColor: C.border, marginBottom: 12 }]}
                  onPress={() => { setIdentPrefill(kiwiIdentValue); setIdentModal({}); }}
                >
                  <View style={styles.rowMain}>
                    <Text style={{ fontFamily: F, fontSize: fs(10.5), color: C.section, letterSpacing: 1 }} numberOfLines={1}>PREFILL KIWISDR CALL SIGN</Text>
                    <Text style={{ fontFamily: F, fontSize: fs(16), color: kiwiIdentValue ? C.value : C.textDim, marginTop: 3 }} numberOfLines={1}>
                      {kiwiIdentValue || 'Not set — tap to add'}
                    </Text>
                  </View>
                  <View style={styles.rowRight}>
                    <Text style={{ fontFamily: F, fontSize: fs(18), color: C.keyDim }}>✎</Text>
                  </View>
                </ChooserRow>
                <SectionHeader label="DIRECTORIES" fs={fs} F={F} C={C} />
                {DIRECTORIES.map(d => (
                  <ChooserRow zone="footer"
                    key={d.id}
                    style={[styles.row, { borderColor: C.border, marginBottom: 6 }]}
                    onPress={() => openDirectory(d.id)}
                  >
                    <View style={styles.rowMain}>
                      <Text style={{ fontFamily: F, fontSize: fs(16), color: C.text }} numberOfLines={1}>{d.name}</Text>
                      <Text style={{ fontFamily: F, fontSize: fs(11.5), color: C.textDim, marginTop: 2 }} numberOfLines={1}>{d.desc}</Text>
                    </View>
                    <View style={styles.rowRight}>
                      {d.kinds.map(k => (
                        <View key={k} style={k === 'owrx' ? styles.logoChip : undefined}>
                          {TYPE_LOGOS[k]
                            ? <Image source={TYPE_LOGOS[k]} style={styles.typeLogo} resizeMode="contain" />
                            : <Text style={{ fontFamily: F, fontSize: fs(18), color: C.text }}>📻</Text>}
                        </View>
                      ))}
                      <Text style={{ fontFamily: F, fontSize: fs(20), color: C.keyDim, marginLeft: 4 }}>›</Text>
                    </View>
                  </ChooserRow>
                ))}
                <Text style={{ fontFamily: F, fontSize: fs(10.5), color: C.textDim, lineHeight: fs(15),
                               paddingHorizontal: 6, paddingTop: 10, paddingBottom: 4 }}>
                  ⚠ KiwiSDRs have very few listening slots, so owners choose who connects. Some
                  allow only their own web page and refuse apps like VibeSDR; some block broadcast
                  or commercial bands and disconnect you the moment you tune there. A refusal or
                  sudden drop is the owner's restriction — not a fault in VibeSDR. For unrestricted
                  access, use UberSDR or OpenWebRX.
                </Text>
                {/* ★★ HIGH DETAIL MAPS — installed (size, Remove?) or not (approx 250 MB, Download now?),
                    exactly as Stuart worded it (2026-09-27). The coarse maps built into the app do the
                    job for HFDL / ADS-B / AIS / ACARS / spots; this is for zooming right in. */}
                {(() => {
                  const st = detailMaps.state;
                  const line = st.kind === 'downloading'
                    ? `Downloading High Detail Maps… ${st.total > 0 ? Math.floor(100 * st.written / st.total) : 0}% (${mb(st.written)} of ${mb(st.total)})`
                    : st.kind === 'error'
                    ? `High Detail Maps download failed — ${st.message}. Tap to try again.`
                    : detailMaps.outdated
                    ? `High Detail Maps update available (${mb(DETAIL_BYTES)}) — rivers drawn as water, so ports up a river are no longer on land. Update now?`
                    : detailMaps.installed
                    ? `High Detail Maps installed, current space taken ${mb(detailMaps.bytes)} — Remove?`
                    : 'High Detail Maps not installed. These require approx 250 MB of storage space on this device and are a one time download — Download now?';
                  const onPress = () => {
                    if (st.kind === 'downloading') return;
                    if (detailMaps.outdated) {
                      appAlert('Update High Detail Maps?', `About ${mb(DETAIL_BYTES)}, once. Wi-Fi is recommended. The current maps keep working while it downloads.`,
                        [{ text: 'Not now', style: 'cancel' },
                         { text: 'Remove', style: 'destructive', onPress: () => removeDetail() },
                         { text: 'Update', onPress: () => { void downloadDetail(); } }]);
                      return;
                    }
                    if (detailMaps.installed) {
                      appAlert('Remove High Detail Maps?', `This frees ${mb(detailMaps.bytes)}. The standard maps stay, and you can download these again at any time.`,
                        [{ text: 'Keep', style: 'cancel' }, { text: 'Remove', style: 'destructive', onPress: () => removeDetail() }]);
                    } else {
                      appAlert('Download High Detail Maps?', `About ${mb(DETAIL_BYTES)}, once. Wi-Fi is recommended. The maps keep working while it downloads.`,
                        [{ text: 'Not now', style: 'cancel' }, { text: 'Download', onPress: () => { void downloadDetail(); } }]);
                    }
                  };
                  return (
                    <ChooserRow zone="footer" style={[styles.row, { borderColor: C.border, marginTop: 12, marginBottom: 6 }]} onPress={onPress}>
                      <View style={styles.rowMain}>
                        <Text style={{ fontFamily: F, fontSize: fs(10.5), color: C.section, letterSpacing: 1 }} numberOfLines={1}>MAPS ON THIS DEVICE</Text>
                        <Text style={{ fontFamily: F, fontSize: fs(13), ...meaningText(C.m, st.kind === 'error' ? C.bad : C.text), marginTop: 3, lineHeight: fs(18) }}>
                          {line}
                        </Text>
                      </View>
                    </ChooserRow>
                  );
                })()}
                {/* ★★ EXPORT LOGS, AT THE FOOT OF THE HOME SCREEN (2026-10-07). It lived only in About — the
                    LISTENING half — so NickB sent a crash report from his listener phone, not the Pixel
                    hosting the server that crashed. Small and last, so the list stays the list; a
                    ChooserRow so a TV remote can reach it like every other footer row. See ExportLogs.tsx. */}
                <ChooserRow zone="footer" accessibilityRole="button" accessibilityLabel="Export logs for a crash report"
                  style={{ alignSelf: 'center', marginTop: 10, marginBottom: 4, paddingVertical: 8, paddingHorizontal: 14,
                           borderRadius: 6, borderWidth: 0, borderColor: 'transparent' }}
                  onPress={() => { void exportLogs(); }}>
                  <Text style={{ fontFamily: F, fontSize: fs(12), color: C.keyIdle, textDecorationLine: 'underline' }}>
                    {EXPORT_LOGS_LABEL}
                  </Text>
                </ChooserRow>
              </View>
            }
          />
        )}
        </View>
      </KeyboardAvoidingView>

      {/* First-run guided tour (dismissable) */}
      {pickerTour.overlay}
      {/* ★★ V12 beta98 a directory row's GALLERY — the same panel as the landing's, no radio, no MAP keys (they need a radio) */}
      <GalleryOverlay visible={!!dirGallery} base={dirGallery?.base ?? ''} readAuth="" onClose={() => setDirGallery(null)}
        onNodesMap={null} onNavtexMap={null} onShipMap={null} onDigiMap={null} />
      <RecordingsOverlay visible={recordingsOpen} onClose={() => setRecordingsOpen(false)} />
    </SafeAreaView>
  );
}

function SectionHeader({ label, fs, F, C, collapsible, collapsed, onToggle }: {
  label: string; fs: (n: number) => number; F: string; C: any;
  collapsible?: boolean; collapsed?: boolean; onToggle?: () => void;
}) {
  // Collapsible group header: tappable, chevron, and BIGGER + CREAM text — the SDR audience
  // skews older with failing eyesight, so these navigation headers lead on legibility.
  if (collapsible) {
    return (
      <TouchableOpacity /* nav-registered: a header row — Enter on it collapses */ onPress={onToggle} activeOpacity={0.6}
        style={{ flexDirection: 'row', alignItems: 'center', paddingHorizontal: 6, paddingVertical: 11,
                 borderBottomWidth: StyleSheet.hairlineWidth, borderColor: C.border }}>
        <Text style={{ fontFamily: F, fontSize: fs(15), color: C.text, width: fs(20) }}>{collapsed ? '▸' : '▾'}</Text>
        <Text style={{ fontFamily: F, fontSize: fs(15), color: C.text, flex: 1, letterSpacing: 0.5 }} numberOfLines={2}>
          {label}
        </Text>
      </TouchableOpacity>
    );
  }
  return (
    <View style={{ paddingHorizontal: 4, paddingTop: 10, paddingBottom: 4 }}>
      <Text style={{ fontFamily: F, fontSize: fs(11), color: C.section, letterSpacing: 2 }}>{label}</Text>
    </View>
  );
}

/**
 * ★★★ THE DIRECTORY'S PALETTE, BY ROLE (Stuart, 2026-10-12: "yes colours apply everywhere including directory if
 * possible"). The same rule as the decoder boxes and menus, from `useGlassTheme()` — the glass skin's tokens in the
 * user's colours whatever the chassis, because this screen is never plated (an engraved-on-metal value would vanish
 * on its dark background):
 *   • TEXT — server and directory names, titles, the auto-connect line, inputs, meta lines, headings: the TEXT colour
 *     (`text` / `value` / `section` / `textDim`);
 *   • KEYS — every tappable legend (CONNECT, RECORDINGS, sort / filter chips, ★ ☆ ✎ ≡ › ✕, ‹ Directories, Retry,
 *     the custom-server buttons), the row and input borders, the selected chip's fill: the CONTROLS colour;
 *   • MEANINGS stay: `bad` / `warn` by the clash rule (meaningsFor — red text makes `bad` white bold, amber / neon
 *     make `warn` white); serving / online GREEN and the favourite hearts' RED are fixed;
 *   • KEPT: the "VibeSDR" title's amber and glow (the brand mark, like the app icon's), the network logos, flags and
 *     the dark backgrounds.
 * ★ theme.ts `Colors` is untouched — other screens still draw from it.
 */
function directoryPalette(pt: PopupTokens) {
  return {
    bg: Colors.bg,
    brand: Colors.amber, brandGlow: Colors.amberGlow,
    text: pt.ink.text, value: pt.gold.value, section: pt.ink.section, textDim: pt.ink.textDim,
    key: pt.gold.sel, keyIdle: pt.ink.key, keyDim: pt.gold.close, keyFill: pt.gold.fill, keyBgAct: pt.ink.keyBgAct,
    border: pt.ink.border, borderBright: pt.gold.selBorder,
    green: Colors.green, red: Colors.red,
    bad: pt.ink.m.bad, warn: pt.ink.m.warn, m: pt.ink.m,
  };
}
type DirectoryPalette = ReturnType<typeof directoryPalette>;

function snrLabel(snr: number): string {
  if (snr >= 30) return '▲ Excellent conditions';
  if (snr >= 20) return '▲ Good conditions';
  if (snr >= 6)  return '△ Fair conditions';
  return '▽ Poor conditions';
}
/** A 4-step conditions scale — a MEANING: green and lime fixed, the fair step `warn`, the poor step `bad`. */
function snrColor(snr: number, C: DirectoryPalette): string {
  if (snr >= 30) return C.green;
  if (snr >= 20) return '#88cc44';
  if (snr >= 6)  return C.warn;
  return C.bad;
}

const styles = StyleSheet.create({
  // A subtitle, not a callout: no border and no fill, so it sits quietly under the title
  // and never competes with the server list for attention.
  kbHint: { fontSize: 10, letterSpacing: 0.5, opacity: 0.85,
            paddingHorizontal: 12, paddingTop: 4, paddingBottom: 2 },
  safe:          { flex: 1 },
  // ★ V12 two servers: the "still playing" banner — the directory's own card look (dark, bordered in the KEYS colour).
  dualBanner:    { marginHorizontal: 12, marginTop: 8, marginBottom: 4, paddingHorizontal: 12, paddingVertical: 10,
                   borderRadius: 10, borderWidth: 1, backgroundColor: 'rgba(20,14,4,0.92)' },
  flex:          { flex: 1 },
  header:        { flexDirection: 'row', alignItems: 'center', padding: 16, paddingBottom: 8, borderBottomWidth: 1 },
  headerLeft:    { flex: 1, flexDirection: 'row', alignItems: 'baseline', gap: 8 },
  defaultBanner: { flexDirection: 'row', alignItems: 'center', backgroundColor: 'rgba(255,160,0,0.10)', borderBottomWidth: 1, paddingHorizontal: 12, paddingVertical: 8, gap: 8 },
  customRow:     { flexDirection: 'row', gap: 8, padding: 12, paddingBottom: 8 },
  urlInput:      { flex: 1, height: 44, backgroundColor: 'rgba(20,10,0,0.75)', borderWidth: 1, borderRadius: 6, paddingHorizontal: 12 },
  connectBtn:    { height: 44, backgroundColor: 'rgba(20,10,0,0.75)', borderWidth: 1, borderRadius: 6, paddingHorizontal: 12, justifyContent: 'center' },
  filterRow:     { flexDirection: 'row', gap: 8, paddingHorizontal: 12, marginBottom: 8, alignItems: 'center' },
  filterInput:   { height: 40, backgroundColor: 'rgba(10,8,4,0.60)', borderWidth: 1, borderRadius: 6, paddingHorizontal: 12 },
  sortBtn:       { height: 40, borderWidth: 1, borderRadius: 6, paddingHorizontal: 10, justifyContent: 'center', backgroundColor: 'rgba(10,8,4,0.60)' },
  row:           { flexDirection: 'row', alignItems: 'flex-start', paddingVertical: 10, paddingHorizontal: 12, backgroundColor: 'rgba(20,10,0,0.55)', borderWidth: 1, borderRadius: 6 },
  rowMain:       { flex: 1 },
  tcpBackdrop:   { flex: 1, backgroundColor: 'rgba(0,0,0,0.65)', justifyContent: 'center', padding: 22 },
  tcpCard:       { backgroundColor: 'rgba(16,10,2,0.98)', borderWidth: 1, borderRadius: 12, padding: 18 },
  tcpInput:      { height: 44, backgroundColor: 'rgba(8,6,2,0.7)', borderWidth: 1, borderRadius: 6, paddingHorizontal: 12, marginBottom: 8 },
  tcpBtn:        { borderRadius: 8, paddingHorizontal: 16, paddingVertical: 10 },
  tcpBtnAlt:     { borderRadius: 8, paddingHorizontal: 14, paddingVertical: 10, borderWidth: 1, borderColor: 'rgba(255,184,77,0.45)' },
  rowRight:      { alignItems: 'center', gap: 6, flexDirection: 'row', marginLeft: 8 },
  nameRow:       { flexDirection: 'row', alignItems: 'center', gap: 6 },
  typeLogo:      { width: 20, height: 20 },
  logoChip:      { backgroundColor: 'rgba(235,235,235,0.92)', borderRadius: 5, padding: 2 },
  backRow:       { flexDirection: 'row', alignItems: 'center', justifyContent: 'space-between', paddingHorizontal: 14, paddingVertical: 10, borderBottomWidth: 1 },
  metaRow:       { flexDirection: 'row', flexWrap: 'wrap', marginTop: 2 },
  centred:       { flex: 1, alignItems: 'center', justifyContent: 'center', gap: 12, padding: 20 },
});
