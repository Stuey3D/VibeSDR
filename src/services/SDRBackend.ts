/**
 * SDRBackend — the adapter contract for multi-backend support (v3 brief §2).
 *
 * The internal model stays UberSDR-shaped: SDRStatus/SDRCallbacks/SDRMode are
 * the lingua franca, and foreign protocols (KiwiSDR, OpenWebRX) translate INTO
 * them. The method surface below mirrors what the UI actually calls on
 * UberSDRClient today — including the view-prediction pair zoom()/pan()
 * rather than the brief's setView(centerHz,bwHz), which is expressible
 * through them (Kiwi quantises inside its adapter; OWRX slices locally).
 *
 * UI gating rule: capability-driven, same pattern as the skin's extension
 * probing — profile UI only when caps.profiles, chat only when caps.chat, etc.
 */

import type { SDRStatus, SDRMode, SDRCallbacks } from './UberSDRClient';
import type { ShareOut } from './chatShare';

// 'web888' is KiwiAdapter too — a Web-888 / RaspSDR speaks the Kiwi protocol at a different URL,
// nothing more. See isKiwiProtocol() in sdrTypes; anything gating Kiwi behaviour must accept both.
/** ★★★ 'vibeserver' IS A FIRST-CLASS BACKEND NOW. It was missing from this union for a year while
 *  existing as a serverType everywhere else — the directory produced it, favourites stored it, the
 *  watch sent it, and this layer could not represent it. That mismatch is the root of the UberSDR
 *  logo on a VibeServer, the 404ing admin links and repairVibeserverFavourites(). */
export type BackendKind = 'ubersdr' | 'vibeserver' | 'kiwi' | 'web888' | 'owrx' | 'fmdx';

/** FM-DX transmitter identification (from the server's maps.fmdx.org lookup).
 *  Distances/azimuths are relative to the SERVER's QTH, not the listener. */
export interface FmdxTxInfo {
  tx?:   string;   // transmitter/station name
  city?: string;
  itu?:  string;   // ITU country prefix
  erp?:  number;   // kW
  pol?:  string;   // polarisation (h/v)
  dist?: number;   // km from server QTH
  azi?:  number;   // degrees from server QTH
}

/** Whole-state snapshot from an FM-DX Webserver `/text` frame, normalised for
 *  the tuner screen. Delivered via BackendCallbacks.onFmdxState. */
export interface FmdxState {
  freqHz:  number;
  sig:     number;    // dBf (TEF scale)
  stereo:  boolean;
  /** ★★ 12-14 FM-DX: the server's receiver is FORCED TO MONO (fm-dx-webserver `stForced` — any listener's ST button, it
   *  holds for everybody). undefined = not said (a VibeServer TEF, an older server). */
  monoForced?: boolean;
  rds:     boolean;
  pi:      string;    // hex PI code ('' when none)
  ps:      string;    // programme service (station) name
  rt:      string;    // current RadioText bank
  pty:     number;    // programme type (European RDS table)
  tp:      boolean;
  ta:      boolean;
  af:      number[];  // alternative frequencies, Hz
  users:   number;
  tx?:     FmdxTxInfo;
  countryIso?: string;  // RDS ECC-derived ISO country (e.g. 'GB') — disambiguates logos
  /** ★ 12-12 FM-DX: the ECC as the server sends it (fm-dx-webserver `ecc`, null until group 1A) — the RadioDNS GCC. */
  ecc?:    number | string;
  eq?:     boolean;   // cEQ filter on
  ims?:    boolean;   // iMS filter on
  ant?:    number;    // current antenna index
  /** ★★ 12-10 a VibeServer TEF: the receiver's IF width (kHz — the dial's VFO panels), the PI is SURE (no '?':
   *  the logo / RadioDNS only then — the web's 12-09 rule) and RadioDNS programme info for this PI (the server's).
   *  FM-DX: piSure from the PI's '?' (12-12); no bwKhz; prog is looked up in the app (radioDnsProg.ts), not carried here. */
  bwKhz?:  number;
  piSure?: boolean;
  prog?:   { img: string; text: string } | null;
  /** ★★ 12-12 a VibeServer TEF only: the SERVER's real-carrier verdict (status "carrier"; null = an older server — the
   *  same test from level + USN here, utils/tefStereo carrierOk). Gates the measured stereo light. FM-DX: absent. */
  carrier?: boolean | null;
  /** ★ a VibeServer TEF only: ultrasonic noise % (the older server's carrier test). */
  usn?:    number;
  /** ★★ 12-14 a VibeServer TEF only (utils/tefVibe.ts tefFmdxState): the receiver's set filter (0 = AUTO), de-emphasis (µs,
   *  0 = off), RF AGC index, link, the notice line (tefWhy, '' = none), Adaptive NR's SNR (NaN = none) and the PI's doubt.
   *  FM-DX: absent — it has no such commands, so nothing that reads this is drawn there. */
  tef?:    { bw: number; deemph: number; agc: number; link: boolean; why: string; nrSnr: number; piDoubt: number };
}

/** One-shot FM-DX server capabilities (from /static_data) — drives the
 *  demodulator options sheet (antenna list, whether IF-bandwidth is switchable). */
export interface FmdxServerInfo {
  antennas: { id: number; name: string }[];
  bwSwitch: boolean;
  /** The RECEIVER's name/location, from /static_data `tunerName`. Needed wherever a
   *  txInfo distance is shown: `dist` is measured from the SERVER's QTH, so "46 km"
   *  is meaningless without saying 46 km from WHERE. */
  tunerName?: string;
  /** The receiver's longitude (/static_data `qthLongitude`) — its ITU region picks the MW raster (9 or 10 kHz). */
  lon?: number;
  /** ★ 12-12 and its latitude (`qthLatitude`) — with lon, the receiver's COUNTRY: the RadioDNS GCC for a domestic station
   *  that sends no ECC and has no transmitter match (radioDnsProg.ts). */
  lat?: number;
}

export interface ProfileInfo {
  id:        string;
  name:      string;
  centerHz?: number;  // learned lazily on OWRX (config follows selection)
  bwHz?:     number;
}

/** One aircraft from an OWRX ADS-B list.
 *
 *  Fields are the server's own (verified on-air against a live 1090MHz profile).
 *  `country`/`ccode` come FROM THE SERVER — no ICAO-range table needed — and are the
 *  aircraft's REGISTRY, not where the flight departed: a Ryanair 737 is Irish wherever
 *  it took off from. */
export interface Aircraft {
  /** ★ V12: how far the server has followed it, km (adsbTypes.adsbToAircraft, from tracked_nm) */
  trackedKm?: number;
  icao:      string;      // 24-bit address, hex — the only field always present
  flight?:   string;      // callsign, e.g. RYR4KL
  reg?:      string;      // registration, e.g. D-AENE (the server calls it `aircraft`)
  ccode?:    string;      // ISO country of REGISTRY
  country?:  string;
  altitude?: number;      // ft
  speed?:    number;      // kt (ground)
  vspeed?:   number;      // ft/min — climbing/descending
  course?:   number;      // degrees
  squawk?:   string;
  rssi?:     number;      // dB
  snr?:      number;      // ★ beta96 dB over the receiver's noise floor (VibeServer ADS-B) — the list's SNR chip
  msgs?:     number;
  lat?:      number;
  lon?:      number;
  /** Great-circle km from the RECEIVER (computed here — the server sends position,
   *  not distance). Absent when the aircraft hasn't sent a position yet: plenty of
   *  records carry altitude and speed with no lat/lon at all. */
  distKm?:   number;
  bearing?:  number;      // degrees from the receiver
  /* ★ V12 VibeServer ADS-B only (adsbTypes.ts) — OWRX does not send these. The watch's Codable
   *   ignores keys it does not declare, so they cost the wrist nothing. */
  category?: string;      // DO-260B emitter category, A0–D7 (the map's icon)
  seen?:     number;      // seconds since any message
  onGround?: boolean;     // alt_baro "ground" (altitude is then 0)
  emergency?: string;     // non-zero emergency state
  /* ★ V12 VibeServer aircraft data (adsbInfo.ts) — the server's adsb_info, in the list's terms. `reg`, `ccode` and
   *   `country` above carry the registration, the ISO code and the country's name. */
  info?:     string;      // the list's second line: operator · type · registration · route (adsbInfoLine)
  op?:       string;      // ICAO operator designator (the badge)
  mil?:      boolean;     // the SERVER says military (its block table, the Mictronics flag)
  logo?:     string;      // a key the server's /adsb/logo/<key> has (the owner's own image)
}

/** A demodulator the backend offers (OWRX reports these; UI gates the picker). */
export interface BackendMode {
  id:    string;            // wire modulation name (usb, wfm, dmr, dab…)
  label: string;            // display name ("Broadcast FM")
  digital?: boolean;        // true for DMR/DStar/DAB/etc. (no SSB sideband concept)
  stereoChoice?: boolean;   // ★ 12-20 OpenWebRX+ WFM: the server has a stereo and a mono one → the WFM STEREO switch is drawn
}

export interface BackendCapabilities {
  /** OWRX: true (profile pill). UberSDR/Kiwi: false. */
  profiles: boolean;
  /** UberSDR/Kiwi: true. OWRX: false — client slices the full-profile row. */
  serverSideZoom: boolean;
  /** Where the S-meter comes from: Kiwi SND header | OWRX JSON | spectrum-derived. */
  smeter: 'header' | 'message' | 'derived';
  /** Absolute tunable range in Hz (per active profile on OWRX). */
  freqRange: [number, number];
  /** Kiwi: 15 quantised zoom levels (0–14). Undefined elsewhere. */
  zoomSteps?: number;
  /** UberSDR only. */
  chat: boolean;
  /** UberSDR only. */
  serverNR: boolean;
  /**
   * Per-edge passband half-width cap in Hz, keyed by mode, with a `default`
   * fallback. Drives the bandwidth sliders' range — never hardcode it, since
   * it varies by demodulator and server (e.g. OWRX broadcast FM wants ±96 kHz
   * = 192 kHz wide, while UberSDR narrow modes cap at 6 kHz).
   */
  maxBandwidth: { default: number } & Partial<Record<SDRMode, number>>;
  /**
   * Per-edge passband half-width FLOOR in Hz, keyed by mode (absent = 0). VibeServer's WFM has one
   * (RxPipeline::kWfmMinBwHz, 40 kHz total, so 20 kHz per edge): under it the discriminator makes
   * distortion, not audio, and the server clamps to it anyway — so the slider stops there rather
   * than offering widths the radio will not run.
   */
  minBandwidth?: Partial<Record<SDRMode, number>>;
}

/** Per-edge passband half-width cap (Hz) for the active mode. */
export function filterEdgeMax(caps: BackendCapabilities, mode: SDRMode): number {
  return caps.maxBandwidth[mode] ?? caps.maxBandwidth.default;
}

/** Per-edge passband half-width floor (Hz) for the active mode — 0 when the backend has none. */
export function filterEdgeMin(caps: BackendCapabilities, mode: SDRMode): number {
  return caps.minBandwidth?.[mode] ?? 0;
}

export interface SDRBackend {
  readonly kind: BackendKind;
  readonly caps: BackendCapabilities;
  /** Session id shared with the native audio engine. */
  readonly uuid: string;

  /** ★ Where this receiver's OWN web client lives, when the server told us — the one thing we can
   *  usefully offer a listener whose app is too old to talk to it (BRIEF-v11 §6). Set from the
   *  refusal, so it is empty on every backend that has never been refused; read in SDRScreen's
   *  update-app alert. Declared here because that read is real, not because every backend sets it. */
  readonly updateAppWebUrl?: string;

  /** `allowServerDefault` — the caller had NO remembered tune for this instance, so the backend
   *  may land on the receiver's own published default instead of the frequency passed here.
   *  Backends that publish no such thing (OWRX profiles, FM-DX) ignore it. Precedence is always
   *  saved tune > server default > our default, so this is only ever set on a first visit. */
  connect(frequency?: number, mode?: SDRMode, opts?: { allowServerDefault?: boolean }): Promise<void>;
  destroy(): void;
  /** Pause-disconnect: close the connection but keep the native audio session
   *  (lock-screen card) intact. OWRX/Kiwi only; UberSDR uses pauseSpectrum. */
  disconnectSocket?(): void;
  /** ★★ V12 two servers (Kiwi / Web-888 / OpenWebRX — the adapters that decode their own audio): a screen coming back to
   *  a server that never stopped playing ADOPTS its adapter — the same sockets, the same session — and this points the
   *  adapter's reports at the new screen. Absent = the backend is rebuilt as ever. */
  rebindCallbacks?(cb: BackendCallbacks): void;
  /** ★★ V12 two servers: the pairing ended this side and stops its audio NOW; nothing the adapter does afterwards (its
   *  destroy when the screen goes) may touch a player again — it may be the other server's by then. */
  detachAudio?(): void;
  /** ★★ V12 two servers: where an adapter that decodes its own audio sends it (src/services/extAudioOut.ts). */
  readonly audioOut?: import('./extAudioOut').ExtAudioOut;

  /** recenter:true forces a one-shot view recentre even when unlocked (discrete
   *  jumps: freq modal, skip, Siri). Omitted/false = respect the follow flag. */
  tune(frequency: number, mode?: SDRMode, opts?: { recenter?: boolean }): void;
  /** Adopt an externally-confirmed tune (native audio WS echo) without re-sending. */
  syncFrequency(frequency: number, mode?: SDRMode): void;

  /** Locked (true) = view follows the VFO (today's behaviour). Unlocked = the
   *  waterfall pans independently and tune() leaves the view where it is. */
  setFollowMode(follow: boolean): void;
  /** ★★★ b100 (src/services/satTune.ts satFollowCentreHz): while a satellite's Doppler lock is live the channel is drawn at
   *  dial + shift, so a following view centres on dial + `hz`, not the dial. 0 = the ordinary centring. Optional: only a
   *  VibeServer has a satellite mode. */
  setFollowOffset?(hz: number): void;

  /** Inclusive Hz range the visible window may pan across with no retune /
   *  profile change. movable=false → hard wall (band edge, OWRX profile span,
   *  Kiwi rx range). movable=true → wall can be pushed by retuning (local
   *  RTL-SDR Fs window). */
  panSpan(): { loHz: number; hiHz: number; movable: boolean };
  setMode(mode: SDRMode): void;
  setBandwidth(low: number, high: number): void;

  zoom(frequency: number, binBandwidth: number): void;
  pan(frequency: number): void;
  resetView(): void;

  setRate(divisor: number): void;
  pauseSpectrum(): void;
  resumeSpectrum(): void;
  /** ★★ V12 PRESENCE: tell the server the app went to / came back from the background, so it knows what a later
   *  drop means (VibeServerWsClient.setPresence). VibeServer only — absent elsewhere (no server to tell). */
  setPresence?(state: 'foreground' | 'background'): void;
  /** UberSDR only: the spectrum WS URL (with auth) for the native locked-pocket
   *  forwarder. Absent on adapters whose spectrum isn't a native-openable UberSDR WS. */
  watchSpectrumUrl?(): string;
  /** Rebuild the spectrum socket NOW — a half-open zombie never fires onclose, so
   *  nothing else will. Driven by the client's own starvation watchdog, by the
   *  native network-path monitor, and by the watch when its rows dry up.
   *  UberSDR only; the other adapters have different pause/socket semantics and
   *  their own recovery (see BRIEF-watch-fixes §A7). */
  forceResubscribe?(reason: string): void;

  getStatus(): SDRStatus;
  getView(): SDRStatus;
  /** ★★ 12-12 VibeServer only: the passband + view the listener left on their own VFO, set before connect()
   *  (listenerPlace.ts). Applied by the first config, never on a shared dial. */
  setRestorePlace?(p: { bwLow?: number; bwHigh?: number; viewCentre?: number; binBandwidth?: number }): void;

  // Profiles — present only when caps.profiles (OWRX)
  getProfiles?(): ProfileInfo[];
  selectProfile?(id: string): void;
  /** ★★ V12 SCANNER: the ACTIVE profile as the server last stated it (OWRX `sdr_id|profile_id` from every config) — whoever
   *  switched it. The scanner's reach key carries it, so another listener's profile switch pauses a scan on the next tick
   *  even when the new profile's span happens to cover the same Hz (docs/v12/SCANNER.md §4.4). */
  activeProfileId?(): string;

  /** OWRX: the active secondary decoder id (SSTV/Fax/…) running on top of the
   *  analog carrier, or null. Lets the UI highlight the carrier AND the decoder. */
  getSecondaryDecoder?(): string | null;
  /** OWRX: send a chat message on the main WS (basic text chat, no tune/zoom sync).
   *  name = the user's chosen handle, prefixed to each message server-side. */
  sendChat?(text: string, name: string): void;
  /** Say a CANNED phrase on a shared-VFO VibeServer. Optional because it is meaningless on every
   *  other backend — an id, never text (see src/services/dialChat.ts for why that matters). */
  say?(id: string): void;
  /** ★★ SHARE A STATION in the canned chat (src/services/chatShare.ts): numbers and ids only — the
   *  frame is built by chatShare, which never reads a bookmark's label. VibeServer shared dial only. */
  share?(out: ShareOut): void;
  /** OWRX: squelch level in dB (−150 = off/open). */
  setSquelch?(level: number): void;
  /** OpenWebRX's own one-shot auto squelch: the server's squelch to the current level + 10 dB. */
  autoSquelch?(): void;
  /** OWRX: noise reduction — threshold ≤ 0 = off, higher = more NR. */
  setNr?(threshold: number): void;
  /** Kiwi: server-side noise filter / blanker, modelled as DSP descriptors.
   *  setDsp = enable+filter+params; setDspFilter/setDspParams update them. */
  setDsp?(enabled: boolean, filter: string, params: Record<string, string>): void;
  setDspFilter?(filter: string, params: Record<string, string>): void;
  setDspParams?(params: Record<string, string>): void;
  /** DAB: switch the audio service (programme) within the tuned ensemble. */
  setAudioServiceId?(id: number): void;
  /** DAB: speed-correction factor for the dablin chipmunk (1 = off). */
  setDabAudioScale?(scale: number): void;

  // ── DAB on a VibeServer ─────────────────────────────────────────────────────────────────────
  // ★ OWRX's DAB arrives as a PROFILE (you leave DAB by choosing a non-DAB profile) and is already
  //   handled by OwrxAdapter. VibeServer's is a mode the client turns on and off by name, on the
  //   receiver it is already connected to — a different mechanism, so a different pair of methods
  //   rather than one overloaded to mean both.
  // ★★ Optional and TYPED. Per the setAdminAuth lesson three blocks up: an `any` cast plus optional
  //    chaining makes a missing method indistinguishable from a working one, for ever.

  /** Enter or leave DAB. `channel` is the block index (see the DAB channel table), `sid` an
   *  optional service to land on. The SERVER tunes: it sets the block centre and the DAB sample
   *  rate itself, and refuses tune/zoom while decoding. */
  dab?(on: boolean, channel?: number, sid?: number): void;
  /** Switch service inside the tuned multiplex — no retune, no re-acquire. */
  dabService?(sid: number): void;
  /** ★★ V12: start / stop a DAB band scan (VibeServer only; who may is the server's call — hwinfo `dabScan`). */
  dabScan?(on: boolean): void;
  /** ★★ V12: ask for the last band scan's state (a `dab_scan` back) — read-only, anyone (MULTIPLEXES). */
  dabScanGet?(): void;
  /** ★ The DAB Signal pane is open — scopes (constellation, impulse response) only then (dab=2, dabAssemble.ts). */
  dabScopes?(on: boolean): void;
  /** ★★ V12 the DRM Signal pane is open — its constellation (drm_iq) only then (VibeServer; an older one sends none). */
  drmScopes?(on: boolean): void;
  /** ★★ V12 (Stuart 12-03): this listener hears an out-of-spec PS station RAW (true) or CORRECTED (false, the default) —
   *  their own audio only ({"type":"drm_ps"}); init… sets the remembered choice without sending. VibeServer only. */
  setDrmPsRaw?(raw: boolean): void;
  initDrmPsRaw?(raw: boolean): void;
  /** ★★ 12-16 play this DRM programme on a multi-service signal ({"type":"drm_svc"}). VibeServer only. */
  setDrmService?(i: number): void;
  /** ★★ 103-3 VibeServer: the next screen carries this session on — destroy() then says no "leave" (VibeServerWsClient). */
  handOnSession?(): void;
  /** ★ V12 FreeDV (VibeServer): AUTO or one sub-mode by hand, and the sideband (AUTO / USB / LSB); null asks for the
   *  current report (freedv.ts). */
  freedvSub?(sub: import('./freedv').FreeDvChoice | null, sb?: import('./freedv').FreeDvSideband | null): void;
  /** ★ V12 M17 (VibeServer): ask for the receiver's current report (m17.ts). Read-only. */
  m17Status?(): void;
  /** ★ V12 DV ID (VibeServer): ask for the report, or pin AUTO / one system (dvsig.ts). */
  dvsigStatus?(): void;
  dvsigPin?(pin: import('./dvsig').DvPin): void;
  /** ★ Raw IQ out for this session (VibeServer). */
  iqOut?(on: boolean, rate?: number): void;
  /** True while a multiplex is being decoded. The UI locks the zoom drum and the VFO out on this:
   *  an ensemble is one 1.536 MHz block with nothing to tune inside it, and on an RTL the IF
   *  filter follows the view, so a zoom cuts the multiplex out from under the decoder. */
  readonly inDab?: boolean;
  /** ★ V12 ADS-B on a VibeServer (docs/v12/ADSB.md): the whole radio to 1090 MHz, decoded on the
   *  server; tune/zoom/rate are refused while it runs, exactly as in DAB. */
  adsb?(on: boolean): void;
  /** True while the receiver is in ADS-B — the same lock as inDab. */
  readonly inAdsb?: boolean;
  /** ms since the last ADS-B report while held (0 when not in ADS-B) — and letting a lapsed hold go. */
  adsbSilentMs?(): number;
  adsbForget?(): void;
  /** ★★ V12 COMING BACK TO A WHOLE-RADIO MODE (wholeModeResume.ts): when the open spectrum socket opened (0 = none open
   *  or paused), the last report of a mode, the ASK for a mode the server left while we were away (false = could not be
   *  asked), and letting a hold go without telling the server. VibeServer only. */
  spectrumOpenSince?(): number;
  /** ★★ V12 HELD SESSION: how long the server holds our place if the phone suspends us, and when a hard limit ends that
   *  sooner (hardAt, Date.now() ms; 0 = none). null until the server has said — an older server never does. */
  sessionHoldTerms?(): { holdS: number; hardAt: number } | null;
  wholeReportAt?(kind: 'adsb' | 'ndb' | 'ism' | 'ais'): number;
  modeResume?(kind: 'adsb' | 'ndb' | 'ism' | 'ais'): boolean;
  wholeForget?(kind: 'adsb' | 'ndb' | 'ism' | 'ais'): void;
  /** ★ V12 ISM on a VibeServer (docs/v12/ISM-DECODER.md): the whole radio to an ISM band, sensors decoded on the server.
   *  No band = where ISM last was, else the server's landing band; `step` ±1 moves one band (clamped); `hz` puts the
   *  capture on an exact frequency. Tune/zoom are refused while it runs, as in ADS-B. */
  ism?(on: boolean, o?: { band?: string; step?: number; hz?: number }): void;
  /** True while the receiver is in ISM. */
  readonly inIsm?: boolean;
  /** ★ V12 NDB on a VibeServer (docs/v12/NDB-SKIMMER.md): the whole radio to the LF beacon band, every beacon skimmed on
   *  the server; tune/mode/zoom are ignored while it runs, as in ADS-B. Find / stats ask the server's published list. */
  ndb?(on: boolean): void;
  ndbFind?(q: string, limit?: number): void;
  ndbStats?(): void;
  /** ★ V12: the owner confirms / rejects / forgets a "Suspected …" beacon (owner-only on the server). */
  ndbConfirm?(act: 'confirm' | 'reject' | 'forget', ident: string, hz: number, airfield: string): void;
  /** True while the receiver is in NDB. */
  readonly inNdb?: boolean;
  /** ★ V12 AIS on a VibeServer (docs/v12/AIS-APRS.md): the whole radio to 162.000 MHz, both AIS channels decoded on the
   *  server; tune/zoom/mode are refused while it runs. `aisTrail` asks for one ship's track (answered by onAisTrail). */
  /** ★★★ beta96 `band` 'ais+dsc' = the maritime combination (AIS + DSC channel 70), where the capability says `aisDsc`. */
  ais?(on: boolean, band?: string): void;
  aisTrail?(mmsi: number): void;
  /** True while the receiver is in AIS. */
  readonly inAis?: boolean;

  /**
   * ★★ Carry an admin credential on every socket this backend opens.
   *
   * ★★★ DECLARED HERE SO THE COMPILER CHECKS THE CALL. SDRScreen called this for weeks as
   *     `(c as any).setAdminAuth?.(…)` against a method that did not exist — and optional chaining
   *     on an `any` is silence, not an error, so an owner unlocking at the radio picker was still
   *     refused by a full radio (2026-08-13). Optional because Kiwi and OWRX have no such concept;
   *     typed, so a rename or a typo fails the build instead of quietly doing nothing.
   */
  setAdminAuth?(q: string): void;

  // ── Broadcast-FM treatments (VibeServer 3.1) ────────────────────────────────────────────────
  // ★★★ DECLARED HERE, AND TYPED, so a rename fails the BUILD. The `(c as any).setAdminAuth?.()`
  //     lesson: an `any` cast plus optional chaining makes a missing method indistinguishable from
  //     a working one — not an error, not a warning, just nothing happening for ever.
  // ★ Optional because only VibeServer has them: a Kiwi, an OWRX or an FM-DX backend has no such
  //   DSP, and the UI hides the controls rather than offering ones that cannot work.
  setWeakProc?(on: boolean): void;
  setIms?(on: boolean): void;
  /** ★ TEF-style automatic demodulator bandwidth (FM broadcast only). SERVER-WIDE, unlike the four
   *  above: it changes the demodulator rather than one listener's processing. */
  setAutoBw?(on: boolean): void;
  /** ★ The tuner's IF filter: -1 = auto (follows zoom), 0 = wide, else Hz. RTL only. */
  setTunerBandwidth?(hz: number): void;
  setCeq?(on: boolean): void;
  setNoiseBlanker?(on: boolean): void;

}

/** A DAB programme (audio service) within the tuned ensemble. */
export interface DabProgramme { id: number; name: string; }

/**
 * Live station metadata decoded by the backend — RDS on broadcast FM and the
 * DAB ensemble/programme labels. Normalised so the UI shows ONE station name
 * uniformly, whether it came from RDS, DAB, or a bookmark match.
 */
export interface StationMeta {
  /** WFM RDS programme service (station) name, or the selected DAB programme. */
  stationName?: string;
  /** WFM RDS radiotext (scrolling now-playing/info), if any. */
  text?: string;
  /** DAB ensemble (multiplex) label. */
  ensemble?: string;
  /** DAB programmes in the ensemble — drives the programme picker. */
  programmes?: DabProgramme[];
  /** Short source tag for the UI badge (e.g. 'RDS', 'DMR') — live server data. */
  badge?: string;
  /** WFM stereo pilot detected (V4 local hardware) — drives the stereo icon. */
  stereo?: boolean;
  /** RDS PI code (hex, e.g. 'C712') — station identity for logo/country lookup. */
  pi?: string;
  /** ISO country (RDS ECC-derived, or receiver-location fallback) — flag + logo. */
  countryIso?: string;
  /** RDS Extended Country Code (group 1A), when the station sends one — the RadioDNS GCC. */
  ecc?: number;
  /** ★★ The station strip's TP · TA · AF annunciators (2026-10-02). PRESENT only when this backend can
   *  light them (a VibeServer from B17, which sends tp/ta/af on every RDS line) — absent = draw no
   *  cluster at all, never a permanently dark one. `af` = the station lists alternative frequencies. */
  rdsFlags?: { tp: boolean; ta: boolean; af: boolean };
  /** ★★ 12-12 RadioVIS for this FM station, relayed by a VibeServer (the broadcaster's picture + text, from the internet). */
  prog?: { img: string; text: string };
  /** ★ 12-20 RDS programme type in words, as OpenWebRX sends it (`prog_type`). */
  pty?: string;
}

/** Additive callbacks for v3 backends — UI ignores when absent. */
export interface BackendCallbacks extends SDRCallbacks {
  /** Direct S-meter reading in dBm (Kiwi: every SND header; OWRX: smeter msgs). */
  onSMeter?: (rssiDbm: number) => void;
  /** OWRX: profile list arrived/changed. */
  onProfiles?: (list: ProfileInfo[]) => void;
  /** OWRX: per-SDR usage, keyed by sdrId (the `sdrId|profileId` prefix). name =
   *  the SDR's display name; inUse = an active source (live user or background
   *  task) is on it (from /status.json polling). Lets the profile picker group
   *  by SDR and badge in-use SDRs so a user doesn't disturb another user. */
  onSdrUsage?: (sdrs: Record<string, { name: string; inUse: boolean; activeProfileId?: string }>) => void;
  /** OWRX: live user count (the WS `clients` broadcast = real connected users,
   *  NOT background tasks). Pairs with onSdrUsage so the user can tell whether an
   *  in-use SDR has real listeners before switching its profile. */
  onClients?: (count: number) => void;
  /** ★★★ OWRX SAYING WHY IT REFUSED SOMETHING — `{"type":"log_message","value":"…"}`.
   *
   *  This is how the server explains itself, and nothing read it. The one that matters most is
   *  "This profile is locked, keeping current profile." — sent when a locked profile is selected
   *  without the magic key, alongside a resetSdr() that snaps the picker back. Without this the
   *  profile visibly bounced back and the app said nothing, which is the same fault as the
   *  VibeServer refusals (`notice.why`) read by no client: THE SERVER EXPLAINS ITSELF AND WE
   *  THROW IT AWAY. Third instance found today; it is worth looking for a fourth.
   *  ★ Not onError — that path is for terminal CONNECTION failures and retries the socket. A
   *    refusal is neither: the receiver is working and is telling you about the thing you asked. */
  onLogMessage?: (text: string) => void;
  /** ★★★ WHAT THIS SERVER ACTUALLY HAS — the slugs from UberSDR's `/api/extensions`.
   *
   *  We never asked. The decoder row is a hardcoded list, so we simultaneously offered decoders a
   *  receiver does not run (press it, nothing happens — a dead control) and hid ones it does.
   *  Stuart, 2026-09-13: "we need to ask what the server have and present viewers and options for
   *  whatever we can."
   *  ★ The names are THEIRS, so the mapping lives at the point of use: our `rtty` is their `fsk`,
   *    our `time` is their `clock`. Everything else matches.
   *  ★ Empty or never-called means "could not ask" — and that must keep today's behaviour rather
   *    than hiding every decoder, so the UI treats an unknown list as "offer them all". */
  onExtensions?: (slugs: string[]) => void;
  /** OWRX: an inbound chat message (server broadcasts incl. our own echo). */
  onChatMessage?: (name: string, text: string, color?: string) => void;
  /** OWRX: whether the server has chat enabled (config `allow_chat`). */
  onChatEnabled?: (enabled: boolean) => void;
  /** OWRX: server software name (OpenWebRX / OpenWebRX+) + version, for the menu. */
  onServerInfo?: (info: { name: string; version: string }) => void;
  /** OWRX: server's available demodulators — gate the mode picker to these. */
  onModes?: (list: BackendMode[]) => void;
  /** OWRX: live RDS (FM) / DAB station metadata. Cleared with empty fields. */
  onMetadata?: (meta: StationMeta) => void;
  /** FM-DX: whole-state telemetry per `/text` frame (freq, sig, RDS, txInfo, AF,
   *  users). Drives the tuner screen; supersedes onMetadata for that backend. */
  onFmdxState?: (state: FmdxState) => void;
  /** FM-DX: one-shot server capabilities (antennas, bw switch) from /static_data. */
  onFmdxInfo?: (info: FmdxServerInfo) => void;
  /** UberSDR: a spectrum recovery is in flight — the socket has been torn down and
   *  the first frame on its replacement has not arrived yet. The WATCH needs this:
   *  from the wrist, a phone healing its server link and a phone that has died look
   *  identical, and only the phone knows which it is. */
  onReconnecting?: (busy: boolean) => void;
  /** OWRX: the WS closed UNEXPECTEDLY (server crash/restart — common on OWRX),
   *  as opposed to a user pause/navigation. The UI keeps the session alive and
   *  shows a "server stopped responding" prompt instead of silently dropping.
   *  ★ `reason` is what the socket actually said (GitHub #52 — it used to be thrown away), and
   *    `neverConnected` = the server never answered the handshake, so the UI must not claim it
   *    "stopped" responding. */
  onServerLost?: (reason?: string, neverConnected?: boolean) => void;
  /** Kiwi: the receiver is full (all channels in use) — `MSG too_busy`. Distinct
   *  from onServerLost so the UI can say "server full, try another". */
  onServerBusy?: () => void;
  /** The receiver's own longitude, if the server advertises it (OWRX /status.json
   *  receiver.gps.lon). Drives the ITU region (MW 9/10 kHz) for custom/OWRX hosts
   *  that don't come through the directory with a known longitude. */
  /** Broadcast FM is in stereo, from a server that does not say so itself (OpenWebRX, judged from the sound). */
  onFmStereo?: (on: boolean) => void;
  onReceiverLon?: (lon: number, lat?: number) => void;   // ★ 12-20 with the latitude: the receiver's time zone (zoneForCoord.ts)
  /** Full receiver lat/lon (Kiwi `gps=(lat,lon)`) — drives FT8 spot distances and
   *  the on-device-decoder map for Local/Kiwi. */
  onReceiverLoc?: (lat: number, lon: number) => void;
  /** The receiver's own NAME and where it is, from a server that publishes them on a status page
   *  (Kiwi /status `name=` `loc=`, OWRX /status.json `receiver.name/location`) — the top-right badge
   *  UberSDR, FM-DX and VibeServer already fill (MacHa's request). Sent once per connection. */
  onReceiverIdent?: (ident: { name: string; location?: string }) => void;
  /** OWRX: server bookmarks + dial-frequency markers arrive over the WS (no REST
   *  endpoint like UberSDR). Feeds the VTS station readout + the search bar. */
  onBookmarks?: (list: { name: string; frequency: number; mode?: string; repeater?: boolean }[]) => void;
  /** OWRX: server-side secondary-decoder image output (SSTV/Fax). The server
   *  decodes and streams scanlines; the UI just paints them on the decoder
   *  canvas — SSTV pixels are RGB triplets, Fax pixels are greyscale bytes. */
  onDecoderImage?: (ev:
    | { phase: 'start'; kind: 'sstv' | 'fax'; width: number; height: number }
    | { phase: 'line';  kind: 'sstv' | 'fax'; line: number; width: number; pixels: Uint8Array }
    | { phase: 'done';  kind: 'sstv' | 'fax' }) => void;
  /** OWRX: server-side TEXT-decoder output (Packet/POCSAG/FLEX/DSC/ISM/HFDL/
   *  ACARS/ADSB/WSJT…), one formatted line per record. `replace` true = a live
   *  snapshot (ADS-B list) that supersedes the previous block rather than appends. */
  onDecoderText?: (line: string, replace?: boolean) => void;

  /** OWRX ADS-B: the live aircraft table, STRUCTURED.
   *
   *  The same records also become a text blob for the decoder panel — but flattening
   *  them to text on arrival is why nothing else in the app could ever use them. The
   *  server sends a rich record (registration country, altitude, speed, vertical
   *  rate, position, squawk); keep it. */
  onAircraft?: (list: Aircraft[]) => void;
  /** OWRX: the server/profile's own preset DSP defaults (config `initial_squelch_level`
   *  / `initial_nr_level`), pushed on connect and every profile switch. The adapter
   *  has already applied them to the demod; this just lets the UI sliders reflect the
   *  server's preset (e.g. an NFM 2 m profile that ships with a −65 dB squelch). A
   *  field is omitted when the server doesn't preset it. squelchDb −150 = off;
   *  nrThreshold 0 (with nrEnabled false) = NR off. */
  onServerDspDefaults?: (d: { squelchDb?: number; nrEnabled?: boolean; nrThreshold?: number }) => void;
}

export type { SDRStatus, SDRMode, SDRCallbacks };
