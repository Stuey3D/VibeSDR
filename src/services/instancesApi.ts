import type { LanOffer } from '../utils/lanDirect';
import { NativeModules, PermissionsAndroid, Platform } from 'react-native';
import type { VibeRadio } from './vibeserverRadios';
import { cleanText } from '../utils/safeText';
import { safeUrl, HTTP_SCHEMES } from '../utils/safeUrl';

export interface SDRInstance {
  uuid:          string | null;  // collector `id` (UUIDv4) — used for vibesdr:// deep links
  name:          string;
  url:           string;
  location:      string;
  callsign:      string;
  users:         number;
  maxUsers:      number;
  online:        boolean;
  version:       string | null;
  latitude:      number | null;
  longitude:     number | null;
  countryCode:   string | null;  // ISO 3166-1 alpha-2 (directory country_code)
  distance:      number | null;   // km, populated when user location is known
  bestSnr:       number | null;   // best band-condition SNR across all bands
  serverType?:   'vibeserver' | 'ubersdr' | 'owrx' | 'kiwi' | 'web888' | 'fmdx' | 'spyserver';  // directory-tagged backend (skips re-detect)
  // SpyServer only: the protocol is host:port, not a URL. `url` carries
  // spyserver://host:port so the rest of the list plumbing (keys, favourites)
  // keeps working unchanged.
  deviceType?:   string;   // 'RTL-SDR' | 'AirspyHF+' | 'AirspyOne'
  full?:         boolean;  // every client slot taken right now
  sessionLimitMins?: number;  // 0/undefined = no limit; else the server kicks you after this
  /** ★★★ KiwiSDR only: the OWNER'S ALLOWANCE FOR THIRD-PARTY CLIENTS, straight from the
   *  kiwisdr.com directory's `ext_api` field. **0 means apps like ours are not permitted** — and
   *  the server does not refuse us at connect, it ADMITS us, streams config and audio, then closes
   *  at ~10 s with no message. That is the "connects then kicks us" bug, chased for months and
   *  solved 2026-08-03 by probing seven receivers: 4 with ext_api=0 all dropped at 9.5-10.6 s,
   *  3 with ext_api=4 all streamed happily. 120 of 847 public Kiwis are set to 0.
   *  ★ It is the owner's decision, not a fault. Their WEB PAGE is still public, so the honest
   *    offer is compatibility mode (the Kiwi UI in a WebView), never a retry.
   *  See memory/kiwi_ext_api_10s_kick.md. undefined = unknown (not from this directory). */
  extApi?: number;
  /** KiwiSDR family: the hardware AND firmware as the receiver reports it — "KiwiSDR 1 v1.902",
   *  "KiwiSDR 2 v1.902", "Web-888 v…". From the directory's `sdr_hw`, which names the product
   *  properly where `sw_version` only carries a version string. Shown as the row's sub-label. */
  hardware?: string;
  /** ★ VibeServer directory only: this receiver wants a PIN. Said by the listing so the app can
   *  ask BEFORE connecting — a stranger meeting a PIN box they cannot fill reads it as a broken
   *  server rather than one that was never for them. */
  needsPin?: boolean;
  /** ★★★ NOTHING HERE IS OPEN TO A PASSER-BY — a master PIN over the whole server, or every radio
   *  carrying its own. To somebody scrolling a list those are the same fact, so the row shows one
   *  padlock for both (Stuart, 2026-09-24). A server with ONE open radio is NOT this: there is
   *  something for anybody, and hiding it behind a padlock would lose it among the private ones. */
  allLocked?: boolean;
  /** ★★★ THE RADIOS BEHIND A FRONT DOOR, CARRIED FROM THE LISTING ITSELF.
   *
   *  The VibeServer directory has always published these — `directories.ts` parsed them, used the
   *  count to write "4 radios" on the row, and then threw the array away. So the app went back to
   *  the door over the network to re-fetch a list it was already holding, and that second trip is
   *  the step no other backend has: it is where a watch-driven connect needed several attempts,
   *  because it needs the phone awake a second time.
   *  ★★ Keeping them means a radio can be chosen straight from the directory and connected at its
   *     own /r/<id> address, with the door never opened. See radioOccupancy/radioLimits for how
   *     they are described, and browseForWatch for how they reach Buddy.
   *  ★ Optional and possibly EMPTY on an older publisher that sends no ids — absent must fall back
   *    to the door, never delete the server. */
  radios?: VibeRadio[];
  /** ★★★ V12 SAME NETWORK → GO DIRECT: this VibeServer's LAN address(es) + the proof to check them by. The directory
   *  sends it ONLY when this phone is on the server's own network (directory/src/index.js lanColumnsFor); the
   *  picker proves it (src/utils/lanDirect.ts) and connects there instead of through the tunnel. Absent = tunnel. */
  lan?: LanOffer;
  /** ★★ V12 beta98 the owner's "Landing screen and VibeSDR.net directory" (vibe_landing_viewers.h): the server's AIR & SEA
   *  MAP / GALLERY may be opened straight from this row, no radio taken. True only when the server said so (and there is
   *  something to show); absent on an older server. See utils/landingLinks.ts directoryLinksOf. */
  dirMaps?: boolean;
  dirGallery?: boolean;
}

const BASE_URL = 'https://instances.ubersdr.org/api/instances?conditions=true';

// Minimum recommended version — instances older than this show a warning.
export const MIN_RECOMMENDED_VERSION = '0.1.51';

/** Semver-style comparison: returns true if `ver` is older than `min`. */
export function isVersionOld(ver: string | null): boolean {
  if (!ver) return false;
  const parse = (v: string) => v.split('.').map(n => parseInt(n, 10) || 0);
  const a = parse(ver);
  const b = parse(MIN_RECOMMENDED_VERSION);
  for (let i = 0; i < Math.max(a.length, b.length); i++) {
    const diff = (a[i] ?? 0) - (b[i] ?? 0);
    if (diff < 0) return true;
    if (diff > 0) return false;
  }
  return false; // equal
}

/** Normalised key for matching a connected URL back to a directory entry:
 *  host[:port] only, so http/https, a trailing slash or a ws:// rewrite all agree. */
export function serverKey(url: string): string {
  return url.replace(/^\w+:\/\//, '').replace(/\/+$/, '').toLowerCase();
}

/**
 * The owner's per-listener limit for a server we are ALREADY connected to, in
 * minutes — or undefined if the directory doesn't list one.
 *
 * ★★ Looked up from the URL rather than threaded through navigation on purpose.
 * The limit used to travel as a route param and reached the receiver on ONE of
 * seven `navigate('SDR')` paths: connect from a favourite, the default server on
 * launch, a deep link, a custom URL or the watch's Reopen and it was silently
 * dropped, so we sat past the owner's limit and were cut off with no warning.
 * A new call site would have re-broken it. The receiver knows its own URL, so it
 * can just ask. Cache-only — never blocks a connect on a network round trip.
 */
export function sessionLimitForUrl(url: string): number | undefined {
  if (!_cache || !url) return undefined;
  const k = serverKey(url);
  return _cache.find(i => i.url && serverKey(i.url) === k)?.sessionLimitMins;
}

// Module-level cache
let _cache:     SDRInstance[] | null = null;
let _cacheTime  = 0;
function haversineKm(aLat: number, aLon: number, bLat: number, bLon: number): number {
  const R = 6371, d = Math.PI / 180;
  const dLat = (bLat - aLat) * d, dLon = (bLon - aLon) * d;
  const h = Math.sin(dLat / 2) ** 2 + Math.cos(aLat * d) * Math.cos(bLat * d) * Math.sin(dLon / 2) ** 2;
  return 2 * R * Math.asin(Math.sqrt(h));
}

let _cacheLat:  number | null = null;
let _cacheLon:  number | null = null;
const CACHE_TTL_MS = 60_000;

export async function getUserLocation(): Promise<{ lat: number; lon: number } | null> {
  // navigator.geolocation does NOT exist in React Native — the old code
  // always resolved null, never prompted, and the directory fell back to
  // IP geolocation (wildly wrong on cellular). Native one-shot instead:
  // iOS prompts via CoreLocation; Android needs the runtime permission.
  try {
    if (Platform.OS === 'android') {
      const granted = await PermissionsAndroid.request(
        PermissionsAndroid.PERMISSIONS.ACCESS_COARSE_LOCATION,
        {
          // ★ Also the MOVING VibeServer's source (vibeServer.ts resolveMovingLocation), so the reason says so.
          title: 'Approximate location',
          message: 'VibeSDR uses your approximate location to sort the server list by distance and to align the map for local SDR decodes; that stays on this device. '
            + "If you serve with \u201cUpdate this server's location as I move about\u201d turned on, or press \u201cUse this phone\u2019s location\u201d for the server's home, it is also used to find the nearest large village, town or city, and only that place is published \u2014 never where you actually are.",
          buttonPositive: 'OK',
        },
      );
      if (granted !== PermissionsAndroid.RESULTS.GRANTED) return null;
    }
    const mod = NativeModules.VibePowerModule as
      | { getLocation?: () => Promise<{ lat: number; lon: number } | null> }
      | undefined;
    const res = await mod?.getLocation?.();
    // Coarsen to ~1 km (2 dp) before it leaves this function — the app only
    // needs rough distance to sort servers, never a precise fix. Nothing
    // transmits it (2026-09-15: no directory is told the position any more);
    // the rounding keeps what we HOLD coarse, matching the App Store privacy
    // declaration + Android's COARSE_LOCATION request.
    return res && typeof res.lat === 'number' && typeof res.lon === 'number'
      ? { lat: Math.round(res.lat * 100) / 100, lon: Math.round(res.lon * 100) / 100 } : null;
  } catch {
    return null;
  }
}

export async function fetchInstances(
  userLat?: number | null,
  userLon?: number | null,
): Promise<SDRInstance[]> {
  const lat = userLat ?? null;
  const lon = userLon ?? null;

  // Reuse cache if location unchanged and within TTL
  const sameLocation = lat === _cacheLat && lon === _cacheLon;
  if (_cache && Date.now() - _cacheTime < CACHE_TTL_MS && sameLocation) return _cache;

  // ★★ THE LISTENER'S POSITION NEVER LEAVES THE DEVICE. Until 2026-09-15 this appended
  //    `&lat=&lon=` so the directory could return a distance column — the ONE directory of six
  //    that was ever told where the listener is, and the privacy page had to carry a special
  //    case for it. The listing carries every server's latitude/longitude, so the distance is a
  //    haversine here, as it already is for VibeServer, Kiwi, Receiverbook, FMDX and SpyServer.
  //    The position still keys the cache: a fresh position wants fresh distances.
  const resp = await fetch(BASE_URL, { signal: AbortSignal.timeout(10000) });
  if (!resp.ok) throw new Error(`HTTP ${resp.status}`);
  const data = await resp.json();
  const items: any[] = Array.isArray(data?.instances) ? data.instances : [];

  /* ★★★ EVERY FIELD IS SOMEONE ELSE'S TYPING (security, 2026-10-03). The directory lists whatever each
   *  instance reports: a name that is a number threw in `.trim()` downstream, and a URL is fetched, opened
   *  in a WebView page and handed to a socket. Names are cleaned; a URL that is not a plain http(s)
   *  address drops the row (the old code kept it and failed later, somewhere less obvious). */
  const result = items.filter((item: any) => item && typeof item === 'object').map((item: any): SDRInstance => {
    let publicUrl: string = typeof item.public_url === 'string' ? item.public_url : '';
    if (!publicUrl && typeof item.host === 'string' && item.host) {
      const tls    = item.tls === true;
      const port   = Number.isInteger(item.port) ? item.port : (tls ? 443 : 80);
      const scheme = tls ? 'https' : 'http';
      publicUrl    = port === (tls ? 443 : 80)
        ? `${scheme}://${item.host}`
        : `${scheme}://${item.host}:${port}`;
    }
    publicUrl = safeUrl(publicUrl, HTTP_SCHEMES);

    // Best SNR across all reported band conditions
    let bestSnr: number | null = null;
    const bc = item.band_conditions;
    if (bc && typeof bc === 'object') {
      for (const v of Object.values(bc)) {
        if (typeof v === 'number' && (bestSnr === null || v > bestSnr)) bestSnr = v;
      }
    }

    return {
      uuid:      typeof item.id === 'string' && item.id ? item.id.slice(0, 64) : null,
      name:      cleanText(item.name) || cleanText(item.callsign, 32) || cleanText(item.host) || 'Unknown',
      url:       publicUrl,
      location:  cleanText(item.location, 80),
      callsign:  cleanText(item.callsign, 32),
      users:     typeof item.available_clients === 'number' ? item.available_clients : 0,
      maxUsers:  typeof item.max_clients === 'number' ? item.max_clients : 0,
      online:    typeof item.is_online === 'boolean' ? item.is_online : true,
      version:   typeof item.version === 'string' ? cleanText(item.version, 32) : null,
      latitude:  typeof item.latitude === 'number' ? item.latitude : null,
      longitude: typeof item.longitude === 'number' ? item.longitude : null,
      countryCode: typeof item.country_code === 'string' && item.country_code.length === 2
        ? item.country_code : null,
      distance:  (lat != null && lon != null
                  && typeof item.latitude === 'number' && typeof item.longitude === 'number')
        ? haversineKm(lat, lon, item.latitude, item.longitude) : null,
      bestSnr,
      // ★ The owner's per-listener time limit, in SECONDS from the directory.
      //   Every UberSDR entry carries it (seen: 3600–43200) and we ignored it
      //   entirely until 2026-07-29 — so we sat past the limit and were kicked
      //   without warning, on someone else's receiver. Round DOWN: a limit we
      //   over-state would have us still showing time when the server cuts us.
      sessionLimitMins: typeof item.max_session_time === 'number' && item.max_session_time > 0
        ? Math.max(1, Math.floor(item.max_session_time / 60))
        : undefined,
    };
  }).filter((i) => !!i.url);

  _cache     = result;
  _cacheTime = Date.now();
  _cacheLat  = lat;
  _cacheLon  = lon;
  return result;
}
