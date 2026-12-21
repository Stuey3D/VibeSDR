// Shared SDR types used across clients and UI
import { otherServersOf, type OtherServer } from '../utils/otherServers';
import { parseDecoderInput, type DecoderInputCaps } from './decoderInput';   // ★★★ b101-iq-decoders2
import { satCapFrom } from './satellites';   // ★ V12 satellites (doppler / dopplerWhy)
import { parseTextModes, type TextMode } from './textModes';   // ★ V12 MFSK / OLIVIA / THOR
import { parseServerUrl, withScheme, toHttpUrl, buildServerUrl, type ParseOpts } from '../utils/serverUrl';
import { STEP_833, STEP_FM_ODD, isAirbandCom } from '../utils/airband';
import { cleanText } from '../utils/safeText';
import { cleanLines } from '../utils/cleanLines';
import { safeUrl, HTTP_SCHEMES } from '../utils/safeUrl';
import { parseAdsbCapability, type AdsbCap } from './adsbTypes';
import { parseIsmCapability, type IsmCap } from './ism';
import { parseTunable } from '../utils/tuneWindow';
import { parseSpotModes, parseSpotsBandCap, type SpotsBandCap } from './spotsBand';
import { parseNdbCapability } from './ndb';
import { parsePagingModes, type PagingMode } from './paging';   // ★ V12 PAGING (Android local hardware only)
import { parseAisCapability, parseAprsCapability, type AisCap } from './trackBasics';   // ★★ 12-13 not tracks.ts: that is the map's (trackBasics.ts)
import { parsePacketCaps, type PacketCaps } from './packet';   // ★ V12 9600 / FX.25 / IL2P
import { parseAvBands, type AvBand } from './aviation';   // ★ V12 aviation   // ★ V12 AIS / APRS
import { parseSondeBands, type SondeBand } from './sondes';   // ★ V12 radiosondes
import { AM_SYNC_LABEL } from './amSync.ts';
const { sam: _samLabel, ...AM_SYNC_LABEL_NO_SAM } = AM_SYNC_LABEL;   // 'sam' keeps its own entry below
// 'wfm' = broadcast FM (V4 local hardware only); not in MODES (HF default list).
// ★ V12 'drm' = Digital Radio Mondiale, a VibeServer demodulator offered only where its vibeserver.json `modes` lists it
//   (docs/v12/DRM.md); not in MODES. The server receives it whole per listener; the client draws the DRM box.
export type SDRMode = 'usb' | 'lsb' | 'am' | 'sam' | 'fm' | 'nfm' | 'cwu' | 'cwl' | 'wfm' | 'drm'
                    | 'sau' | 'sal' | 'ecssu' | 'ecssl' | 'amst' | 'dsb'   // ★ V12 synchronous AM (amSync.ts)
                    | 'freedv'    // ★ V12 FreeDV digital voice (freedv.ts) — VibeServer only, where its `modes` lists it
                    | 'm17'       // ★ V12 M17 digital voice (m17.ts) — VibeServer only, where its `modes` lists it
                    | 'dvsig';    // ★ V12 DV ID: DMR / D-STAR / YSF / NXDN / dPMR signalling, never voice (dvsig.ts) — likewise
export type Mode = SDRMode; // alias

export const MODES: SDRMode[] = ['usb', 'lsb', 'am', 'sam', 'fm', 'nfm', 'cwu', 'cwl'];
export const MODE_LABELS: Record<SDRMode, string> = {
  usb: 'USB', lsb: 'LSB', am: 'AM', sam: 'SAM',
  fm: 'FM', nfm: 'NFM', cwu: 'CWU', cwl: 'CWL', wfm: 'WFM', drm: 'DRM', freedv: 'FreeDV', m17: 'M17', dvsig: 'DV ID',
  ...AM_SYNC_LABEL_NO_SAM,   // ★ V12 synchronous AM (amSync.ts)
};

// ★ 5 kHz is the shortwave BROADCAST raster (the 49 m to 16 m bands channel on it) — a DL8LDN
//   request, 2026-09-14. 9 kHz stays for MW/LW.
export const STEPS = [10, 100, 500, 1000, 5000, 9000, 10000];
// VHF/UHF tuning steps — 10 kHz is uselessly small for broadcast FM (100 kHz),
// NFM repeaters (12.5/25 kHz) and air/marine. Used above 30 MHz (e.g. OWRX VHF
// profiles). 12.5k/25k shown as "12.5k"/"25k" by formatStep.
// ★ 6.25 kHz is the narrowband digital-voice raster — dPMR and NXDN both channel
//   on it, and so does the 12.5 kHz offset grid. Without it those channels can
//   only be reached by typing the frequency, which is what a user reported on
//   GitHub. It sits between 5k and 12.5k so the ladder stays ascending.
// ★★ 100 Hz and 500 Hz added 2026-07-30. 1 kHz was the floor above 30 MHz, which made some
//    airband channels UNREACHABLE by the controls at all — an airband VOLMET at 128.5928 MHz was
//    the case that surfaced it: the grid snaps to whole kHz and steps straight over it. Typeable on
//    the phone, but on the WATCH there is no keypad on that path, so the channel simply did not
//    exist. Exactly the argument that added 6.25 kHz above, one order of magnitude finer.
//    ★ It is only an option — nobody has to cross VHF in 100 Hz steps, they just gain the ability
//      to land on a channel that is not on a kHz boundary.
export const STEPS_VHF = [100, 500, 1000, 5000, 6250, 12500, 25000, 50000, 100000];
/* ★★ THE AIRBAND LADDER GAINS 8.33 kHz (NickB, 2026-09-29) — and ONLY the COM band does. 8.33 kHz
 *    is the European aviation channel raster (25 kHz / 3); anywhere else it lands on nothing, and a
 *    rung that is meaningless outside one band is a control that works in one scenario only
 *    (AGENTS.md). It is carried as the integer sentinel STEP_833 (8333) and every step calculation
 *    that moves a frequency goes through src/utils/airband.ts, which uses the exact 25000/3 — so
 *    stepping lands on 118.00833 / 118.01667 / 118.025 with no drift. 5 kHz was already a rung. */
export const STEPS_AIRBAND = [100, 500, 1000, 5000, 6250, STEP_833, 12500, 25000, 50000, 100000];
/** ★ `region` = the RECEIVER's ITU region (0 = unknown). In Region 2's FM band the ladder gains the 200 kHz
 *  odd-tenths step (STEP_FM_ODD, utils/airband.ts) — the Americas' channel grid. */
export function stepsForFreq(hz: number, region = 0): number[] {
  if (isAirbandCom(hz)) return STEPS_AIRBAND;
  if (region === 2 && hz >= 87_500_000 && hz <= 108_000_000) return STEPS_VHF_FM_R2;
  return hz >= 30_000_000 ? STEPS_VHF : STEPS;
}
const STEPS_VHF_FM_R2 = [...STEPS_VHF, STEP_FM_ODD];
export const STEP_LABELS: Record<number, string> = {
  10: '10Hz', 100: '100Hz', 500: '500Hz',
  1000: '1kHz', 5000: '5kHz', 9000: '9kHz', 10000: '10kHz', [STEP_833]: '8.33kHz',
};

export const MIN_HZ = 10_000;
export const MAX_HZ = 30_000_000;

export const MIN_FREQ_HZ = MIN_HZ;
export const MAX_FREQ_HZ = MAX_HZ;
export const STEPS_HZ    = STEPS;
export interface ConnectionResult {
  allowed: boolean;
  passwordRequired: boolean;
  reason?: string;
}
export async function checkConnection(_url: string, _password?: string): Promise<ConnectionResult> {
  // UberSDRClient handles the real /connection POST with a proper UUID session ID.
  // A pre-flight probe here causes 400s (server rejects non-UUID session IDs).
  // Optimistically allow — UberSDRClient will surface auth errors on connect.
  return { allowed: true, passwordRequired: false };
}

export type ServerType = 'ubersdr' | 'kiwi' | 'web888' | 'owrx';

/** The backends reached over HTTP(S) — the ones whose scheme matters. rtl_tcp / SpyServer are raw TCP. */
export function isHttpBackend(t: string | null | undefined): boolean {
  return t === 'ubersdr' || t === 'owrx' || t === 'kiwi' || t === 'web888' || t === 'fmdx' || t === 'vibeserver';
}

/** ★★★ WEB-888 SPEAKS KIWI, BUT NOT AT THE SAME URL — and that one difference is the whole
 *  reason a Web-888 could not be connected to at all, on either the KiwiSDR or the OpenWebRX
 *  setting, until 2026-08-03.
 *
 *  A Web-888 (and anything else built on RaspSDR/server, e.g. the RX-888 boxes) runs a FORK of
 *  the KiwiSDR server taken before jks-prv moved to the mongoose 7 API. Upstream Kiwi now needs
 *  a `ws/` marker on the URL so its web server can tell a WebSocket upgrade from a plain GET —
 *  its own source says so (Beagle_SDR_GPS/rx/rx_server.cpp):
 *
 *      // The new mongoose API requires something in the URL to distinguish web socket
 *      // connections from normal HTTP transfers. … We prefix web socket URLs with "ws/".
 *      if ((n=sscanf(uri_ts, "ws/%8m[^/]/%lld/%256m[^\?]", …)) == 3) isWebSocket = true;
 *
 *  The fork never gained that branch. RaspSDR/server/rx/rx_server.cpp accepts ONLY:
 *
 *      kiwi/<ts>/<stream>      no_wf/<ts>/<stream>      <ts>/<stream>   (kiwirecorder)
 *      else printf("bad URI_TS format\n"); return NULL;      // ← line 280, and our fate
 *
 *  So `/ws/kiwi/<ts>/SND` hit that else, the server returned NULL, and the socket was closed
 *  with code 1006 and ZERO bytes sent. VERIFIED against a live Web-888 (sw_version
 *  Web888_v2026.609) on 2026-08-03: `/ws/kiwi/…` closes instantly; `/kiwi/…` completes the
 *  handshake and streams both audio and waterfall.
 *
 *  ★★ AND THE ERROR MESSAGE BLAMED THE OWNER. A reasonless close is what a Kiwi that only
 *  allows its own web page looks like, so onSocketDrop told the user this receiver "blocks apps
 *  like VibeSDR" — about their OWN radio, sitting on their own desk. A wrong diagnosis is worse
 *  than none: it sends someone to argue with a restriction that does not exist.
 *
 *  ★ 'openwebrx' IS NOT THE ANSWER EITHER, however much the lineage suggests it. Kiwi's *web UI*
 *  was forked from OpenWebRX years ago — that is why our own client string is
 *  `SERVER DE CLIENT openwebrx.js` and why the landing page still says "openwebrx". The modern
 *  OpenWebRX+ WIRE protocol shares nothing with it: one socket at `/ws/`, JSON control plane.
 *  OwrxAdapter cannot talk to a Web-888 and never could.
 */
export function isKiwiProtocol(t?: string | null): boolean {
  return t === 'kiwi' || t === 'web888';
}

/** How each Kiwi-protocol dialect names itself to the user. Keep these in step with
 *  PROTO_LABEL in InstancePickerScreen — a Web-888 owner told "KiwiSDR closed the
 *  connection" has to guess that the app means their radio. */
export function kiwiFamilyLabel(t?: string | null): string {
  return t === 'web888' ? 'Web-888' : 'KiwiSDR';
}

/** Everything the "Custom server" box can reach. The HTTP kinds are what
 *  detectServerType() can sniff; the raw-TCP kinds (rtl_tcp, SpyServer) speak no
 *  HTTP at all, so they can only be reached by an explicit choice or a port
 *  convention — see probeServer(). */
export type BackendType = ServerType | 'fmdx' | 'vibeserver' | 'rtltcp' | 'spyserver';

/** Default port per backend, used to guess a bare host and to prefill the form. */
export const DEFAULT_PORT: Record<BackendType, number> = {
  ubersdr: 8073, kiwi: 8073, web888: 8073, owrx: 8073, fmdx: 8080,
  vibeserver: 48000, rtltcp: 1234, spyserver: 5555,
};

/* ★★★ GitHub #52 — A SERVER WITH ITS OWN CERTIFICATE. When an https probe fails, the app asks whether it was the
 *  certificate and, if it is one the person may trust, puts the question to them (services/tlsTrust.ts). That module
 *  is React Native; this file is also bundled into the WEB client (web/client imports stepsForFreq), where the browser
 *  owns certificates — so the check is HANDED IN by tlsTrust at load (setTlsGate), never imported here. Unset (web,
 *  tests) = no check, exactly as before. */
export type TlsGateOutcome = 'trusted' | 'declined' | 'refused' | 'none';
let tlsGate: ((url: string) => Promise<TlsGateOutcome>) | null = null;
export function setTlsGate(fn: ((url: string) => Promise<TlsGateOutcome>) | null): void { tlsGate = fn; }

/** ★ Thrown when a server presented a certificate the person then declined (or one that must be refused). The prompt
 *  has already explained it — a caller catching this shows nothing more. "Nothing answered" would be wrong:
 *  something answered, with a certificate. */
export class TlsNotTrusted extends Error {
  constructor(public readonly url: string, public readonly outcome: 'declined' | 'refused') {
    super(outcome === 'declined' ? `certificate not trusted for ${url}` : `certificate refused for ${url}`);
    this.name = 'TlsNotTrusted';
  }
}

/** ★ detectServerType, plus GitHub #52: an https address that did not answer is asked about its certificate; trusted
 *  now → detected again; declined / refused → TlsNotTrusted. Only for paths the PERSON started (the picker), never a
 *  background refresh. */
export async function detectWithTls(url: string, known?: string | null): Promise<BackendType | null> {
  const t = await detectServerType(url, known);
  if (t || !tlsGate || !/^https:\/\//i.test(toHttpUrl(url))) return t;
  const outcome = await tlsGate(toHttpUrl(url)).catch((): TlsGateOutcome => 'none');
  if (outcome === 'trusted') return detectServerType(url, known);
  if (outcome === 'declined' || outcome === 'refused') throw new TlsNotTrusted(url, outcome);
  return null;
}

/** Probe a manually-entered host to pick the backend (v3). Fetches the landing
 *  page and sniffs markers. Returns null when the host can't be reached (the
 *  caller keeps any previously-known type rather than guessing). */
/** @param known what this server was last seen to be, when the caller has a stored answer. A
 *  KiwiSDR-family receiver is never asked for VibeServer's files — see the note below. */
export async function detectServerType(url: string, known?: string | null): Promise<BackendType | null> {
  const base = toHttpUrl(url);   // ★ scheme + port as given — utils/serverUrl.ts
  // Manual AbortController + setTimeout — AbortSignal.timeout() isn't reliably
  // available in Android's Hermes runtime and throws before the fetch even runs,
  // which used to make detection fail → default to ubersdr → 404 on OWRX servers.
  //
  // ★★★ ONE BUDGET PER REQUEST, NOT ONE FOR THE WHOLE FUNCTION. A single shared controller meant
  // the VibeServer identity probe could spend the ENTIRE 5 s and then abort the landing-page fetch
  // — the one that actually identifies the server — before it had sent a byte. Detection then
  // returned null: "nothing there", for a receiver answering in half a second.
  //
  // ★★ And it is not hypothetical. Measured 2026-08-03: a KiwiSDR does not 404 an unknown path,
  // it simply NEVER ANSWERS. `GET /vibeserver.json` against kiwisdr.areg.org.au:8073 and
  // sdr.ironstonerange.com:8073 hangs open indefinitely, while `GET /` on both returns in ~0.6 s.
  // So the shared timer made the sniff unreachable on the whole KiwiSDR family — including
  // Web-888, whose auto-detection this fix is what makes reliable.
  const withTimeout = async (u: string): Promise<Response> => {
    const ctrl = new AbortController();
    const timer = setTimeout(() => ctrl.abort(), 5000);
    try { return await fetch(u, { signal: ctrl.signal }); }
    finally { clearTimeout(timer); }
  };
  try {
    // ★★ ASK, DON'T SNIFF — VibeServer is the one protocol we own both ends of,
    // so it identifies itself instead of being guessed at from page prose.
    //
    // The sniff below cannot see a VibeServer whose host turned the web client
    // off (--no-web / webServer:false): `GET /` then returns a page saying only
    // "VibeSDR", the CLIENT's name, and matching "vibesdr" is exactly what
    // mis-typed genuine UberSDR servers in v8.0.0 — so it fell through to the
    // ubersdr default every single time. /vibeserver.json is served regardless
    // of that toggle.
    /* ★★★ DO NOT ASK A KNOWN KiwiSDR FOR OUR OWN FILES (2026-09-22, urgent). John Seamons wrote
     *  with his proxy's access log showing VibeSDR requesting /vibeserver.json from kiwisdr.com
     *  proxy hosts: "None of these files exist on the Kiwi. You should be getting 404s on all of
     *  them." We re-detect on every connect — deliberately, so a stored type can self-heal — but a
     *  receiver we already know to be a Kiwi has nothing to heal, and the probe is then noise in
     *  somebody else's log with our name on it.
     *  ★★ Worse there than anywhere: a Kiwi does not 404 an unknown path, it NEVER ANSWERS (see
     *     the timeout note above), so each probe also holds a connection open for 5 s.
     *  ★ Only skipped when the caller KNOWS. An unknown or absent type still asks, which is the
     *    case that needs the answer. */
    const knownKiwi = known === 'kiwi' || known === 'web888';
    try {
      if (knownKiwi) throw new Error('known KiwiSDR — not asking it for VibeServer files');
      const idr = await withTimeout(base + '/vibeserver.json');
      if (idr.ok) {
        const id = await idr.json();
        if (id && id.server === 'vibeserver') return 'vibeserver';
      }
    } catch { /* not a VibeServer, or older than this endpoint — fall through */ }

    const r = await withTimeout(base + '/');
    const body = (await r.text()).toLowerCase();
    // ORDER MATTERS, and every rule here exists because a later backend's page
    // contains an earlier one's marker:
    //
    // VibeServer FIRST. It serves our own web client, whose bundle mentions
    // "ubersdr" (the shim speaks the UberSDR protocol, so the client code names
    // it) — checked in the old order, a VibeServer detected as plain UberSDR.
    //
    // Then UberSDR, positively: it can enable a KiwiSDR-emulation feature, so its
    // page carries Kiwi markers and would otherwise mis-detect as Kiwi.
    //
    // Then Kiwi, whose web UI is built ON OpenWebRX and so also contains
    // "openwebrx" — it must beat OWRX.
    //
    // MATCH "vibeserver" ONLY — NEVER "vibesdr" (v8.0.0 regression, fixed 8.0.1).
    // "vibesdr" is the CLIENT's name, not the server's: UberSDR instances carry
    // vibesdr:// deep-link banners, so that alternative matched genuine UberSDR
    // pages, and because this rule runs first they were typed as VibeServer — and
    // the picker then WROTE that back over the saved favourite. "vibeserver" is
    // safe: it appears in our served page (VIBESERVER, /vibeserver/auth) and has
    // no reason to appear on anyone else's.
    if (body.includes('vibeserver')) return 'vibeserver';
    if (body.includes('ubersdr')) return 'ubersdr';
    // Web-888 / RaspSDR BEFORE Kiwi, for the same reason UberSDR goes before Kiwi above: it IS a
    // Kiwi fork, so its page carries every Kiwi marker (`kiwi_util`, `data-type=kiwi`, and
    // "openwebrx" too) and matched as plain 'kiwi' — which then used the upstream `ws/` URL and
    // could not connect at all. See isKiwiProtocol() for why the URL differs.
    // ★ Match the BRANDING, which is the only thing that separates the fork from its parent: the
    //   firmware serves its own logo (`gfx/web-888.51x60.png`) and links rx-888.com. Verified on a
    //   live Web-888, 2026-08-03. `raspsdr` covers the upstream project's own builds.
    // ★★ These are hyphen-optional on purpose — the product is written "Web-888" and "web888"
    //    (its own sw_version is `Web888_v2026.609`) about equally often.
    if (/web-?888|rx-?888|raspsdr/.test(body)) return 'web888';
    if (/kiwisdr|kiwi sdr|\/kiwi\/|kiwi_util|owrx_ws_open/.test(body)) return 'kiwi';
    if (body.includes('openwebrx')) return 'owrx';
    if (/fm-dx|fmdx/.test(body)) return 'fmdx';
    return 'ubersdr';            // reachable but unidentifiable → assume ubersdr
  } catch {
    return null;                // couldn't reach — caller keeps any known type
  }
}

/**
 * Work out what's listening at host:port, for the Custom-server box.
 *
 * Two families, and they need different treatment:
 *
 *  - HTTP backends (UberSDR, Kiwi, OWRX, FM-DX, VibeServer) serve a landing page,
 *    so detectServerType() can sniff them. That's the reliable path and it's tried
 *    first, over https then http.
 *  - rtl_tcp and SpyServer are RAW TCP. They serve no HTTP, so a fetch just fails
 *    and there is nothing to sniff. We cannot identify them by probing from JS —
 *    fetch() gives us no socket. So they fall back to their well-known PORTS,
 *    which is exactly the convention the old two-pill RTL-TCP/SpyServer toggle
 *    encoded by hand.
 *
 * `hint` is the user's explicit choice, if they made one — it always wins, so a
 * non-standard port is never unreachable.
 */
/** ★★★ A SERVER ADDRESS IS A URL, NOT A HOST AND A PORT.
 *
 *  The picker used to reduce whatever was typed to `{host, port}`, keeping the scheme only
 *  long enough to choose a default port and discarding the path outright. That shape cannot
 *  express either half of a perfectly ordinary receiver URL:
 *
 *      https://kiwisdr.tgcfabian.nl/OpenWebRX/      <- TLS *and* a subfolder
 *      https://teftuner.tgcfabian.nl/main/
 *
 *  Both were reported by Fabian (NL13999) on 2026-07-27: the OWRX one would not connect at
 *  all, and the FM-DX one was correctly DETECTED and then failed on the WebSocket — because
 *  the socket was rebuilt from host+port as `ws://host:port`, losing both the `wss` and the
 *  `/main/`. The adapters were innocent; they handle scheme and path correctly. Nothing ever
 *  handed them a URL.
 *
 *  ★ So parse once, keep everything, and pass the URL down. `host`/`port` remain for display,
 *  for the raw-TCP backends that genuinely have no URL, and for the VibeServer port sweep.
 */
export interface ServerAddress {
  host: string;
  port: number;
  /** Full normalised base, e.g. `https://host:8443/OpenWebRX` — no trailing slash. */
  url: string;
  /** Did the user actually name a scheme? If not we may still probe both. */
  explicitScheme: boolean;
  /** Did they name a path? A subfolder must be probed where it lives, not at the root. */
  hasPath: boolean;
}

export function parseServerAddress(raw: string, opts: ParseOpts = {}): ServerAddress | null {
  // ★★★ utils/serverUrl.ts owns the rule (GitHub #52): scheme and port kept as given, defaults
  //   only for a missing part, the scheme never inferred from the port.
  const u = parseServerUrl(raw, opts);
  if (!u) return null;
  return { host: u.host, port: u.port, url: u.url, explicitScheme: u.explicitScheme, hasPath: u.path.length > 0 };
}

/** ★★★ WHICH SCHEME DOES THIS SERVER SPEAK? (GitHub #52.) Only asked when the user did not say —
 *  an explicit http:// or https:// is returned untouched. Otherwise https is tried FIRST: a TLS
 *  port answers nothing over plain http (OWRX+ resets the connection), while a plain port fails a
 *  TLS hello at once, so the order costs a plain server one quick failure. Any HTTP answer at all
 *  (even a 404) proves the scheme. Nothing answering either way → the http guess, as before.
 *  ★ This PROBES; it never guesses from the port number. 8073 can be TLS. */
export async function resolveServerScheme(baseUrl: string, explicitScheme: boolean): Promise<string> {
  const u = parseServerUrl(baseUrl);
  if (!u || explicitScheme) return baseUrl;
  const answers = async (url: string): Promise<boolean> => {
    const ctrl = new AbortController();
    const timer = setTimeout(() => ctrl.abort(), 4000);
    try { await fetch(url + '/', { signal: ctrl.signal }); return true; }
    catch { return false; }
    finally { clearTimeout(timer); }
  };
  const tls = withScheme(u, 'https').url;
  if (await answers(tls)) return tls;
  // ★★ GitHub #52: a TLS port whose certificate the platform refused does not "answer" either — but it DID present a
  //   certificate, so it speaks https. Trusted now → https. Declined → TlsNotTrusted (the prompt said why).
  if (tlsGate) {
    const outcome = await tlsGate(tls).catch((): TlsGateOutcome => 'none');
    if (outcome === 'trusted') return tls;
    if (outcome === 'declined' || outcome === 'refused') throw new TlsNotTrusted(tls, outcome);
  }
  return u.url;
}

/** ★★ Occupancy of a VibeServer, from its identity endpoint.
 *  A VibeServer serves ONE listener at a time, so a public one that is busy has to say so
 *  BEFORE someone taps it — otherwise a busy server is indistinguishable from a broken one,
 *  and the user's conclusion is that our software does not work (Stuart, 2026-07-27). */
export interface ServerOccupancy {
  busy: boolean;
  /** ★★★ beta96 (Stuart 11-27, Almere) the listener's ONLY MODE as the radio says it before any socket ('' none) — absent on
   *  an older server. A map mode means the app goes straight to the map (src/utils/mapExit.ts). */
  onlyMode?: string;
  /** ★★★ The server KNOWS another program on that machine has the radio (inUseElsewhere). Absent on
   *  an older server and whenever it cannot prove it — read that as unknown, never as free. */
  inUseElsewhere?: boolean;
  /**
   * ★★★ HOW MANY MAY LISTEN AT ONCE — and on a single-radio server that is also the only thing a
   *  client can read to tell a SHARED DIAL from a private one before it connects. More than one
   *  listener on one receiver means they are all hearing the same VFO, and arriving must therefore
   *  not restore a saved tune (see SDRScreen's connect path). A front door says this per radio;
   *  a server without one says it only here.
   * ★ 0/absent = the server did not say, which is not the same as 1.
   */
  maxUsers: number;
  /** ★★★ 12-12 THE OWNER HAS LOCKED THE CENTRE — a window every listener tunes inside with their OWN VFO. From
   *  `rangeHi > 0` (local_sdr_shim: rangeLo/rangeHi are 0 unless g_vsLockedCentre is set; rangeLo can be 0 on a
   *  window starting at DC, so only rangeHi decides). With `maxUsers > 1` alone this read as a shared dial and the
   *  Air's RX888 lost every saved tune and NR choice (listenerPlace.ts). Absent = the server did not say. */
  locked?: boolean;
  /** The locked window [lo, hi] in Hz, when `locked`. */
  range?: [number, number];
  /** Seconds until the current listener's time limit expires. -1 = no limit set, so the
   *  honest answer to "how long?" is "no idea", NOT "any moment now". */
  freeInSec: number;
  /** The owner's per-listener limit in minutes, 0 = unlimited. */
  limitMin: number;
  /** ★ How many people are on this receiver right now, or absent if it did not say. NEVER default
   *  it to 0 — "nobody said" and "nobody is listening" are different answers, and filling the gap
   *  with a zero is how the directory once announced FREE about a receiver that was full. */
  listeners?: number;
  /** ★★★ HOW THAT LIMIT BEHAVES. 'soft' means it is a GUARANTEE, not a deadline: when it runs out
   *  you keep the radio until somebody else actually wants it, and only then does the server give
   *  60 seconds' notice. ★ ABSENT MEANS HARD — every older server implies that, and a client which
   *  cannot tell them apart has to assume the worst and says so, wrongly, for the rest of a session
   *  that is not ending. (Jr did exactly that: it declared the session over at zero while the audio
   *  was still playing — GitHub #21 / Stuart, 2026-08-21.) */
  limitSoft: boolean;
  /** Does this server have an admin password? Only then is an override box worth offering. */
  admin: boolean;
  /** ★★★ THE SERVER'S OWN IDENTITY, stable across every route into it. A VibeServer reached as
   *  `demo.vibesdr.net` and as `192.168.86.88:48000` is ONE receiver, and anything keyed on the URL
   *  believes it is two — which is exactly what made bookmarks appear to vanish (Stuart, explaining
   *  it on GitHub #21: "to VibeSDR these are 2 completely different servers"). The shim mints this
   *  per radio and it does not change with the address you arrived by.
   *  ★ undefined on every other backend and on older VibeServers, so callers must keep a URL
   *    fallback rather than assuming it. */
  instance?: string;
  /** ★★ THE OWNER'S UNCOMPRESSED-AUDIO POLICY, and it is THREE-way for a reason — see
   *  the note in VibeServer: 'off' never offers raw PCM to a networked listener, 'compat'
   *  falls back automatically with no control shown, and only 'choice' means the listener
   *  may pick. A bool could not express it, because compatibility and quality want opposite
   *  defaults. ★ Show the switch ONLY for 'choice': raw PCM is ~187 KB/s off the owner's
   *  uplink, and offering it where they said no is spending someone else's bandwidth.
   *  ★ Undefined = an older server that predates the field: treat as 'off'. */
  uncompressed?: 'off' | 'choice' | 'compat';
  /** ★ The server's own version ("3.0.0"). Absent from builds that predate the field — treat a
   *  missing version as UNKNOWN and say nothing, never as "old": a wrong version on screen is
   *  worse than none, because it is the thing people quote in a bug report. */
  version?: string;
  /** ★ The owner's notice to listeners ("antenna maintenance in progress"), or absent. Read on
   *  connect so someone arriving AFTER it was posted still sees it — the live push only reaches
   *  sockets that were already open. */
  notice?: string;
  /** ★★ WHAT IS PLUGGED INTO IT, and the owner's standing message. Carried here as well as in the
   *  door's radio list because a SINGLE-radio server has no door — and those two fields are
   *  exactly what decides whether it deserves a landing screen at all (Stuart, 2026-08-20: "if no
   *  antenna details or landing screen text then it connects straight through"). */
  antenna?: string;
  antennaIcon?: string;
  /** ★★ What the aerial covers and what the owner has filtered out (2026-10-06) — the owner's TEXT,
   *  parsed by src/utils/antennaBands.ts. Absent on an older server and on any radio whose owner
   *  never filled them in, which shows nothing. */
  antennaRanges?: string;
  antennaFilters?: string;
  landingMessage?: string;
  landingLinkUrl?: string;
  landingLinkLabel?: string;
  /** ★★★ "Other servers I host" (utils/otherServers.ts) — the owner's links to their other SDR servers. */
  otherServers?: OtherServer[];
  /** ★★★ THE SERVER DECIDES WHETHER DAB IS OFFERED AT ALL, and only it can. The button depends on
   *  the EFFECTIVE limits — the tunable set after the owner's allow/block lists, and the rate the
   *  receiver will actually run at — so a V4 locked to FM, or held below 2.048 MS/s, must never
   *  draw it. Per AGENTS.md: a control that is visible and refused reads as a broken feature, not
   *  a blocked one. Undefined on a server older than the field, which hides it — the safe way. */
  dab?: boolean;
  /** ★★★ beta97 {"type":"spec","on"} honoured (the map drawer's waterfall is offered only then) */
  specPause?: boolean;
  /** ★ V12 ADS-B (docs/v12/ADSB.md). UNLIKE DAB IT IS NEVER HIDDEN WHEN REFUSED: `{ ok: false, why }`
   *  draws the control disabled with the server's reason (a capture below 2.4 MS/s, the owner's
   *  switch …) — a missing control reads as a missing feature. Undefined = an older server: none. */
  adsb?: AdsbCap;
  /** ★ V12 CW (docs/v12/CW-SKIMMER.md): this server runs its own CW decoder and skimmer ('cw' / 'cwskim'). False or
   *  absent (an older server, or the owner switched CW off) = no CW key — a decoder the server lacks is a dead control. */
  cw?: boolean;
  /** ★ V12 false = no SKIMMER view for CW / PSK (an Icom: one demodulated audio channel, no IQ). Absent = offered. */
  skim?: boolean;
  /** ★ V12 PSK31/63, JTTY, DSC (docs/v12/PSK.md, JTTY.md, DSC.md): this server's own decoders. False or absent = no key. */
  psk?: boolean;
  /** ★ V12 the RTTY skimmer ('rttyskim' — docs/v12/RTTY-SKIMMER.md): this server lists every RTTY signal across a
   *  segment with each one's own settings. False or absent (an older server, RTTY switched off, an Icom) = RTTY offers
   *  ONE SIGNAL only — no SKIMMER view that could not work. */
  rttyskim?: boolean;
  /** ★ V12 beta90 the skimmers' bands — CW / RTTY / PSK segments for the server's IARU region (utils/skimBands parseSkimBands). */
  skimBands?: unknown;
  jtty?: boolean;
  /** ★ V12 2026-11-16 the TIME decoder reads TDF (ALS162, 162 kHz phase code) on this server. Absent = an older one. */
  timeTdf?: boolean;
  /** ★ V12 2026-11-16 the NCDXF / IARU beacon tracker runs here (false + ncdxfWhy where this radio reaches none). */
  ncdxf?: boolean;
  /** ★ V12 balloons (UKHAS RTTY, Horus Binary, SSDV) decode here (false + balloonWhy where this radio does not reach 70 cm). */
  balloon?: boolean;
  dsc?: boolean;
  /** ★ V12 SITOR-A: this server's maritime ARQ listener ('sitora'). False or absent = no key. */
  sitora?: boolean;
  /** ★★★ V12 PAGING — present ONLY on the phone's own engine (Android local hardware, not serving): the manual choices
   *  as data, AUTO first (services/paging.ts). Absent = no PAGE key. */
  /** ★ V12 EAS / SAME: this server's US alert-header decoder ('same'). */
  same?: boolean;
  /** ★ V12 SELCAL: this server's aeronautical selective-call decoder ('selcal'). */
  selcal?: boolean;
  /** ★ V12 DTMF + 5-tone selective calling ('tones') — on any frequency; the server decides what is shown. */
  tones?: boolean;
  /** ★ V12 METEOR-M LRPT weather-satellite pictures ('lrpt', lrpt.ts): true here, false + `lrptWhy` off 137 MHz; absent on an Icom. */
  lrpt?: boolean;
  /** ★ V12 VOR / ILS ('vor') — false + vorWhy where this radio does not reach 108–118 / 329–335 MHz (or an Icom: no IQ). */
  vor?: boolean;
  /** ★ V12 406 MHz beacons ('sarsat') — false + sarsatWhy where this radio does not reach 406 MHz (or an Icom). */
  sarsat?: boolean;
  /** ★ V12 2G HF ALE ('ale') — soundings, calls and links on HF; the server decides what is shown (aleDecoder.ts). */
  ale?: boolean;
  /** ★ V12 HFDL: this server decodes HFDL on a listener's USB dial ('hfdl') and serves /addon/hfdl/* for the HFDL MAP. */
  hfdl?: boolean;
  /** ★ V12 AIRCRAFT DATALINK (ACARS / VDL2, a whole-radio mode): offered / greyed with its reason; absent = no key. */
  avdata?: { ok: boolean; why: string; bands: AvBand[]; text: boolean };
  /** ★ V12 RADIOSONDES (RS41, a whole-radio mode on 400–406 MHz): offered / greyed with its reason; absent = no key. */
  sondes?: { ok: boolean; why: string; bands: SondeBand[] };
  /** ★ V12 the VOR / ILS map (docs/v12/VOR-MAP.md): absent where the radio cannot tune 108–118 MHz; `wins` windows a sweep at
   *  the running rate, `dwell` seconds each. */
  vormap?: { ok: boolean; why: string; wins: number; dwell: number; lo?: number; hi?: number };   // ★ beta96 lo/hi: the band swept (vormapLo/Hi)
  /** ★★★ beta96 the maps' OTHER RADIOS ON THIS SERVER switch (mapScope.ts): this radio's id ('' = none — no switch) and how
   *  many radios the machine has. */
  radioId?: string; radioCount?: number;
  /** ★★ V12 satellites: `doppler` (a version) — absent where the radio reaches no listed downlink (no entry at all). */
  sat?: { ok: boolean; why: string; need?: 'location'; place?: 'client' };   // ★★ b101 place: VibeServer Simple takes the listener's   // ★★ beta94 need: the engine has no position (satPlace.ts)
  /** ★ V12 MFSK (with OLIVIA, CONTESTIA, THOR — one key): this server's text-mode decoder and its grouped choices (AUTO
   *  first) — textModes.ts. */
  mfsk?: boolean;
  mfskModes?: TextMode[];
  /** ★ V12 FELD HELL: this server draws Feld Hell ('hell') — feldHell.ts. */
  hell?: boolean;
  paging?: boolean;
  pagingModes?: PagingMode[];
  /** ★ V12: where this radio can be tuned (Hz windows after the owner's lists) — decides which channel / band keys draw. */
  tunable?: Array<[number, number]>;
  /** ★ V12 digital spots (docs/v12/DIGITAL-SPOTS.md): the modes this server decodes, Band mode's capability and bands. */
  spotModes?: string[];
  spotsBand?: SpotsBandCap;
  /** ★ V12: the demodulators this server offers (`modes`) — DRM is offered only where it lists "drm". */
  modes?: string[];
  /** ★ V12 FreeDV: the sub-modes this server's libcodec2 runs (read through freedv.ts freedvOffered, never alone). */
  freedvSubs?: string[];
  /** ★ V12 ISM (docs/v12/ISM-DECODER.md): undefined = no control (an HF+ reaches no ISM band, an older server);
   *  `ok: false` = greyed with the reason; `bands` = the bands THIS radio reaches. */
  ism?: IsmCap;
  /** ★ V12 NDB: absent = the radio reaches no LF (no control); `ok: false` = greyed with the reason; lo/hi = the slice. */
  ndb?: import('./ndb').NdbCap;
  /** ★ V12 AIS: `ok: true` live, `ok: false` greyed with the reason; absent = the radio cannot reach 162 MHz (no key). */
  ais?: AisCap;
  /** ★ V12 APRS: the server's own packet decoder (`on`), and the region's VHF channel. */
  aprs?: { on: boolean; hz: number };
  /** ★ V12 the packet decoder's options here: FX.25 + IL2P switches, 9600 (live / greyed with why / absent). */
  packet?: PacketCaps;
  /** ★★★ V12 DECODER REACH (vibe_decoder_reach.h): fixed-frequency decoders this radio CANNOT TUNE — id → the server's
   *  reason (`<id>Why`). Such a key is drawn greyed with that reason, never hidden, never live. Empty on an older server. */
  decWhy?: Record<string, string>;
  /** ★★★ b101-iq-decoders2 which decoders this server runs on the radio's IQ (the decoder tap) rather than the listener's
   *  audio (src/services/decoderInput.ts). null / absent = an older VibeServer: its decoders read the listener's audio. */
  decoderInput?: DecoderInputCaps | null;
  /** ★ Raw IQ out: the owner's policy and the slots. Absent on an older server. */
  rawIq?: 'off' | 'local' | 'public';
  rawIqMax?: number;
  rawIqActive?: number;
}

/** ★★★ V12 the decoders vibe_decoder_reach.h can grey for reach — the server sends `"<id>": false, "<id>Why": "…"`. */
export const REACH_DECODERS = ['same', 'dsc', 'aprs', 'navtex', 'selcal', 'cw', 'psk', 'jtty', 'ncdxf', 'balloon', 'hfdl', 'lrpt', 'ale', 'vor', 'sarsat', 'fctlm', 'orbcomm'] as const;   // ★★ 2026-11-24 + orbcomm (vibe_decoder_reach.h)
/** id → reason, for each fixed-frequency decoder this radio cannot reach. A reason is honoured only beside `<id>: false`
 *  (an owner's block sends false with no reason — that key stays hidden, as ever). */
export function parseDecoderReach(j: any): Record<string, string> {
  const out: Record<string, string> = {};
  if (!j || typeof j !== 'object') return out;
  for (const id of REACH_DECODERS) {
    const why = j[id + 'Why'];
    if (j[id] === false && typeof why === 'string') { const w = cleanText(why, 200); if (w) out[id] = w; }
  }
  return out;
}

/** Ask a VibeServer whether it is free. Returns null for anything that is not a VibeServer or
 *  does not answer — callers must treat that as "unknown", never as "free". */
export async function fetchOccupancy(baseUrl: string, timeoutMs = 2500):
    Promise<ServerOccupancy | null> {
  const ctrl = new AbortController();
  const t = setTimeout(() => ctrl.abort(), timeoutMs);
  try {
    const r = await fetch(baseUrl.replace(/\/$/, '') + '/vibeserver.json',
                          { signal: ctrl.signal, cache: 'no-store' });
    if (!r.ok) return null;
    const j = await r.json();
    if (!j || j.server !== 'vibeserver') return null;
    return {
      busy:      j.busy === true,
      inUseElsewhere: j.inUseElsewhere === true,
      maxUsers:  typeof j.maxUsers === 'number' ? j.maxUsers : 0,
      ...(typeof j.rangeHi === 'number' ? { locked: j.rangeHi > 0 } : {}),
      ...(typeof j.rangeHi === 'number' && j.rangeHi > 0
        ? { range: [typeof j.rangeLo === 'number' && j.rangeLo > 0 ? j.rangeLo : 0, j.rangeHi] as [number, number] } : {}),
      // ★ Older servers predate these fields. Defaulting freeInSec to -1 keeps "unknown"
      // distinct from "free now", which are very different things to show someone.
      freeInSec: typeof j.freeInSec === 'number' ? j.freeInSec : -1,
      limitMin:  typeof j.limitMin === 'number' ? j.limitMin : 0,
      listeners: typeof j.listeners === 'number' ? j.listeners : undefined,
      limitSoft: j.limitMode === 'soft',
      admin:     j.admin === true,
      rawIq:     j.rawIq === 'local' || j.rawIq === 'public' ? j.rawIq : undefined,
      rawIqMax:  typeof j.rawIqMax === 'number' ? j.rawIqMax : undefined,
      rawIqActive: typeof j.rawIqActive === 'number' ? j.rawIqActive : undefined,
      uncompressed: j.uncompressed === 'choice' || j.uncompressed === 'compat'
                    || j.uncompressed === 'off' ? j.uncompressed : undefined,
      version:   cleanText(j.version, 32) || undefined,
      instance:  typeof j.instance === 'string' && j.instance ? j.instance : undefined,
      notice:    cleanLines(j.notice, 500) || undefined,
      // ★ Server text, cleaned on the way in; the link is opened, so http(s) only (security, 2026-10-03).
      antenna:   cleanText(j.antenna, 64) || undefined,
      antennaIcon: typeof j.antennaIcon === 'string' ? j.antennaIcon : undefined,
      // ★ Text only; the parser drops anything it cannot read, so a bad value shows nothing.
      antennaRanges: typeof j.antennaRanges === 'string' ? j.antennaRanges.slice(0, 800) : undefined,
      antennaFilters: typeof j.antennaFilters === 'string' ? j.antennaFilters.slice(0, 800) : undefined,
      landingMessage: cleanLines(j.landingMessage, 500) || undefined,
      landingLinkUrl: safeUrl(j.landingLinkUrl, HTTP_SCHEMES) || undefined,
      landingLinkLabel: cleanText(j.landingLinkLabel, 80) || undefined,
      otherServers: otherServersOf(j.otherServers),
      dab:       j.dab === true,
      /* ★★★ beta97 the server honours {"type":"spec","on":0|1} and keeps a map mode's display at its 1 fps floor unless a drawer
       *  waterfall is open (beta97+ always sends "specPause":1) — the map LIST's fly-over waterfall is offered only then */
      specPause: j.specPause === 1 || j.specPause === true,
      adsb:      parseAdsbCapability(j),
      onlyMode:  typeof j.onlyMode === 'string' && /^[a-z]{0,12}$/.test(j.onlyMode) ? j.onlyMode : undefined,   // ★★★ beta96
      cw:        j.cw === true,
      skim:      j.skim !== false,
      psk:       j.psk === true,
      jtty:      j.jtty === true,
      timeTdf:   j.timeTdf === true,
      ncdxf:     j.ncdxf === true,   // ★ V12 the NCDXF / IARU beacon tracker
      balloon:   j.balloon === true, // ★ V12 balloons
      tones:     j.tones === true,   // ★ V12 DTMF + 5-tone
      lrpt:      j.lrpt === true,    // ★ V12 METEOR LRPT (false + lrptWhy = greyed: decWhy)
      vor:       j.vor === true,     // ★ V12 VOR / ILS
      sarsat:    j.sarsat === true,  // ★ V12 406 MHz beacons
      ale:       j.ale === true,     // ★ V12 2G HF ALE
      dsc:       j.dsc === true,
      sitora:    j.sitora === true,
      same:      j.same === true,
      selcal:    j.selcal === true,
      hfdl:      j.hfdl === true,
      avdata:    j.avdata === true || j.avdata === false
        ? { ok: j.avdata === true, why: cleanText(j.avdataWhy, 200) || (j.avdata === true ? '' : 'The aircraft datalink is not available on this receiver'),
            bands: parseAvBands(j.avdataBands), text: j.avdataText === true }
        : undefined,
      sat:       satCapFrom(j) ?? undefined,
      sondes:    j.sondes === true || j.sondes === false
        ? { ok: j.sondes === true, why: cleanText(j.sondesWhy, 200) || (j.sondes === true ? '' : 'Radiosondes are not available on this receiver'),
            bands: parseSondeBands(j.sondesBands) }
        : undefined,
      vormap:    j.vormap === true || j.vormap === false
        ? { ok: j.vormap === true, why: cleanText(j.vormapWhy, 200) || (j.vormap === true ? '' : 'The VOR / ILS map is not available on this receiver'),
            wins: typeof j.vormapWins === 'number' && j.vormapWins > 0 && j.vormapWins < 64 ? Math.round(j.vormapWins) : 0,
            dwell: typeof j.vormapDwell === 'number' && j.vormapDwell > 0 && j.vormapDwell < 600 ? j.vormapDwell : 30,
            ...(typeof j.vormapLo === 'number' && typeof j.vormapHi === 'number' && j.vormapLo > 0 && j.vormapHi > j.vormapLo ? { lo: j.vormapLo, hi: j.vormapHi } : {}) }
        : undefined,
      radioId:   typeof j.radioId === 'string' && /^[0-9a-z]{1,16}$/.test(j.radioId) ? j.radioId : '',
      radioCount: typeof j.radioCount === 'number' && Number.isFinite(j.radioCount) ? Math.max(0, Math.min(64, Math.floor(j.radioCount))) : 0,
      mfsk:      j.mfsk === true,
      mfskModes: parseTextModes(j.mfskModes),
      hell:      j.hell === true,
      paging:    j.paging === true,
      pagingModes: parsePagingModes(j.pagingModes),
      tunable:   parseTunable(j.tunable),
      spotModes: parseSpotModes(j.spotModes),
      spotsBand: parseSpotsBandCap(j),
      modes:     Array.isArray(j.modes) ? j.modes.filter((m: unknown) => typeof m === 'string').map((m: string) => m.slice(0, 12)).slice(0, 96) : undefined,   // ★ V12 beta93: 50 names now (was cut at 40)
      freedvSubs: Array.isArray(j.freedvSubs) ? j.freedvSubs.filter((m: unknown) => typeof m === 'string').map((m: string) => m.slice(0, 8)).slice(0, 8) : undefined,
      ism:       parseIsmCapability(j),
      ndb:       parseNdbCapability(j),   // ★ V12 NDB — absent where this radio reaches no LF
      ais:       parseAisCapability(j),
      aprs:      parseAprsCapability(j),
      packet:    parsePacketCaps(j),
      decWhy:    parseDecoderReach(j),
      decoderInput: parseDecoderInput(j),   // ★★★ b101-iq-decoders2 which decoders read the radio's IQ (null = an older server)
    };
  } catch { return null; }
  finally { clearTimeout(t); }
}

/** What answered, and WHERE. */
export interface ProbeResult {
  type: BackendType;
  /** ★★★ THE ADDRESS THAT ACTUALLY ANSWERED — connect to THIS, not to what the user typed.
   *  probeServer tries several candidate URLs and used to throw away which one worked, returning
   *  only the type. Every caller then connected to its own guess instead, so detection succeeding
   *  on one address and the connection being made to another was a silent, routine outcome:
   *
   *    - typed `web-888.local` + `8073` in the separate Port box → detection found it at
   *      `http://web-888.local:8073`, the connect went to `http://web-888.local` (port 80) and
   *      died with "connection refused". Reported 2026-08-03 against a Web-888; the favourite it
   *      saved was typed CORRECTLY, which is what made it look like a Web-888 bug rather than an
   *      address bug — tapping the saved row worked, because that path rebuilds the URL.
   *    - an https-only receiver on a custom port: detected over https, connected over http.
   *
   *  Returning the winning URL makes "what we probed" and "what we connect to" the same string
   *  by construction, which is the only way this class of bug stays fixed. */
  url: string;
}

/**
 * ★★★ A VIBESERVER MAY ANSWER AT AN ADDRESS THAT IS NOT WHERE IT LIVES.
 *
 * A server behind a Cloudflare Quick Tunnel is published at a STABLE name —
 * <slug>.vibeserver.vibesdr.net — because the tunnel's own hostname rotates on every restart and a
 * BROWSER keys localStorage by origin. That stable address serves the web page and proxies HTTP,
 * but it deliberately does NOT carry the WebSocket: the audio and the spectrum go straight to the
 * tunnel so they never cross our Worker.
 *
 * ★★ The web client is told where to point via an injected global. AN APP NEVER LOADS THAT PAGE,
 *    so it would proxy its HTTP happily and then open a socket against the Worker, which refuses
 *    upgrades — failing at the last step with everything before it working (Stuart, 2026-08-22,
 *    having typed the friendly address into the app).
 *
 * So the directory tells any client the real address in the identity response every client already
 * fetches. Absent on a LAN server, a port-forwarded one, or anything reached directly — then this
 * returns null and the caller keeps the address it had.
 */
async function vibeDirectUrl(base: string): Promise<string | null> {
  const ctrl = new AbortController();
  const timer = setTimeout(() => ctrl.abort(), 5000);
  try {
    const r = await fetch(base + '/vibeserver.json', { signal: ctrl.signal, cache: 'no-store' });
    if (!r.ok) return null;
    const j = await r.json();
    const direct = typeof j?.directUrl === 'string' ? j.directUrl.trim() : '';
    // ★ Only ever an http(s) URL, and only when it actually differs — a server that answers for
    //   itself must not be sent somewhere else on the strength of a stray field.
    if (!/^https?:\/\//i.test(direct)) return null;
    return direct.replace(/\/+$/, '') === base.replace(/\/+$/, '') ? null : direct.replace(/\/+$/, '');
  } catch { return null; } finally { clearTimeout(timer); }
}

export async function probeServer(
  host: string, port: number, hint?: BackendType | null, baseUrl?: string, explicitScheme = false,
): Promise<ProbeResult | null> {
  const fallbackUrl = baseUrl || buildServerUrl('http', host, port);
  // An explicit choice is not probed at all, so the caller's address is all we know.
  if (hint) return { type: hint, url: fallbackUrl };

  // ★★★ THE SCHEME IS PROBED, NEVER GUESSED — AND NEVER OVERRULED (GitHub #52). A typed http:// or
  //   https:// is the only scheme tried. With none typed, https goes FIRST: an OWRX+ with its own
  //   certificate answers only TLS, on 8073 like any other OWRX. The URL keeps its port and path
  //   either way — a receiver in a subfolder does not answer at the root.
  const candidates: string[] = [];
  const add = (u: string) => { if (!candidates.includes(u)) candidates.push(u); };
  const parsed = baseUrl ? parseServerUrl(baseUrl) : null;
  const schemes: Array<'https' | 'http'> =
    explicitScheme && parsed ? [parsed.scheme] : ['https', 'http'];
  if (parsed) for (const sc of schemes) add(withScheme(parsed, sc).url);
  // …then the bare host:port, for an address whose path turned out not to be the receiver.
  for (const sc of schemes) add(buildServerUrl(sc, host, port));

  for (const url of candidates) {
    // ★ GitHub #52: an https candidate refused for its certificate asks the person (detectWithTls) — and a decline
    //   stops here rather than trying http, which a TLS-only port answers with a reset ("nothing answered").
    const t = await detectWithTls(url);
    // ★★ FOLLOW THE SERVER'S OWN ANSWER ABOUT WHERE IT LIVES — see vibeDirectUrl(). Without this
    //    a tunnelled receiver connects for everything except the socket.
    if (t === 'vibeserver') return { type: t, url: (await vibeDirectUrl(url)) || url };
    if (t) return { type: t, url };
  }

  // No HTTP answered. Raw-TCP backends can only be inferred from the port.
  if (port === DEFAULT_PORT.rtltcp) return { type: 'rtltcp', url: fallbackUrl };
  if (port === DEFAULT_PORT.spyserver) return { type: 'spyserver', url: fallbackUrl };
  return null;                  // unreachable, or raw TCP on a port we can't name
}
