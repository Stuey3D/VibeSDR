import { normLandingLinks, normLandingWhere } from '../utils/landingLinks';   // ★★ V12 beta98
import { NativeModules, Platform } from 'react-native';
import { loadActiveEibi } from './eibi';
import { getUserLocation } from './instancesApi';
import { getServerName, PUBLIC_NAME_KEY } from './rtlTcpServer';
import { latLonToGrid, gridToLatLon, gridCentre } from './grid';
import type { ServerBookmark } from './stations';
import { bookmarkPassband, parseBookmarksAny } from './userBookmarks';
import AsyncStorage from '@react-native-async-storage/async-storage';
import type { AndroidConnectedRadio } from './androidIcom';
import type { RateGuardState } from './rateGuard';
import { FM_DEFAULTS, fmDefaultsKeys, type FmDefaults } from './fmDefaults';
import { RSP_DEFAULTS, rspConfigKeys, type RspCard } from './rspCard';

// VibeServer: share this device's USB dongle with server-side DSP (compressed
// audio + waterfall over a WebSocket, ~25x lighter than raw RTL-TCP IQ). The
// heavy lifting is the SAME shim used for local listening — here it's LAN-bound
// and silent on the serving phone, so the single client slot goes to the one
// remote VibeSDR. Android-only (only Android owns the local USB dongle).

const Local: any = (NativeModules as any).VibeLocalSDR;

export const vibeServerSupported =
  Platform.OS === 'android' && !!Local?.startVibeServer;

export { FPS_TIERS, DEFAULT_FPS_TIER, fpsForTier, type FpsTier } from './fpsTiers';

// Optional demod-bandwidth cap (server-side), for low-end hosts / slow networks.
// 0 = no cap (client gets the full control set).
export type VibeServerConfig = {
  name: string;
  centerFreq?: number;
  sampleRate?: number;
  mode?: string;
  pin: string;              // '' = open access (no PIN)
  maxBandwidthHz?: number;  // 0 = no cap
  maxFftRate?: number;      // 0 = server default (20 fps)
  compressAudio?: boolean;
  /** ★ Admin password — gates CONTROL (bias-T, direct sampling, calibration), NOT access.
   *  Separate from the listening PIN: a public receiver can welcome every listener and still
   *  refuse a visitor putting DC on the feedline. Empty = nothing protected. */
  adminPassword?: string;
  /** ★★★ b101 the owner emptied the admin password field on purpose — the only empty the server accepts. */
  adminPasswordCleared?: boolean;
  /** 0 = off, 1 = listener's choice, 2 = compatibility fallback only.
   *  ★ Loopback is OUTSIDE this setting entirely — it rations the owner's uplink. */
  uncompressedAudio?: 0 | 1 | 2;
  /** ★ Per-listener time limit, MINUTES. 0 = unlimited (default, and right for a private
   *  receiver). Loopback and admin sessions are exempt; an expired listener is held on a short
   *  cooldown, without which their client would simply reconnect and carry on. */
  sessionLimitMin?: number;  // default true
  /** Serve the browser client at GET /. Off = only the VibeSDR app can connect,
   *  so a stranger can't stumble in from a URL. Default true. */
  webServer?: boolean;
  /** Pin the capture rate: clients cannot change it, and their picker is hidden.
   *  0 (the default) = client-controlled, as on the RTL-TCP server. */
  lockedRate?: number;
  /** ★★ beta96 the address on this network ('' = made from the name) — VibeServerBoot.mdnsName. */
  mdnsName?: string;
  /** mDNS advertise. Passed to native only so a crash-restored server re-advertises. */
  advertise?: boolean;
  /** Rebuild the server if the app process dies under it. Default true. */
  autoRestore?: boolean;
  /** ★★★ ADVANCED MODE — the management surface. NOT "Full": the Mac and the Pi serve several
   *  radios behind a front door, and a phone serves ONE (it cannot power three over OTG), so
   *  calling it Full would promise a parity it cannot deliver (Stuart, 2026-08-12).
   *  ★ It adds no process and no port. Everything below is applied to the radio already running. */
  advanced?: boolean;
  /** Listeners sharing one radio. 1 = single occupant, the Simple-mode behaviour. */
  maxUsers?: number;

  // ── The rest of the server's settings ──────────────────────────────────────────────────────
  // ★★★ THE PHONE RUNS THE SAME SERVER, ONE RADIO AT A TIME (Stuart, 2026-08-19: "functionally
  //     identical to the main server app just with only one radio at a time and the setup done on
  //     the phone rather than a web gui/tui"). Everything below already worked in the engine and
  //     was reachable only from the desktop binary — the phone simply had no way to ask.

  /** The time limit is a GUARANTEE rather than a deadline: kept past its time until someone waits.
   *  ★ Absent/false = hard, which is what a limit has always meant here. */
  sessionLimitSoft?: boolean;
  /** ★★ Ask before tuning on a shared dial — a newcomer asks in chat first (docs/TUNING-ETIQUETTE.md). Off by default. */
  askBeforeTuning?: boolean;
  /** Minutes with NO interaction before a listener is asked "still listening?", then released.
   *  0 = off (the default). The server clamps to a 15-minute floor, and a listener watching a
   *  decoder is never interrupted. Shared radios only. */
  idleKickMin?: number;
  /** ★★★ THE CAPTURED WINDOW, in Hz — what makes shared listening possible: everyone gets a slice
   *  of ONE window, so the centre must not move. 0 = follows the listener, which is the only
   *  behaviour the phone has ever had and is right for a single occupant who retunes the radio
   *  itself. Meaningless the moment several people share it. */
  lockedCentre?: number;
  /** Real bins at deep zoom instead of interpolation. Without it a shared, locked receiver goes
   *  blocky the moment anybody zooms, which is the whole point of the mode. */
  zoomSpectrum?: boolean;
  /** ★★★ b101-setup-parity the Setup page's Hide DC spike (display only; default ON), a shared dial's per-listener extras
   *  (default ON) and DAB own station per listener (-1 the benchmark's rule, 0 off, 1 on). VibeServerBoot applies all three. */
  dcRepair?: boolean;
  sharedExtras?: boolean;
  dabOwnStation?: number;
  /** Draw the landing page's 24-hour spectrogram from this radio. Not available when the radio
   *  powers down while idle — it cannot picture a band it is not listening to. */
  spectrogram?: boolean;
  /** The spectrum slowdown when nobody is looking. CPU and uplink, not the radio. */
  /** ★ RAW IQ OUT: 0 off, 1 local network only, 2 local and public (through the tunnel, via the
   *  VibeIQ bridge). Never on a shared dial — the server refuses it there. */
  rawIq?: number;
  /** How many raw IQ streams at once. 0 = the server's default (1 on a phone). */
  rawIqMax?: number;
  /** ★ How many decoders the server runs at once (RTTY, WEFAX, SSTV, time, FT8). 0 = the default for
   *  this device; the benchmark recommends a measured figure. See vibe_decoder_host.h. */
  decoderMax?: number;
  /** ★ V12 the RTTY skimmer's search workers (vibeserver.json "rttySkimWorkers"); 0 / absent = this device's default. */
  rttySkimWorkers?: number;
  /** Seconds after the last listener before the capture parks to save power. The device stays
   *  CLAIMED so it restarts instantly.
   *  ★ NOT the Linux "release to another program": Android's permission model means nothing else
   *    can pick the dongle up anyway, so releasing would cost the restart and buy nothing. */
  idleGraceSec?: number;
  /** ★★★ b101 ALWAYS ON: the capture is never parked with nobody listening (the screen's "Power down the radio" off, the
   *  Setup page's "Let go after: Never"). idleGraceSec keeps its other meanings — the mode-leave wait, the held session. */
  alwaysOn?: boolean;
  /** What is bolted to this radio, and which of the eleven icons to draw beside it. */
  antenna?: string;
  antennaIcon?: string;
  /** ★ What the aerial covers / filters fitted — the shared text format (utils/antennaBands.ts), 2026-10-09. */
  antennaRanges?: string;
  antennaFilters?: string;
  /** ★ The external antenna switch (JSON), the per-band aerial list (names) and the owner's lock — services/antennaSwitch.ts. */
  antennaSwitch?: string;
  antennaMap?: string;
  /** ★ V12 the owner's names for the radio's own ports — a JSON object as a string ({"RX2":"Discone"}). */
  antennaNames?: string;
  /** ★★ b101 the Antenna ports card (coverage per port, preference order, auto) — JSON as a string; the engine's setAntennaPorts. */
  antennaPorts?: string;
  antennaLocked?: boolean;
  /** The owner's standing message on the landing screen, and an optional link.
   *  ★ NOT the transient maintenance notice: this one stays up. http/https only — the server
   *    drops anything else. */
  landingMessage?: string;
  landingLinkUrl?: string;
  landingLinkLabel?: string;
  /** Where listeners may tune. Block always wins over allow. */
  allowRanges?: string;
  blockRanges?: string;
  /** Modes and decoders the owner has switched off, comma separated (e.g. "dab,wfm"). */
  blockedModes?: string;
  /** ★★★ A DAB STATION AS THE LANDING (2026-09-28): Band III block index (-1 = none — the landing
   *  frequency applies), the service SId (0 = the block only) and its label. Ignored by the server
   *  when "dab" is in blockedModes, or when the radio cannot reach a multiplex. */
  landingDabChannel?: number;
  landingDabSid?: number;
  landingDabService?: string;
  /** ★★ V12: ADS-B AS THE LANDING — a new listener goes straight to the aircraft map; the landing frequency stays the
   *  fallback (EXIT ADS-B goes there). Beats a DAB landing. adsbKeepRunning (only with it): the radio sits in ADS-B
   *  whenever nobody is connected, so the aircraft list is warm — continuous CPU, and the idle radio is ADS-B's. Both
   *  ignored by the server where ADS-B cannot run on the radio. */
  landingAdsb?: boolean;
  adsbKeepRunning?: boolean;
  /** ★★★ beta96 THE LANDING MAP (vibe_keep_store.h): "avmar" | "", the mode(s) it opens in ("vdl2" | "vdl2,acars" | "adsb" |
   *  "ais" | "vor") and keep-running. The engine reads them off the config (vsMapFromConfigJson); the ADS-B case is mirrored
   *  into landingAdsb / adsbKeepRunning above. */
  landingMap?: string;
  landingModes?: string;
  mapKeep?: boolean;
  /** ★★★ beta96 the single-mode radio ('' / 'general' = General; else the token — vibe_keep_store.h singleOk). */
  singleMode?: string;
  /** ★★★ beta96 b96-bgsplit the BACKGROUND choice ('' = manual background decoding; else a whole-radio mode token, e.g.
   *  "ais", "aisdsc", "adsb", "vdl2", "ism:868") — separate from the landing (vsMapFromConfigJson reads it off the config). */
  bgMode?: string;
  /** ★★ The owner's Broadcast FM defaults + REMEMBER / RETURN (vibe_fm_defaults.h). Sent to the engine as its config's
   *  flat fm* keys; absent = the engine's defaults (de-emphasis by region, NR off, the rest on, RETURN). */
  fmDefaults?: FmDefaults;
  /** ★ The radio's display name ("SDR display name"). '' = the name from the USB port. */
  radioLabel?: string;
  /** ★ The rate switch: "change the sample rate when a mode needs it" — DAB 2.048 MS/s, ADS-B 2.4 — the base rate
   *  back when the mode ends. Off: a mode is offered only if the rate already suffices. Key kept from the DAB-only days. */
  dabRateBoost?: boolean;
  /** ★★ V12 VFO A/B — the owner's switch: 1 (default) listeners may add a VFO B, 0 not. VibeServerBoot reads cfg "vfoB". */
  vfoB?: number;
  /** ★★ ADS-B at 2.56 MS/s on an RTL — its own switch, not tied to dabRateBoost. Never the default. */
  adsb256?: boolean;
  /** ★★ V12 ISM at 2.56 MS/s on an RTL — its own switch, never the default. VibeServerBoot reads cfg "ism256". */
  ism256?: boolean;
  /** ★★★ V12 BACKGROUND DECODING — this radio's profiles as ONE JSON string, exactly RadioConfig::bgDecode
   *  (vibe_bgdecode_config.h parse/toJson; services/bgDecode.ts writes it). '' = none — off, as before it existed. */
  bgDecode?: string;
  /** ★★★ V12 THE IDLE DX SCANNER — exactly RadioConfig::dxScan's JSON (vibe_dxscan.h parseConfig). '' = off. */
  dxScan?: string;
  /** ★★ V12 beta96 SHARE ADS-B WITH FLIGHT TRACKERS — exactly RadioConfig::adsbFeed's JSON (vibe_beast.h parseConfig). '' = off. */
  adsbFeed?: string;
  /** ★★ V12 beta96 SERVER-LEVEL AIRCRAFT FEED SOURCES — exactly ServerConfig::aircraftFeeds' JSON list (vibe_feeds.h). '' = none. */
  aircraftFeeds?: string;
  /** ★★ V12 beta96 the standalone AIR & SEA map's limits (vibe_airsea_viewers.h): viewers at once (0 = no limit), minutes each (0 = none). */
  mapViewers?: number;
  mapTimeMin?: number;
  /** ★★ b101 LIVE NOW's limit (vibe_gallery_live.h): viewers at once across the server (0 = no limit; default 10). */
  galleryLiveViewers?: number;
  /** ★★★ b101 (audit 12-05) THE OWNER'S HEAT RULE (vibe_thermal.h — the Setup page's "Reduce Decoder Load when system gets
   *  warm"): on / off (default OFF) and the temperature it triggers at (40–125 °C, default 90). VibeServerBoot: setHeatRule. */
  heatShed?: boolean;
  heatShedC?: number;
  /** ★★ V12 THE GALLERY — the owner's size in MB (0 keeps nothing; default 100), may everyone see it (default yes), are
   *  listeners' own decodes kept too (default yes). The Setup page's galleryMb / galleryPublic / gallerySaveLive. */
  galleryMb?: number;
  galleryPublic?: boolean;
  gallerySaveLive?: boolean;
  /** ★★ V12 beta94 THE COMMUNITY MAP (vibe_community.h): the owner's "Share to the VibeSDR community map" (default OFF). */
  communityMap?: boolean;
  /** ★★ V12 beta98 maps + gallery on the landing screen / the directory (vibe_landing_viewers.h, utils/landingLinks.ts):
   *  'off' | 'maps' | 'maps+gallery' (default), and 'landing' (default) | 'landing+directory'. */
  landingLinks?: string;
  landingLinksWhere?: string;
  /** …and the modes the owner leaves out of it (comma-separated layer words; '' = every mode the server runs). */
  communityOff?: string;
  /** ★★ V12 beta90 PSK Reporter: the owner's switch (default off), the receiver callsign (required), the antenna text
   *  ("" = the radio's port name), "Also send WSPR spots to WSPRnet" (default off); and the DMR ID lookup (default off). */
  pskrOn?: boolean;
  pskrCall?: string;
  pskrAntenna?: string;
  wsprnetOn?: boolean;
  /** ★ WSPRnet's own callsign — '' = the PSK Reporter name when that is a callsign (vibe_spot_report.h wsprCallOf). */
  wsprnetCall?: string;
  /** ★★ 12-10 PSK Reporter's own 24 h totals, fetched hourly for the gallery's PSK REPORTER tab (default off). */
  pskrStatsOn?: boolean;
  dmrIdLookup?: boolean;
  /** ★★ V12 VibeAGC for SDRplay — 0 automatic (on with the OpenRSP driver), 1 on, 2 off (RadioConfig::rspVibeAgc). */
  rspVibeAgc?: number;
  /** ★ The wide impulse blanker on the whole capture: 0 off, 1 auto below 30 MHz (default), 2 on (RadioConfig::nbWide). */
  nbWide?: number;
  /** ★★★ The SDRplay card (services/rspCard.ts) — sent as RadioConfig's flat keys; absent = the defaults. RSP only. */
  rsp?: RspCard;
  /** ★★ The Airspy HF+'s calibration, parts per billion (0 = the radio's own). HF+ only. */
  ppb?: number;
  /** Per-band gain ceilings ("all:250,fm:150"), the gain to return to when everyone leaves
   *  (-1 = leave alone), and whether the AGC is locked on. */
  gainLimits?: string;
  restGain?: number;
  agcLock?: boolean;
  /** ★★ WHICH BANDS ARE FIXED at their ceiling rather than limited by it — per band, so FM can be
   *  held at one figure while HF stays adjustable under a ceiling. An "all" rule locks the radio. */
  gainLocks?: string;
  /** ★★ HackRF only, and only while locked: the LNA's share of that band's total, 0-100. A total
   *  does not determine two stages, so a ceiling is enough to limit with and not to SET with. */
  gainSplits?: string;
  /** ★★ Airspy R2 / Mini only: the preset curve each limited band is held on ("fm:1") — 0 =
   *  Linearity, 1 = Sensitivity. Its gainLimits figure is then a POSITION x 10 on that curve, and
   *  Free mode / the manual stages are refused there. See vibe_airspy_limit.h. */
  gainCurves?: string;
  /** ★★★ THE TUNER'S IF FILTER, PER BAND, in kHz ("fm:1400"; 99999 = as wide as the capture) — the
   *  setup page's "IF filter for this band", read natively as ifBwLimits (VibeServerBoot → setGainLimits'
   *  ifCsv). RTL-SDR only: it is the R820T's own filter. Unlocked it is a ceiling the auto filter still
   *  narrows under; with the band's lock it is the width, fixed. Absent/'' = automatic, as before. */
  ifBwLimits?: string;
  /** ★★ The sample rate is PINNED rather than capped — listeners get no rate picker at all. On a
   *  shared dial one listener narrowing the window narrows it for everybody. */
  rateLock?: boolean;
  /** ★ RTL gain automation. Protection defaults ON (it can only prevent clipping); the AGC defaults
   *  OFF, because it may raise the gain above the owner's figure. See VibeServerBoot. */
  rtlAgc?: boolean;
  /** ★ RTL only: the tuner's IF filter is held SELECTIVE — about 60 % of the sample rate
   *  (1.2 MHz at 2.048 MS/s), so neighbouring transmitters stay out of the mixer.
   *  ★★ The name is historical: it once meant "the filter follows the zoom", and it stopped
   *  meaning that on 2026-09-27 — the width is fixed now and the view does not move it. Worth
   *  19 dB of SNR on a V4, measured at unchanged gain. False = wide open, i.e. the whole capture
   *  reaches the mixer, which only suits a full-rate raw IQ recording.
   *  ✗ Do not "correct" this to the old wording from the field name. */
  tunerBwAuto?: boolean;
  /** Reverse proxies whose X-Forwarded-For we believe — required behind a tunnel, or every
   *  visitor arrives as 127.0.0.1 and the limits and ban list cannot tell anyone apart. */
  trustedProxies?: string;
  /** ★ False lets one address hold several radios — see the server screen. Default true. */
  oneRadioPerIp?: boolean;

  /* ★★★ THE FRONT END — DECLARED AND FORWARDED, WHICH IT WAS NOT (2026-09-20). ServerModeScreen has
   *  been setting every one of these on the object it passes to startVibeServer(), and this type did
   *  not name them, so nothing complained — and the forwarding below did not copy them either. The
   *  native side stores the map it is GIVEN, verbatim, as the server's config JSON (VibeLocalSdrModule:
   *  `JSONObject(opts.toHashMap())`), and VibeServerBoot reads ppm / directSampling / converter back
   *  out of that same JSON. Absent in, absent out: an Android server owner could set frequency
   *  correction, direct sampling or a converter and NONE of it reached the radio, then or after a
   *  reboot. TypeScript only reports the FIRST unknown property of an object literal, which is why
   *  this read as one stray field rather than seven.
   *  ★ Exactly the shape AGENTS.md warns about: written, never read, and silent about it. */
  /** ★ DAB whole-multiplex label scan: 1 on, 0 off, -1 "decide from the measurement". Read
   *  natively as setDabScanLabels. */
  dabScanLabels?: number;
  /** ★★ Pause the radio below this battery percentage, and resume above `batteryResumeAt` — the
   *  phone-server settings, read natively by VibeServerBoot (setBatteryPolicy). 0 = never pause.
   *  ★ Undeclared until 2026-09-22, like `rawIqLanMaxHz` below: both were being sent and both were
   *    being read, and neither was named here. They surfaced the moment a NEW field made this
   *    literal check properly — which is the trap the note further down already describes, that
   *    TypeScript reports only the FIRST unknown property of an object literal. */
  batteryPauseAt?: number;
  batteryResumeAt?: number;
  /** ★★★ KEEP RADIO ALIVE (Android, 2026-10-06): a running server waits for its radio however long it is away
   *  and takes it back the moment it attaches, and never releases it while serving. Absent = this device's
   *  default (ON on a TV or TV box) — read natively by VibeServerBoot.keepRadioAlive. */
  keepRadioAlive?: boolean;
  /** ★ Raw-IQ span cap for LAN listeners, Hz. 0 = the general `rawIqMax`. */
  rawIqLanMaxHz?: number;
  /** Crystal correction in ppm. Absent = leave the radio alone. */
  ppm?: number;
  /** ★ DC on the feedline for a powered aerial. Absent = leave the radio alone (a radio with none). */
  biasT?: boolean;
  /** ★★★ AN ICOM, RECEIVE ONLY (docs/ICOM-SUPPORT-PLAN.md Phase 4) — the five settings Android's server reads
   *  (VibeIcom.prepareStart), in the Linux config's names: the radio's CI-V USB baud, its CI-V address (0 = the
   *  radio's own), the scope's sweep speed (0 fast, 1 mid, 2 slow), "only I may tune this radio" (icomTuneLock, default OFF since 2026-11-04), "power on the radio over CI-V" (icomPowerOn, default OFF) and
   *  whether listeners may change its RF settings. Read only when the radio IS an Icom; sent at definite values on
   *  every start so a crash-restore brings the radio back as the owner set it. */
  icomBaud?: number;
  icomCiv?: number;
  icomScopeSpeed?: number;
  icomTuneLock?: boolean;
  icomRfOpen?: boolean;
  icomPowerOn?: boolean;
  /** "Automatically power off the radio when not in use" (default ON; needs icomPowerOn) and "How long after the last
   *  user leaves" in minutes (0 Instant, 1, 5, 10, 15, 30, 60; default 5). */
  icomAutoOff?: boolean;
  icomOffDelayMin?: number;
  /** ★★ b104 A TEF6686's own (VibeTef.prepareStart): FM de-emphasis 50 | 75 | 0 µs (unset = the phone's region: 75 in
   *  the Americas and South Korea) and the RF AGC threshold 0–3 (-1 = leave the receiver's own). Read only for a TEF. */
  tefDeemph?: number;
  tefAgc?: number;
  /** Manual direct sampling: 0 off, 1 I branch, 2 Q branch. */
  directSampling?: number;
  /** ★ Switch direct sampling on by itself below `directSamplingBelowHz` — the owner's choice, and
   *  the reason a listener can reach HF and below at all on an unmodified RTL. */
  autoDirectSampling?: boolean;
  directSamplingBelowHz?: number;
  /** ★ A converter in front of the radio. NEGATIVE for an up-converter, positive for a down-converter
   *  — the sign the setup page stores (vibe_setup_page.h, convDown). */
  converterOffsetHz?: number;
  converterInputLoHz?: number;
  converterInputHiHz?: number;
  /* ★★ beta88 (every setting on the remote /setup page): three the engine does not read, carried so the phone's settings
   *  store (VibeRemoteSetup.kt) holds them for the page — the store is REPLACED by the config every Start sends. */
  /** "How will it be used?" — 'single' (one dial) or 'locked' (a locked range). The engine reads lockedCentre for it. */
  radioUse?: 'single' | 'locked';
  /** Where the receiver is, as the screen keeps it (LOC_KEY / LOCMODE_KEY / LOC_MOVING_KEY). */
  serverLocation?: { mode: 'off' | 'manual'; lat?: number; lon?: number; label?: string; moving: boolean };
  /** The vibesdr.net listing's public name (PUBLIC_NAME_KEY). */
  publicName?: string;
  /** ★★ b101 ON TOUR — the owner's "List it as On tour" switch (the directory also decides it by itself from the home
   *  place: VibeTunnel.setTour, directory/src/tour.js). For the remote page and the listing; the engine ignores it. */
  publicOnTour?: boolean;
};

export type VibeServerInfo = { ip: string; port: number; name: string };

export type VibeServerStatus = {
  running: boolean;
  client: boolean;
  clientAddr: string;
  specBytesPerSec: number;
  audioBytesPerSec: number;
  compressed: boolean;
  pinEnabled: boolean;
  fftRate: number;
  bandwidthHz: number;
  /** Capture sample rate the CLIENT currently has the server running at. Shown on
   *  the sharing screen so the host can SEE the server answering the client. */
  sampleRate: number;
  port: number;
  ip: string;
  /** Percent of ONE core used by the whole app (so >100 is possible and meaningful on a
   *  multi-core phone) — the same convention the DSP benchmarks use, so a reading here is
   *  directly comparable with the Pi figures. 0 = not measured. */
  cpu: number;
  cores: number;
  /** ★★ HOW MANY ARE LISTENING, from the shim's one authoritative counter — the same number the
   *  admin page and every picker use. `client` is derived from it, so the host's screen and the
   *  server can no longer hold different opinions about whether anybody is on. */
  listeners: number;
  maxUsers: number;
  /** ★★ What the owner has to do about the radio when only a hand on the cable will fix it ("The Airspy
   *  HF+ has stopped answering and needs unplugging and plugging back in …"); absent/empty = nothing to
   *  say. The engine's own sentence, the same one the admin page and every listener's banner show
   *  (2026-10-05). Android only; older builds never send it. */
  radioProblem?: string;
};

/**
 * ★★★ THE CONFIG AS THE NATIVE SIDE READS IT — one builder, for BOTH readers (2026-09-29).
 *  startVibeServer sends it to start a server; dabQuickScan sends it so the private scan engine runs the
 *  owner's radio exactly as a server would (bias-T, ppm, AGC, gain rules — see
 *  VibeServerBoot.privateScanConfig). Two copies of this list would be the hand-maintained-list fault
 *  this file already records, twice.
 */
export function nativeServerConfig(cfg: VibeServerConfig): Record<string, unknown> {
  return {
    name: cfg.name,
    centerFreq: cfg.centerFreq,
    sampleRate: cfg.sampleRate,
    mode: cfg.mode,
    pin: cfg.pin,
    maxBandwidthHz: cfg.maxBandwidthHz ?? 0,
    maxFftRate: cfg.maxFftRate ?? 0,
    compressAudio: cfg.compressAudio ?? true,
    adminPassword: cfg.adminPassword ?? '',
    // ★★★ b101 only beside an empty password the OWNER cleared — any other empty keeps the stored one (VibeConfigGuard)
    ...(cfg.adminPasswordCleared && !(cfg.adminPassword ?? '') ? { adminPasswordCleared: true } : {}),
    uncompressedAudio: cfg.uncompressedAudio ?? 0,
    sessionLimitMin: cfg.sessionLimitMin ?? 0,
    webServer: cfg.webServer ?? true,
    lockedRate: cfg.lockedRate ?? 0,
    advertise: cfg.advertise ?? true,
    mdnsName: (cfg.mdnsName ?? '').trim().slice(0, 63),   // ★★ beta96 VibeServerBoot.mdnsName ('' = from the name)
    autoRestore: cfg.autoRestore ?? true,
    advanced: cfg.advanced ?? false,
    maxUsers: cfg.maxUsers ?? 1,
    // ★ Every one of these is applied on EVERY start, including the crash-restore path, so a
    //   rebuilt server is the same server rather than one that quietly lost half its settings.
    sessionLimitSoft: cfg.sessionLimitSoft ?? false,
    askBeforeTuning: cfg.askBeforeTuning ?? false,
    idleKickMin: cfg.idleKickMin ?? 0,
    lockedCentre: cfg.lockedCentre ?? 0,
    dcRepair: cfg.dcRepair !== false,             // ★★★ b101-setup-parity absent = ON (setDcSpikeRepair)
    sharedExtras: cfg.sharedExtras !== false,     // ★★★ absent = ON (setSharedExtras)
    dabOwnStation: cfg.dabOwnStation === 0 || cfg.dabOwnStation === 1 ? cfg.dabOwnStation : -1,   // ★★★ (setDabOwnStation)
    zoomSpectrum: cfg.zoomSpectrum ?? true,   // ★ keep-sharp ON unless the benchmark grades it red (2026-10-29)
    spectrogram: cfg.spectrogram ?? false,
    rawIq: cfg.rawIq ?? 0,
    rawIqMax: cfg.rawIqMax ?? 0,
    decoderMax: cfg.decoderMax ?? 0,
    // ★ 300 s matches the desktop default. The radio parks; it is never handed away.
    idleGraceSec: cfg.idleGraceSec ?? 300,
    alwaysOn: cfg.alwaysOn ?? false,   // ★★★ b101
    antenna: cfg.antenna ?? '',
    antennaIcon: cfg.antennaIcon ?? '',
    // ★★ beta88: SENT AT LAST — VibeServerBoot has read both (setAntennaPortNames, setRttySkimWorkers) since V12, the
    //    screen has set both, and this list never carried them, so neither reached the engine: the hand-maintained-list
    //    fault this function's notes record, twice more. Found by check-remote-keys.mjs (every mirrored key must be here).
    antennaNames: cfg.antennaNames ?? '',
    antennaPorts: cfg.antennaPorts ?? '',
    rttySkimWorkers: Math.max(0, Math.min(8, Math.round(cfg.rttySkimWorkers ?? 0))),
    antennaRanges: cfg.antennaRanges ?? '',
    antennaFilters: cfg.antennaFilters ?? '',
    antennaSwitch: cfg.antennaSwitch ?? '',
    antennaMap: cfg.antennaMap ?? '',
    antennaLocked: cfg.antennaLocked ?? false,
    landingMessage: cfg.landingMessage ?? '',
    landingLinkUrl: cfg.landingLinkUrl ?? '',
    landingLinkLabel: cfg.landingLinkLabel ?? '',
    allowRanges: cfg.allowRanges ?? '',
    blockRanges: cfg.blockRanges ?? '',
    blockedModes: cfg.blockedModes ?? '',
    // ★ Sent on EVERY start (restore included), at a definite value — see VibeServerBoot.
    landingDabChannel: cfg.landingDabChannel ?? -1,
    landingDabSid: cfg.landingDabSid ?? 0,
    landingDabService: cfg.landingDabService ?? '',
    landingAdsb: cfg.landingAdsb === true,
    adsbKeepRunning: cfg.landingAdsb === true && cfg.adsbKeepRunning === true,
    // ★★★ beta96 on EVERY start at definite values (an absent key would leave a kept VDL2 of an earlier start in force)
    landingMap: (cfg.landingMap === 'avmar' || cfg.landingMap === 'amateur') && !!cfg.landingModes ? cfg.landingMap : '',
    landingModes: cfg.landingMap === 'avmar' || cfg.landingMap === 'amateur' ? (cfg.landingModes ?? '') : '',
    mapKeep: (cfg.landingMap === 'avmar' || cfg.landingMap === 'amateur') && !!cfg.landingModes && cfg.mapKeep === true,
    singleMode: cfg.singleMode ?? '',   // ★★★ beta96 on every start, a definite value
    bgMode: cfg.bgMode ?? '',           // ★★★ beta96 b96-bgsplit on every start, a definite value (else the choice was dropped here)
    ...fmDefaultsKeys(cfg.fmDefaults ?? FM_DEFAULTS),   // ★ on EVERY start, at definite values, like its neighbours
    radioLabel: (cfg.radioLabel ?? '').trim(),
    dabRateBoost: cfg.dabRateBoost === true,
    vfoB: cfg.vfoB === 0 ? 0 : 1,
    adsb256: cfg.adsb256 === true,
    ism256: cfg.ism256 === true,
    // ★★ V12 background decoding + the gallery, at definite values on every start (VibeServerBoot applies them)
    bgDecode: cfg.bgDecode ?? '',
    dxScan: cfg.dxScan ?? '',   // ★★★ V12 the idle DX scanner (VibeServerBoot: setDxScan + the log file)
    adsbFeed: cfg.adsbFeed ?? '',   // ★★ V12 beta96 flight trackers (VibeServerBoot: setAdsbFeed)
    aircraftFeeds: cfg.aircraftFeeds ?? '',   // ★★ V12 beta96 feed sources (VibeServerBoot: setAircraftFeeds)
    mapViewers: cfg.mapViewers != null && cfg.mapViewers >= 0 ? Math.min(1000, Math.floor(cfg.mapViewers)) : 20,   // ★★ beta96 (setAirSeaViewers)
    mapTimeMin: cfg.mapTimeMin != null && cfg.mapTimeMin >= 0 ? Math.min(1440, Math.floor(cfg.mapTimeMin)) : 0,
    galleryLiveViewers: cfg.galleryLiveViewers != null && cfg.galleryLiveViewers >= 0 ? Math.min(1000, Math.floor(cfg.galleryLiveViewers)) : 10,   // ★★ b101 (setGalleryLiveViewers)
    heatShed: cfg.heatShed === true,   // ★★★ b101 the owner's heat rule — absent = OFF (setHeatRule)
    heatShedC: cfg.heatShedC != null && Number.isFinite(cfg.heatShedC) ? Math.max(40, Math.min(125, Math.round(cfg.heatShedC))) : 90,
    galleryMb: cfg.galleryMb != null && cfg.galleryMb >= 0 ? cfg.galleryMb : 100,
    galleryPublic: cfg.galleryPublic !== false,
    gallerySaveLive: cfg.gallerySaveLive !== false,
    communityMap: cfg.communityMap === true,   // ★★ V12 beta94 absent = OFF
    landingLinks: normLandingLinks(cfg.landingLinks),   // ★★ V12 beta98 (VibeServerBoot: setLandingLinks)
    landingLinksWhere: normLandingWhere(cfg.landingLinksWhere),
    communityOff: (cfg.communityOff ?? '').replace(/[^a-z0-9,]/g, '').slice(0, 200),
    pskrOn: cfg.pskrOn === true,
    // ★ the RECEIVER's name as typed — case kept, letters/digits/'/'/'-', ≤ 20 (vibe_spot_report.h cleanCall; Stuart 11-21)
    pskrCall: (cfg.pskrCall ?? '').trim().replace(/[^A-Za-z0-9/-]/g, '').slice(0, 20),
    pskrAntenna: (cfg.pskrAntenna ?? '').trim().slice(0, 64),
    wsprnetOn: cfg.wsprnetOn === true,
    wsprnetCall: (cfg.wsprnetCall ?? '').trim().toUpperCase().replace(/[^A-Z0-9/]/g, '').slice(0, 15),
    pskrStatsOn: cfg.pskrStatsOn === true,   // ★★ 12-10
    dmrIdLookup: cfg.dmrIdLookup === true,
    rspVibeAgc: cfg.rspVibeAgc === 1 || cfg.rspVibeAgc === 2 ? cfg.rspVibeAgc : 0,
    nbWide: cfg.nbWide === 0 || cfg.nbWide === 2 ? cfg.nbWide : 1,
    ...rspConfigKeys(cfg.rsp ?? RSP_DEFAULTS),   // ★ definite on every start — VibeServerBoot.setRspFrontEnd
    ppb: Number.isFinite(cfg.ppb) ? Math.round(cfg.ppb as number) : 0,
    gainLimits: cfg.gainLimits ?? '',
    restGain: cfg.restGain ?? -1,
    agcLock: cfg.agcLock ?? false,
    gainLocks: cfg.gainLocks ?? '',
    gainSplits: cfg.gainSplits ?? '',
    gainCurves: cfg.gainCurves ?? '',
    ifBwLimits: cfg.ifBwLimits ?? '',
    rateLock: cfg.rateLock ?? false,
    rtlAgc: cfg.rtlAgc ?? false,
    tunerBwAuto: cfg.tunerBwAuto ?? false,
    trustedProxies: cfg.trustedProxies ?? '',
    // ★ Absent = true, matching the server's own default: refuse a second radio to one address.
    oneRadioPerIp: cfg.oneRadioPerIp ?? true,
    /* ★★ The front end. `ppm` is sent ONLY when the owner gave one: the stored config is read with
     *  `cfg.has("ppm")`, and a 0 written here would be a real instruction to correct by nothing —
     *  which is not the same as "leave this radio as it is". The rest are safe at their defaults:
     *  direct sampling off, no automatic switch, no converter. */
    ...(cfg.ppm != null && Number.isFinite(cfg.ppm) ? { ppm: Math.round(cfg.ppm) } : {}),
    directSampling: cfg.directSampling ?? 0,
    autoDirectSampling: cfg.autoDirectSampling ?? false,
    directSamplingBelowHz: cfg.directSamplingBelowHz ?? 24e6,
    converterOffsetHz: cfg.converterOffsetHz ?? 0,
    converterInputLoHz: cfg.converterInputLoHz ?? 0,
    converterInputHiHz: cfg.converterInputHiHz ?? 0,
    /* ★★★ AND THE FIVE THAT WERE SET, STORED, SHOWN — AND NEVER SENT. The note at the top of this
     *  type describes exactly this fault ("the forwarding below did not copy them either") and it
     *  had happened again to five more settings, because this list is hand-maintained and a hand-
     *  maintained list is a list that will be wrong.
     *  ★★ Every one of them is READ on the native side — VibeServerBoot calls setDabScanLabels,
     *     setBatteryPolicy and the raw-IQ LAN cap out of the stored config, and bootWanted() reads
     *     startOnBoot — so each was a control that moved, saved, and did nothing at all. Stuart
     *     found it from the outside on the Sony, 2026-09-22: "the TV reported it could handle
     *     multistation radio text so I enabled it and ... the setting was being ignored". It was.
     *  ★ startOnBoot was the fifth, and is RETIRED (2026-09-28): Android refuses a USB radio to
     *    anything started at boot, so the switch promised what could not be done. Not sent any more.
     *  ★ rawIqLanMaxHz goes over as a STRING because that is how it is read (`cfg.s(...)` then
     *    toIntOrNull): a JS number arrives as a double and "250000.0" parses to null, which is a
     *    silent 0 — the same class of bug one layer down. */
    dabScanLabels: cfg.dabScanLabels ?? -1,
    batteryPauseAt: cfg.batteryPauseAt ?? 0,
    batteryResumeAt: cfg.batteryResumeAt ?? 40,
    // ★ Sent at a definite value, so the stored restore config says what the owner chose rather than leaving the
    //   device default to be worked out again on the other side.
    keepRadioAlive: cfg.keepRadioAlive ?? (Local?.keepRadioAliveDefault === true),
    rawIqLanMaxHz: String(Math.round(cfg.rawIqLanMaxHz ?? 0)),
    /* ★★★ BIAS-T IN THE CONFIG (2026-09-29) — sent only for a radio that HAS one (the caller decides;
     *  absent = leave the radio alone). It used to be a separate call after start, so every start that
     *  was not this screen's — the crash restore, the attach resume, the DAB scan engine — left a powered
     *  aerial with no DC. VibeServerBoot applies it once the radio is open. */
    ...(cfg.biasT != null ? { biasT: cfg.biasT === true } : {}),
    /* ★★★ THE ICOM'S FIVE, at definite values with the setup page's defaults (owner lock ON). Every other radio
     *  ignores them (VibeIcom.prepareStart runs only for an Icom), so they are sent whatever is plugged in: the
     *  screen learns which radio it is once, on opening, and an Icom plugged in after that must still start with
     *  the owner's settings rather than none. */
    icomBaud: cfg.icomBaud ?? 115200,
    icomCiv: cfg.icomCiv ?? 0,
    icomScopeSpeed: cfg.icomScopeSpeed ?? 0,
    icomTuneLock: cfg.icomTuneLock ?? false,
    icomPowerOn: cfg.icomPowerOn ?? false,
    icomAutoOff: cfg.icomAutoOff ?? true,
    icomOffDelayMin: cfg.icomOffDelayMin ?? 5,
    // ★★ b104 a TEF's two — no de-emphasis stored = VibeTef picks the phone's region's, so it is sent only when chosen
    ...(cfg.tefDeemph === 50 || cfg.tefDeemph === 75 || cfg.tefDeemph === 0 ? { tefDeemph: cfg.tefDeemph } : {}),
    tefAgc: cfg.tefAgc != null && cfg.tefAgc >= 0 && cfg.tefAgc <= 3 ? cfg.tefAgc : -1,
    // ★★ beta88: for the remote page only (see the type) — VibeServerBoot ignores them.
    radioUse: cfg.radioUse === 'locked' ? 'locked' : 'single',
    ...(cfg.serverLocation ? { serverLocation: cfg.serverLocation } : {}),
    ...(cfg.publicName != null ? { publicName: cfg.publicName } : {}),
    publicOnTour: cfg.publicOnTour === true,   // ★★ b101 ON TOUR
  };
}

/** ★★★ Keep radio alive, applied to the RUNNING server as well as remembered for its next start — see
 *  VibeLocalSdrModule.setKeepRadioAlive. Harmless with no server running. */
export async function setKeepRadioAlive(on: boolean): Promise<void> {
  try { await Local?.setKeepRadioAlive?.(on); } catch { /* the start config carries it regardless */ }
}

export async function startVibeServer(cfg: VibeServerConfig): Promise<VibeServerInfo> {
  const info = await Local.startVibeServer(nativeServerConfig(cfg));
  // Hand the web client's search its station list. Fire-and-forget: the server is
  // already up and useful without it, and this can involve a network fetch.
  void publishStations();
  void publishLocation();
  startLocationWatch();
  startBookmarkAutosave();
  return info;
}

/** ★ The Band III blocks, from the receiver's OWN table (the landing stores an index into it). */
export type DabBlock = { name: string; hz: number };
export async function getDabBlocks(): Promise<DabBlock[]> {
  if (!Local?.dabBlocks) return [];
  return JSON.parse(await Local.dabBlocks()) as DabBlock[];
}
export type DabScanResult = {
  ok: boolean; why?: string; known?: boolean; block?: string; ensemble?: string;
  locked?: boolean; complete?: boolean; cancelled?: boolean; secs?: number;
  services?: { sid: number; label: string }[];
};
/**
 * ★★★ THE QUICK STATION SCAN — tune the block briefly and read its stations (up to ~15 s). The
 *  engine does it; see VibeLocalSdrModule.dabQuickScan for how it gets a radio when the server is
 *  not running. `known` = only the stations the running server has already heard, instantly.
 */
/** ★ What the quick scan is doing right now (opening the radio, starting the receiver, locking…) — polled
 *  by the settings screen so the wait has words beside the seconds. '' when unknown or idle. */
export async function dabScanPhase(): Promise<string> {
  if (!Local?.dabScanPhase) return '';
  return String(await Local.dabScanPhase());
}
/** ★★★ The last scan's outcome as the native side kept it — null while one runs (2026-10-06). The second
 *  road back: the Sony's scan finished in 4.7 s and its promise never reached the screen, which counted on
 *  past the limit it had promised. See VibeLocalSdrModule.dabScanOutcome. */
export type DabScanOutcome = { seq: number } & ({ ok: true; result: DabScanResult } | { ok: false; why: string });
export async function dabScanOutcome(): Promise<DabScanOutcome | null> {
  if (!Local?.dabScanOutcome) return null;
  const raw = await Local.dabScanOutcome();
  if (!raw) return null;
  const o = JSON.parse(String(raw));
  const seq = Number(o?.seq) || 0;
  return o?.ok ? { seq, ok: true, result: JSON.parse(String(o.body)) as DabScanResult }
               : { seq, ok: false, why: String(o?.why || 'the scan failed') };
}
/** ★★ `cfg` is the config the Start button would send — the scan runs the owner's radio exactly as a
 *  server would when it has to start its own private engine (see nativeServerConfig). */
export async function dabQuickScan(block: string, known: boolean, cfg: VibeServerConfig): Promise<DabScanResult> {
  if (!Local?.dabQuickScan) return { ok: false, why: 'this build cannot scan' };
  return JSON.parse(await Local.dabQuickScan(block, known, JSON.stringify(nativeServerConfig(cfg)))) as DabScanResult;
}

/** ★★★ V12 THE OWNER'S DAB BAND SCAN ("Scan all DAB blocks") — the engine's GET /vibeserver/dab-bandscan, on the running
 *  server or on the owner's radio in a private loopback engine (VibeLocalSdrModule.dabBandScanStart). The state is the
 *  engine's own JSON (dabBandJsonLocked). */
export type DabBandHit = { block: string; channel: number; hz: number; ensemble: string; fib: number; complete?: boolean;
                           services: { sid: number; label: string }[] };
export type DabBandScan = { running: boolean; done?: number; total?: number; current?: string; added?: number;
                            cancelled?: boolean; finished?: boolean; why?: string; error?: string; found?: DabBandHit[] };
export const dabBandScanSupported = () => !!Local?.dabBandScanStart;
export async function dabBandScanStart(cfg: VibeServerConfig): Promise<void> {
  if (!Local?.dabBandScanStart) return;
  await Local.dabBandScanStart(JSON.stringify(nativeServerConfig(cfg)));
}
/** The latest state, and `busy` while the radio is still being put away (null = no scan yet). */
export async function dabBandScanState(): Promise<{ scan: DabBandScan | null; busy: boolean }> {
  if (!Local?.dabBandScanState) return { scan: null, busy: false };
  try {
    const r = await Local.dabBandScanState();
    return { scan: r?.json ? JSON.parse(String(r.json)) as DabBandScan : null, busy: !!r?.busy };
  } catch { return { scan: null, busy: false }; }
}
export async function dabBandScanCancel(): Promise<void> {
  try { await Local?.dabBandScanCancel?.(); } catch { /* nothing running */ }
}

/** ★★★ A radio that fell over at a rate a mode boosted to (src/services/rateGuard.ts reads it). */
export async function rateGuardState(): Promise<RateGuardState | null> {
  if (!Local?.rateGuardState) return null;
  try { return JSON.parse(String(await Local.rateGuardState())) as RateGuardState; } catch { return null; }
}
export async function rateGuardClear(): Promise<RateGuardState | null> {
  if (!Local?.rateGuardClear) return null;
  try { return JSON.parse(String(await Local.rateGuardClear())) as RateGuardState; } catch { return null; }
}

/** ★★ V12 what the background-decoding editor may offer — the engine's own answer (LocalSdrShim::backgroundCapsJson),
 *  as its raw JSON ('' = an engine without it: the editor is then not drawn, never drawn empty). */
export async function getBackgroundCaps(): Promise<string> {
  if (!Local?.backgroundCaps) return '';
  try { return String(await Local.backgroundCaps()); } catch { return ''; }
}
/** ★★★ V12 WHAT THIS RADIO CAN DO (vibe_radio_caps.h — Stuart, 2026-11-05: "we shouldnt be offering modes etc that cannot
 *  be run on that radio"). The engine's own function, the one the Setup page's tabs are drawn from: `modes` the ids that
 *  can run, `settings` the rows that mean anything here (absent key = shown). null = an engine without it: everything is
 *  drawn as before. */
export type RadioCaps = { iq: boolean; modes: string[]; settings: Record<string, boolean>; hints: string[] };
export function parseRadioCaps(s: string): RadioCaps | null {
  try {
    const j = JSON.parse(s);
    if (!j || typeof j !== 'object' || !Array.isArray(j.modes)) return null;
    const settings: Record<string, boolean> = {};
    if (j.settings && typeof j.settings === 'object')
      for (const [k, v] of Object.entries(j.settings)) if (typeof v === 'boolean') settings[k] = v;
    return { iq: j.iq !== false, modes: j.modes.filter((m: unknown) => typeof m === 'string'), settings,
             hints: Array.isArray(j.hints) ? j.hints.filter((h: unknown) => typeof h === 'string').slice(0, 4) : [] };
  } catch { return null; }
}
export async function getRadioCapsFor(driver: string, model: string, autoDs: boolean, directSampling: number,
                                      convOffsetHz: number, convLoHz: number, convHiHz: number): Promise<RadioCaps | null> {
  if (!driver || !Local?.radioCapsFor) return null;
  try { return parseRadioCaps(String(await Local.radioCapsFor(driver, model, autoDs, directSampling, convOffsetHz, convLoHz, convHiHz))); }
  catch { return null; }
}
/** Can mode `id` run here? A derived row (a spots mode, LoRa's "every channel", a node) follows its parent. */
export function capsAllowMode(caps: RadioCaps | null, id: string): boolean {
  return !caps || caps.modes.includes(id);
}
/** Does setting `k` mean anything here? (true when the engine has not said) */
export function capsAllowSetting(caps: RadioCaps | null, k: string): boolean {
  return !caps || caps.settings[k] !== false;
}

/** ★★ V12 the Setup page's save rule for background decoding: '' = good, else the engine's own sentence. */
export async function validateBackgroundDecoding(json: string, rate: number, slotCap: number, lockCentre: number,
                                                 reach: { ismOk: boolean; ndbOk: boolean; aisOk: boolean }): Promise<string> {
  if (!json || !Local?.validateBackgroundDecoding) return '';
  try { return String(await Local.validateBackgroundDecoding(json, rate, slotCap, lockCentre, reach.ismOk, reach.ndbOk, reach.aisOk)); }
  catch { return ''; }
}
/** ★★★ b101 (audit 12-05) what the owner's heat rule reads on this device: 'sensor' (a CPU temperature — their number is
 *  used), 'status' (Android's own thermal status — the number is not used), 'none' (it can never trigger here). */
/** ★★★ b101-setup-parity DECODE EVERYTHING IN RANGE's plan for the phone's own screen — the server's planner
 *  (vibe_bg_everything.h, the body GET /vibeserver/bgplan answers on the page) through JNI, no server running. `skip` = the
 *  owner's unticked keys. null = this build's engine has none, or the window is not set. */
export async function getBgPlan(centreHz: number, rateHz: number, skip: string[], lat?: number, lon?: number): Promise<any | null> {
  if (!Local?.bgPlan || !(centreHz > 0 && rateHz > 0)) return null;
  try {
    const s = String(await Local.bgPlan(centreHz, rateHz, skip.join(','), Number.isFinite(lat) ? lat! : 999, Number.isFinite(lon) ? lon! : 999));   // ★ 999 = not known (NaN does not cross the bridge)
    const j = s ? JSON.parse(s) : null;
    return j && j.plan ? j.plan : null;
  } catch { return null; }
}
export type HeatSource = 'sensor' | 'status' | 'none';
export async function heatSource(): Promise<HeatSource | null> {
  if (!Local?.heatSource) return null;
  try { const s = String(await Local.heatSource()); return s === 'sensor' || s === 'status' ? s : 'none'; } catch { return null; }
}
/** ★★ V12 the gallery's disk on this device: free space and what the gallery holds now (bytes). */
export async function galleryDisk(): Promise<{ freeBytes: number; usedBytes: number } | null> {
  if (!Local?.galleryDisk) return null;
  try { return (await Local.galleryDisk()) ?? null; } catch { return null; }
}

/**
 * Publish the station list the web client searches (GET /stations on the shim).
 *
 * The APP does this, not the shim, for two reasons:
 *   1. A browser CANNOT fetch eibispace.de — it sends no Access-Control-Allow-Origin,
 *      and unlike React Native a browser enforces CORS. Served from the shim it's
 *      same-origin, so the problem disappears.
 *   2. The app already owns the EiBi download + seasonal cache, so the search keeps
 *      working with no internet at query time — the allotment case.
 *
 * Same model as UberSDR: the server presents the stations, the client renders them.
 */
export async function publishStations(): Promise<void> {
  if (!Local?.setStationsJson) return;
  try {
    const eibi = await loadActiveEibi();
    if (!eibi.length) return;
    Local.setStationsJson(JSON.stringify(eibi));
  } catch {
    // Offline or EiBi unreachable — the web client degrades to bookmarks + band
    // plan, which are both local. Not worth surfacing.
  }
}

// ── Learned station bookmarks (RDS) ─────────────────────────────────────────
//
// The SHIM learns these — it is the only place that sees both the tuned frequency
// and the decoded RDS name. It has no storage of its own, so the app persists them,
// exactly as it does the station list.

const BM_KEY = 'vs_learned_bookmarks';

/**
 * Bookmark persistence now lives in the SHIM (setBookmarksPath), not here.
 *
 * The app used to pull the list out on a 60s JS timer and write it to AsyncStorage. It
 * did not work: while the server is serving, the app is BACKGROUNDED, and JS timers are
 * throttled or suspended there — so the save often never ran, and an import of 145
 * bookmarks appeared in the list, lived in memory, and vanished at the next restart.
 * Worse, on start-up the JS pushed its stale copy back INTO the shim, which would now
 * clobber whatever the shim had correctly loaded from its own file.
 *
 * The shim owns the bookmarks, so the shim saves them — on every change, atomically,
 * with no JS runtime in the path. These no-ops remain so callers need not change.
 */
export function startBookmarkAutosave(): void {}
export function stopBookmarkAutosave(): void {}

/** Empty the server's bookmark list — learned AND saved. An auto-learning list needs a
 *  way to be wiped: a wrong station would otherwise sit there for its 30-day expiry, and
 *  a manually saved one never expires at all. */
export async function clearServerBookmarks(): Promise<void> {
  try { await Local?.clearBookmarks?.(); } catch {}
}

/**
 * Import a bookmark file straight into the SERVER, from the phone.
 *
 * Goes through parseBookmarksAny, so it takes an UberSDR YAML export as happily as JSON —
 * that is the file people actually have.
 *
 * Written as ONE setBookmarksJson call rather than a POST per row: the web client has to
 * write them one at a time over HTTP, but here we are in-process and can hand the shim
 * the whole list at once. Returns how many landed.
 */
export async function importServerBookmarks(text: string): Promise<number> {
  if (!Local?.setBookmarksJson || !Local?.getBookmarksJson) return 0;
  const rows = parseBookmarksAny(text, '');
  if (!rows.length) throw new Error('No bookmarks found in that file');

  // Merge with what's already there, keyed by frequency, so an import ADDS rather than
  // replaces — and so re-importing the same file can't pile up duplicates.
  const existing = JSON.parse((await Local.getBookmarksJson()) || '[]') as any[];
  const byFreq = new Map<number, any>();
  for (const b of existing) byFreq.set(Math.round(b.frequency / 1000), b);
  const now = Math.floor(Date.now() / 1000);
  for (const b of rows) {
    if (!b?.name || !b?.frequency) continue;
    // ★ The passband too (2026-10-09): the shim's loader reads bandwidth_low/high, and an airband list is ±8.5 kHz on
    //   purpose — dropping it put every imported row back on the mode default.
    const bw = bookmarkPassband(b);
    byFreq.set(Math.round(b.frequency / 1000), {
      ...(bw ? { bandwidth_low: Math.round(bw[0]), bandwidth_high: Math.round(bw[1]) } : {}),
      frequency: Math.round(b.frequency),
      name: String(b.name),
      pi: -1,
      lastHeard: now,
      manual: true,                 // imported: never expires
      mode: b.mode || 'am',
      source: 'server',
    });
  }
  Local.setBookmarksJson(JSON.stringify([...byFreq.values()]));
  return rows.length;
}

/** The shim's learned list, right now — for the app's own search + VTS. */
export async function getLearnedBookmarksNow(): Promise<ServerBookmark[]> {
  if (!Local?.getBookmarksJson) return [];
  try {
    const json = await Local.getBookmarksJson();
    const arr = JSON.parse(json || '[]');
    if (!Array.isArray(arr)) return [];
    return arr
      .filter((b: any) => b?.name && b?.frequency)
      .map((b: any) => ({
        name: String(b.name),
        frequency: Number(b.frequency),
        mode: b.mode ?? 'wfm',
        source: 'server' as const,
        // ★ what the known-signal labels need to tell a SAVED row from a LEARNED one, and a heard name from a guess
        ...(typeof b.manual === 'boolean' ? { manual: b.manual } : {}),
        ...(typeof b.pi === 'number' ? { pi: b.pi } : {}),
        ...(typeof b.nameSrc === 'number' ? { nameSrc: b.nameSrc } : {}),
        ...(typeof b.sid === 'number' ? { sid: b.sid } : {}),
      })) as ServerBookmark[];
  } catch { return []; }
}


/** Where the host has manually said the receiver is (city picker fallback). */
// ★ Exported, with LOCMODE_KEY, so the server screen reads them in its ONE batched read (serverPrefs.ts).
export const LOC_KEY = 'lsv_server_location';

export type ServerLocation = { lat: number; lon: number; label?: string };

export async function setManualServerLocation(loc: ServerLocation | null): Promise<void> {
  if (loc) await AsyncStorage.setItem(LOC_KEY, JSON.stringify(loc));
  else await AsyncStorage.removeItem(LOC_KEY);
  await publishLocation();
}

/**
 * Resolve whatever the host typed into a position — a place name OR a Maidenhead
 * locator ("Northampton" or "IO92nh").
 *
 * A LOCATOR is tried first and never touches the network: it decodes arithmetically.
 * That matters because a VibeServer is exactly the thing likely to be sitting in a
 * shed on a solar panel with no internet — a radio amateur knows their grid square,
 * and making them depend on a geocoding API to state it would be daft.
 *
 * A place name falls back to Nominatim. Called ONCE, when the host saves — never per
 * client — and the result is stored, so the server keeps serving its location offline
 * forever after.
 */
export async function resolveLocation(input: string): Promise<ServerLocation | null> {
  const q = input.trim();
  if (!q) return null;

  // Maidenhead: 2 letters, 2 digits, optionally 2 more letters. Decoded locally.
  if (/^[A-R]{2}[0-9]{2}([A-X]{2})?$/i.test(q)) {
    const ll = gridToLatLon(q);
    if (ll) {
      // Canonical casing: fields/squares upper, subsquare lower (IO92nh).
      const g = q.length >= 6
        ? q.slice(0, 4).toUpperCase() + q.slice(4, 6).toLowerCase()
        : q.toUpperCase();
      return { lat: ll.lat, lon: ll.lon, label: g };
    }
  }
  return geocodeCity(q);
}

/**
 * Turn a typed place name into a position ("Northampton" → 52.24, -0.90).
 *
 * Needs the network. Prefer resolveLocation(), which handles a grid square offline.
 * Nominatim asks for an identifying User-Agent and rate-limits; both fine for a
 * one-shot.
 */
export async function geocodeCity(name: string): Promise<ServerLocation | null> {
  const q = name.trim();
  if (!q) return null;
  try {
    const r = await fetch(
      `https://nominatim.openstreetmap.org/search?format=json&limit=1&q=${encodeURIComponent(q)}`,
      { headers: { 'User-Agent': 'VibeSDR/8 (https://github.com/stuey3d/VibeSDR)' } },
    );
    const j = await r.json() as Array<{ lat: string; lon: string; display_name?: string }>;
    if (!j?.length) return null;
    const lat = parseFloat(j[0].lat), lon = parseFloat(j[0].lon);
    if (!Number.isFinite(lat) || !Number.isFinite(lon)) return null;
    // Keep the name the HOST typed as the label, not Nominatim's verbose
    // "Northampton, West Northamptonshire, England, United Kingdom".
    return { lat, lon, label: q };
  } catch {
    return null;
  }
}

/** Cache of coarse lat/lon → place, so the reverse lookup happens once ever.
 *
 *  _v2: the value used to be a bare NAME STRING and is now { name, country, iso }.
 *  Reading the old shape back gave `undefined` for every field — the receiver silently
 *  lost its town, its country AND the ISO that validates a station's PI country nibble.
 *  Versioning the key retires the old entries instead of misreading them. */
const RGEO_KEY = 'vs_rgeo_v2';

/**
 * Name the place we're at ("Moulton"), from a coarse position.
 *
 * Done on the SERVER, once — not in each client. Clients would otherwise each hit a
 * geocoder for the same answer, and a name is a property of the receiver just as its
 * position is. Cached against the ROUNDED coordinates, so it survives a restart and
 * never repeats. With no internet we keep the bare coordinates: ugly but honest, and
 * the grid square is there regardless.
 */
export async function reverseGeocode(
  lat: number, lon: number,
): Promise<{ name: string; country?: string; iso?: string } | null> {
  const key = `${lat.toFixed(2)},${lon.toFixed(2)}`;
  try {
    const raw = await AsyncStorage.getItem(RGEO_KEY);
    const cache: Record<string, { name: string; country?: string; iso?: string }> = raw ? JSON.parse(raw) : {};
    if (cache[key]) return cache[key];

    const r = await fetch(
      `https://nominatim.openstreetmap.org/reverse?format=json&zoom=13&lat=${lat}&lon=${lon}`,
      { headers: { 'User-Agent': 'VibeSDR/8 (https://github.com/stuey3d/VibeSDR)' } },
    );
    const j = await r.json() as { address?: Record<string, string> };
    const a = j?.address ?? {};
    // Most specific useful name first. zoom=13 keeps this to a town, never a street:
    // the position is deliberately coarsened to ~1 km and the label must not imply
    // more precision than that.
    const name = a.town || a.village || a.city || a.suburb || a.municipality
              || a.county || a.state || null;
    if (!name) return null;

    // The COUNTRY is the valuable half. Station-logo lookup needs it to anchor a name
    // match (without one it demands a near-exact name and so almost always fails), and
    // the RDS country code that would otherwise supply it rides in group 1A, which many
    // stations never transmit. FM is line-of-sight, so a station this receiver can hear
    // is essentially always in the receiver's own country — a very good default.
    const out = {
      name,
      country: a.country || undefined,
      iso: (a.country_code || '').toUpperCase() || undefined,
    };
    cache[key] = out;
    await AsyncStorage.setItem(RGEO_KEY, JSON.stringify(cache));
    return out;
  } catch {
    return null;   // offline — coordinates + grid still work
  }
}

export async function getManualServerLocation(): Promise<ServerLocation | null> {
  try {
    const raw = await AsyncStorage.getItem(LOC_KEY);
    return raw ? JSON.parse(raw) : null;
  } catch { return null; }
}

/**
 * How the server decides what HOME position to publish. Defaults to 'off'.
 *
 * This is a SEPARATE consent from the app's own location permission, on purpose.
 * Granting location so the instance list can be sorted by distance is NOT consent
 * to BROADCAST that position to every client that connects — and once VibeServer
 * can be public, "every client" could mean anyone. So publishing is opt-in, and
 * the default is to publish nothing.
 *
 * ★★★ 'device' IS RETIRED (2026-10-11, RC39, Stuart). It published the 6-character square the PHONE was
 *     in — on a server carried about, that is "where the owner is right now", to anyone who connects.
 *     Its job is now the MOVING tick (see MOVING_KEY): the nearest large village, town or city, never
 *     the phone's own square. A stored 'device' is migrated by getServerLocationMode() — tick ON, home
 *     = the entered city if there is one, else 'off' — and the type no longer admits it, so nothing can
 *     publish the phone's own square again.
 */
export type LocationMode = 'off' | 'manual';
export const LOCMODE_KEY = 'vs_locmode';

/** ★★ "Update this server's location as I move about" — '1' = on. Default OFF (absent). Exported for the
 *  server screen's ONE batched read (serverPrefs.ts), like LOCMODE_KEY. */
export const LOC_MOVING_KEY = 'vs_loc_moving';

export async function getServerLocationMode(): Promise<LocationMode> {
  try {
    const v = await AsyncStorage.getItem(LOCMODE_KEY);
    if (v === 'device') return await migrateDeviceMode();
    return v === 'manual' ? v : 'off';
  } catch { return 'off'; }
}

/**
 * ★★★ THE ONE-TIME MIGRATION from the retired 'device' mode. An owner who chose "use the phone's location"
 *     wanted the server to follow the phone — that is the moving tick now, so it comes on. Home becomes the
 *     city they once typed, if any ('manual' kept its LOC_KEY when they switched to 'device'), else 'off'.
 *  ★ Idempotent: it rewrites LOCMODE_KEY, so it runs at most once per install — the server screen calls it
 *    too when it reads a stale 'device', whichever gets there first.
 */
export async function migrateDeviceMode(): Promise<LocationMode> {
  const home: LocationMode = (await getManualServerLocation()) ? 'manual' : 'off';
  try {
    await AsyncStorage.setItem(LOC_MOVING_KEY, '1');
    await AsyncStorage.setItem(LOCMODE_KEY, home);
  } catch { /* read again next time — still never 'device' to the caller */ }
  return home;
}

export async function setServerLocationMode(m: LocationMode): Promise<void> {
  await AsyncStorage.setItem(LOCMODE_KEY, m);
  await publishLocation();
}

export async function getServerLocationMoving(): Promise<boolean> {
  try {
    // ★ A 'device' not yet migrated means ON — the migration would say so a moment later anyway.
    if ((await AsyncStorage.getItem(LOCMODE_KEY)) === 'device') return true;
    return (await AsyncStorage.getItem(LOC_MOVING_KEY)) === '1';
  } catch { return false; }
}

/** Applies to a RUNNING server straight away (a fresh publish), and is remembered for the next start. */
export async function setServerLocationMoving(on: boolean): Promise<void> {
  await AsyncStorage.setItem(LOC_MOVING_KEY, on ? '1' : '0');
  if (!on) lastMoving = null;
  await publishLocation();
}

/**
 * Publish the RECEIVER's position (GET /location on the shim).
 *
 * This is the SERVER's location, deliberately — NOT the client's. A VibeServer
 * might be left at a relative's house in another town, and once it can be public
 * it could be listened to from anywhere. Spot distances, map centring and the ITU
 * REGION are all properties of the ANTENNA: computing them from the listener's
 * position gives nonsense distances and, worse, the wrong region's band edges
 * (80m is 3.5–3.8 MHz in R1 but 3.5–4.0 in R2).
 *
 * Publishes ONLY what the host explicitly opted into — see LocationMode. When the
 * mode is 'off' (the default) we publish nothing at all, and the client shows a
 * "receiver location not set" warning rather than silently pretending to know.
 */
/**
 * The receiver's RESOLVED position — whichever way the owner set it.
 *
 * ★★★ THE GRID IS DERIVED, NEVER TYPED. publishLocation() has always done this: a city is
 *     geocoded, the device fix is coarsened, and latLonToGrid() turns either into a locator. The
 *     public-listing switch first read the raw location BOX instead, which is empty on the device
 *     path and holds a town name on the manual one — so listing refused with "a valid Maidenhead
 *     locator is required" from a server that knew perfectly well where it was (Stuart,
 *     2026-08-22).
 * ★★ Which is also the answer to "we should allow city too": we already do. The city becomes
 *    coordinates HERE, on the server side, so the directory never needs to geocode anything.
 *
 * Returns null when the owner has opted out ('off') or the fix is unavailable — the caller must
 * treat that as "no location", never as a reason to invent one.
 */
/**
 * ★★★ THE POSITION THAT LEAVES THE DEVICE IS THE GRID SQUARE'S CENTRE — nothing finer (2026-10-05, for the Google
 *     Play Data safety form). PRIVACY.md has always promised "the Maidenhead grid square only, never a fix: a square
 *     a few kilometres on a side"; the code published the coarse fix rounded to 0.01° (~1 km) beside the square, so
 *     it said more than the policy did. Snapping to the 6-character square's centre (about 5.6 × 4.6 km in the UK)
 *     makes the promise true for the directory, the server's listeners and the reverse-geocode alike; spot
 *     distances move by at most ~3 km.
 *  ★ Now used for the HOME location only — the entered city or locator. A moving server never publishes a square
 *    derived from the phone (see resolveMovingLocation).
 */
// ★ beta94 gridCentre moved to grid.ts (Local Hardware's satellite position snaps the same way) — imported above.

/** What a moving server publishes: a PLACE, never the phone. `region` = no town, city or village of 1,000+
 *  answered, so this is a county / state / province and its centre. */
type MovingLocation = {
  lat: number; lon: number; label: string; grid: string;
  region: boolean; country?: string; iso?: string;
};

/** ★ The last moving location published THIS SESSION — the answer when a later look-up fails (no internet,
 *  Nominatim down). Memory only, on purpose: a stale town from last week is not where the server is. */
let lastMoving: MovingLocation | null = null;
/** ★ Look-ups by coarse fix, so the screen's resolve and the publish (and an unmoved 15-minute check) ask
 *  Nominatim once, not three times. Memory only; bounded. */
const movingCache = new Map<string, MovingLocation>();

/**
 * ★★★ WHERE A MOVING SERVER SAYS IT IS — THE NEAREST LARGE POPULATION CENTRE, NEVER THE OWNER (Stuart,
 *     2026-10-11, RC39). A server carried about and made public would otherwise publish "the phone is in
 *     this 5 km square, now" to anyone who connects. So the fix only ever chooses a PLACE, and the place's
 *     OWN centre is what is published — the town, not the owner.
 *  ★★★ THE TOWN RULE — IDENTICAL TO THE LINUX SERVER (vibeserver/moveloc.cpp placeFromNominatim /
 *      regionFromNominatim, measured on real look-ups the same night). Zoom 10 was WRONG: for Moulton it
 *      answers with the COUNTY. So ask at VILLAGE level (zoom 13):
 *        1. a city or town in the address (the spot is IN it) → that name. Corby centre comes back as the
 *           suburb "Corby Village" with town=Corby → "Corby".
 *        2. a VILLAGE only when OSM records 1,000+ people. Almost no UK village has a population tag
 *           (Moulton, Holcot), and a small village beside a cabin would give the cabin away — so an unknown
 *           size is NOT large.
 *        3. otherwise ask at county level (zoom 8): the GENERAL REGION — county, else state district, state,
 *           region, country, else the result's name — with that result's centre and a 4-character square.
 *  ★★ NEVER THE FIX, NEVER THE 6-CHARACTER SQUARE OF THE FIX — not as a fallback either. A failed look-up
 *     keeps the last place published this session, else returns null and the caller uses the HOME location.
 */
type NomReverse = {
  error?: string; lat?: string; lon?: string; name?: string; addresstype?: string;
  address?: Record<string, string>; extratags?: Record<string, string>;
};

async function nominatimReverse(fix: { lat: number; lon: number }, zoom: number, extratags: boolean)
    : Promise<NomReverse | null> {
  const r = await fetch(
    `https://nominatim.openstreetmap.org/reverse?format=jsonv2&lat=${fix.lat}&lon=${fix.lon}&zoom=${zoom}`
      + `&addressdetails=1${extratags ? '&extratags=1' : ''}`,
    { headers: { 'User-Agent': 'VibeSDR/8 (https://github.com/stuey3d/VibeSDR)', 'Accept-Language': 'en' } },
  );
  if (!r.ok) return null;
  const j = await r.json() as NomReverse;
  return j && !j.error ? j : null;
}

/** ★ No quotes, backslashes or control characters in a published name — the same scrub as moveloc.cpp. */
function cleanPlaceName(s: string): string {
  // eslint-disable-next-line no-control-regex
  return s.replace(/["\\\u0000-\u001f\u007f]/g, '').trim();
}

/** The RESULT's own lat/lon — the centre of the place it returned, never the fix. */
function resultCentre(j: NomReverse): { lat: number; lon: number } | null {
  const lat = parseFloat(j.lat ?? ''), lon = parseFloat(j.lon ?? '');
  if (!(lat >= -90 && lat <= 90 && lon >= -180 && lon <= 180)) return null;
  return { lat: Math.round(lat * 10000) / 10000, lon: Math.round(lon * 10000) / 10000 };
}

function placeFrom(j: NomReverse | null): MovingLocation | null {
  if (!j?.address) return null;
  const c = resultCentre(j);
  if (!c) return null;
  const a = j.address;
  let town = a.city || a.town || '';
  if (!town && j.addresstype === 'village') {
    const pop = Number(String(j.extratags?.population ?? '').replace(/[\s,]/g, ''));
    if (Number.isFinite(pop) && pop >= 1000) town = j.name || '';
  }
  const label = cleanPlaceName(town);
  if (!label) return null;
  return { ...c, label, region: false, grid: latLonToGrid(c.lat, c.lon),
           country: a.country || undefined, iso: (a.country_code || '').toUpperCase() || undefined };
}

function regionFrom(j: NomReverse | null): MovingLocation | null {
  if (!j) return null;
  const c = resultCentre(j);
  if (!c) return null;
  const a = j.address ?? {};
  const label = cleanPlaceName(a.county || a.state_district || a.state || a.region || a.country || j.name || '');
  if (!label) return null;
  return { ...c, label, region: true, grid: latLonToGrid(c.lat, c.lon).slice(0, 4),
           country: a.country || undefined, iso: (a.country_code || '').toUpperCase() || undefined };
}

async function resolveMovingLocation(): Promise<MovingLocation | null> {
  const fix = await getUserLocation();
  if (!fix) return lastMoving;
  const key = `${fix.lat.toFixed(2)},${fix.lon.toFixed(2)}`;
  const hit = movingCache.get(key);
  if (hit) return (lastMoving = hit);
  try {
    const out = placeFrom(await nominatimReverse(fix, 13, true))
             ?? regionFrom(await nominatimReverse(fix, 8, false));
    if (!out) return lastMoving;
    if (movingCache.size > 64) movingCache.clear();
    movingCache.set(key, out);
    return (lastMoving = out);
  } catch {
    return lastMoving;   // offline — the last place, else home
  }
}

/**
 * ★★★ "USE THIS PHONE'S LOCATION" FOR THE HOME LOCATION (Stuart, 2026-11-01: "we have the option to update
 *     it as we move about but no use device location for initial location"). A one-shot look-up behind the
 *     Home button: the phone's coarse fix → the SAME town rule as a moving server (placeFrom, else
 *     regionFrom), and the PLACE's own centre is what gets stored — never the fix. The owner sees the name in
 *     the box before anything is published. Does not touch lastMoving (that is the moving server's state).
 *  Returns null with a reason the screen can show.
 */
export async function homeFromDevice(): Promise<
    { ok: true; loc: ServerLocation; region: boolean } | { ok: false; why: 'nofix' | 'lookup' }> {
  const fix = await getUserLocation();
  if (!fix) return { ok: false, why: 'nofix' };
  try {
    const p = placeFrom(await nominatimReverse(fix, 13, true))
           ?? regionFrom(await nominatimReverse(fix, 8, false));
    if (!p) return { ok: false, why: 'lookup' };
    return { ok: true, loc: { lat: p.lat, lon: p.lon, label: p.label }, region: p.region };
  } catch {
    return { ok: false, why: 'lookup' };
  }
}

export async function getResolvedServerLocation():
    Promise<{ lat: number; lon: number; grid: string; label?: string; country?: string } | null> {
  try {
    // ★★ The moving place first, exactly as publishLocation decides — see resolveMovingLocation.
    if (await getServerLocationMoving()) {
      const m = await resolveMovingLocation();
      if (m) return { lat: m.lat, lon: m.lon, grid: m.grid, label: m.label, country: m.iso };
    }
    const mode = await getServerLocationMode();
    if (mode === 'off') return null;
    const manual = await getManualServerLocation();
    if (!manual) return null;
    // ★ Snapped to its GRID SQUARE'S CENTRE, exactly as publishLocation does — see gridCentre.
    const { lat, lon } = gridCentre(manual.lat, manual.lon);
    const rev = await reverseGeocode(lat, lon);
    return {
      lat, lon,
      grid: latLonToGrid(lat, lon),
      label: manual.label ?? rev?.name ?? undefined,
      country: rev?.iso ?? undefined,
    };
  } catch { return null; }
}

/** ★ The label last handed to the server — the 15-minute check publishes only when this would change. */
let lastPublishedLabel: string | undefined | null = null;

export async function publishLocation(): Promise<void> {
  if (!Local?.setLocationJson) return;
  // The NAME is always published — it identifies the receiver and is not sensitive
  // (the host typed it). The POSITION is published only when opted into. Clients
  // show "Moto G35 / Northampton IO92nh" when both are known, and just the name
  // with a "location not set" note when only the name is.
  // ★★★ THE PUBLIC NAME WINS WHERE ONE IS SET. Somebody arriving from the directory was promised
  //     "Stuey3D XCover4S" and then met a page calling itself "VibeSDR" — the local mDNS name,
  //     which the owner had never had a reason to change (Stuart, 2026-08-23). The public name IS
  //     the receiver's public identity: it is what strangers were told, what the shareable address
  //     is derived from, and the only name most visitors will ever have seen.
  //  ★★ It does not touch mDNS. The `.local` label still comes from the LOCAL name, because that
  //     is the one the owner's own network knows it by — two audiences, two names, and only the
  //     public one belongs on a page reached from the directory.
  //  ★ Falls back exactly as before when no public name is set, so a private server is unchanged.
  let name = await getServerName('VibeSDR');
  try {
    const pub = (await AsyncStorage.getItem(PUBLIC_NAME_KEY))?.trim();
    if (pub) name = pub;
  } catch {}
  const emit = (extra: { label?: string; [k: string]: unknown } = {}) => {
    try {
      Local.setLocationJson(JSON.stringify({ name, ...extra }));
      lastPublishedLabel = extra.label;
    } catch {}
  };
  try {
    // ★★★ MOVING FIRST — the nearest large population centre, never the phone (resolveMovingLocation). No fix,
    //     no internet and nothing published yet this session → fall through to HOME, never to the fix.
    if (await getServerLocationMoving()) {
      const m = await resolveMovingLocation();
      if (m) {
        emit({ lat: m.lat, lon: m.lon, label: m.label, country: m.country, iso: m.iso, grid: m.grid,
               ...(m.region ? { region: true } : {}) });
        return;
      }
    }

    const mode = await getServerLocationMode();
    if (mode === 'off') { emit(); return; }

    // ★ HOME = what the owner entered (a town or a locator), published as before.
    const manual = await getManualServerLocation();
    if (!manual) { emit(); return; }

    // ★ Snapped to its GRID SQUARE'S CENTRE (see gridCentre) — enough for distances, rings and
    //   the ITU region, and nowhere near enough to point at a house. It is served to every client.
    const { lat, lon } = gridCentre(manual.lat, manual.lon);

    // The entered label is shown as typed; the reverse look-up supplies the country (and a name
    // for a bare locator), once, here, and cached — rather than every client asking for itself.
    const rev = await reverseGeocode(lat, lon);
    let label = manual.label ?? undefined;
    if (!label) label = rev?.name ?? undefined;

    emit({
      lat, lon, label,
      // Receiver country — clients use it to anchor station-logo lookups and to
      // VALIDATE a station's PI country nibble, and they show it beside the town.
      country: rev?.country,
      iso: rev?.iso,
      // The grid is DERIVED here, so no client ever has to ask a human for it —
      // a locator is a property of the antenna, not something the listener knows.
      grid: latLonToGrid(lat, lon),
    });
  } catch {
    // Permission revoked, or the picked city went missing — publish the name only,
    // never a position the host never agreed to share.
    emit();
  }
}

/**
 * ★★★ THE MOVING SERVER LOOKS AGAIN DURING USE — every 15 minutes while it runs (Stuart, 2026-10-11). It used to
 *     read its position at start and on a settings change only, so a server carried from Northampton to
 *     Bristol went on calling itself Northampton all day.
 *  ★★ PUBLISHES ONLY WHEN THE PLACE NAME CHANGES — a server sitting in one town asks (cached) and says nothing,
 *     so listeners see no churn. Going home (tick off, or no fix and nothing this session) is a change too.
 *  ★ No network-change trigger: @react-native-community/netinfo is not a dependency, and the timer alone
 *    catches a move within 15 minutes. Runs only while the tick is on (read each time, so flipping it applies
 *    without a restart); stopped with the server.
 */
const LOC_RECHECK_MS = 15 * 60 * 1000;
let locTimer: ReturnType<typeof setInterval> | null = null;

async function recheckMovingLocation(): Promise<void> {
  try {
    // ★ A server that stopped on its own (radio gone > 5 min) is not stopped through stopVibeServer.
    const st = await getVibeServerStatus();
    if (st && st.running === false) { stopLocationWatch(); return; }
    if (!(await getServerLocationMoving())) return;
    const m = await resolveMovingLocation();
    if (m && m.label === lastPublishedLabel) return;
    await publishLocation();   // a new place — or home, if there is no place to give
  } catch { /* the next check tries again */ }
}

function startLocationWatch(): void {
  stopLocationWatch();
  locTimer = setInterval(() => { void recheckMovingLocation(); }, LOC_RECHECK_MS);
}

function stopLocationWatch(): void {
  if (locTimer) { clearInterval(locTimer); locTimer = null; }
}

/**
 * ★★ FOR A SERVER THIS APP DID NOT START IN THIS SESSION — the crash restore / boot start brings it back
 *    natively with the location JSON CACHED from last time (VibeServerRestore.K_LOCJSON) and no watch. When the
 *    server screen adopts it, publish afresh (which also replaces a cache written by the retired 'device' mode)
 *    and keep looking every 15 minutes, as a server started from the screen does.
 */
export function watchLocationWhileServing(): void {
  void publishLocation();
  startLocationWatch();
}

export async function stopVibeServer(): Promise<void> {
  stopBookmarkAutosave();
  stopLocationWatch();
  try { await Local?.stopVibeServer?.(); } catch {}
}

export async function getVibeServerStatus(): Promise<VibeServerStatus | null> {
  // ★★★ AN OPTIONAL CALL HIDES A MISSING BRIDGE METHOD. `Local?.x?.()` returns undefined when the
  //     native side never exported `x` — no throw, no log, indistinguishable from a server with
  //     nothing to report. That is exactly how a missing @ReactMethod cost two days: the status
  //     screen showed "Waiting for a client…" for ever while the server had a listener
  //     (2026-08-19/20). A method we depend on is either there or it is a BUG, so say so once.
  //  ★ Once, not per poll: this is called every 1.5 s and a repeated warning would be noise that
  //    teaches everyone to ignore the channel.
  if (typeof (Local as any)?.getVibeServerStatus !== 'function') {
    if (!warnedNoStatusBridge) {
      warnedNoStatusBridge = true;
      console.error('[vibeserver] getVibeServerStatus is not exported by the native module — '
                  + 'the status screen cannot work. Check @ReactMethod in VibeLocalSdrModule.kt.');
    }
    return null;
  }
  try { return await Local.getVibeServerStatus(); } catch { return null; }
}
let warnedNoStatusBridge = false;

// Live toggle — flip compressed audio without restarting the server (a fallback
// if a client hits a decode issue).
export function setVibeServerCompressAudio(on: boolean): void {
  try { Local?.setVibeServerCompressAudio?.(on); } catch {}
}

// Live, no restart — the same two levers the Mac exposes while serving.
export function setVibeServerAdminSecret(secret: string): void {
  try { Local?.setVibeServerAdminSecret?.(secret); } catch {}
}
/* ★★ setVibeServerBiasT() WAS HERE — a call after start, because the start config carried no bias-T.
 *  It does now (`biasT`, applied by VibeServerBoot once the radio is open, on every start path: the
 *  screen, the crash restore, the attach resume and the DAB scan engine). See nativeServerConfig. */

export function setVibeServerUncompressedAudio(mode: 0 | 1 | 2): void {
  try { Local?.setVibeServerUncompressedAudio?.(mode); } catch {}
}
/** ★ The radio currently plugged in, from its USB descriptor — no device open, no permission
 *  prompt. Null when nothing supported is attached. Used to draw the right menus BEFORE the
 *  server exists; the radio's definitive capabilities still come from hwinfo once running. */
export async function getConnectedRadio(): Promise<AndroidConnectedRadio | null> {
  try { return (await Local?.getConnectedRadio?.()) ?? null; } catch { return null; }
}

export function setVibeServerSessionLimit(minutes: number): void {
  try { Local?.setVibeServerSessionLimit?.(minutes); } catch {}
}

// A fresh random 6-digit default PIN. The user can keep it, set their own, or
// disable auth entirely on the sharing screen.
export function randomPin(seed: number): string {
  // Caller passes a seed (e.g. Date.now()) so this stays pure/testable.
  let x = (seed ^ 0x9e3779b9) >>> 0;
  x ^= x << 13; x >>>= 0; x ^= x >> 17; x ^= x << 5; x >>>= 0;
  return String(100000 + (x % 900000));
}

// Format a byte/sec rate for the live telemetry readout.
export function fmtRate(bytesPerSec: number): string {
  if (!bytesPerSec || bytesPerSec <= 0) return '0 KB/s';
  const kb = bytesPerSec / 1024;
  return kb >= 1000 ? `${(kb / 1024).toFixed(1)} MB/s` : `${kb.toFixed(0)} KB/s`;
}


// ── Finding a VibeServer on a typed host ─────────────────────────────────────

/** The range the server itself picks from: `--port` defaults to "the first free
 *  port in 48000-48049", and the multi-radio design puts the hub on 48000 with
 *  one radio per port above it. So the port a user needs is frequently NOT the
 *  48000 that DEFAULT_PORT fills in for a bare hostname. */
const VS_PORT_LO = 48000;
const VS_PORT_HI = 48100;

/**
 * Probe a SINGLE, USER-SUPPLIED host for a VibeServer, so typing just the IP is
 * enough.
 *
 * ★ This is NOT a subnet scan, and the distinction is deliberate: discovery
 * remains advertise-only (`_vibesdr._tcp`, see services/mdns.ts — "the
 * App-Store-clean path... no subnet scanning"). This only ever touches the one
 * address the user typed in, which they could equally have typed a port onto.
 *
 * ★ Identifies via `/vibeserver.json`, which answers definitively and is served
 * even when the host has turned the web client off. A VibeServer older than
 * that endpoint will not be found — it must be reached by typing its port.
 *
 * Returns the LOWEST matching port (the hub, in a multi-radio setup), or null.
 */
export async function findVibeServerPort(host: string): Promise<number | null> {
  const scheme = 'http://';
  const probe = async (port: number): Promise<number | null> => {
    const ctrl = new AbortController();
    // Short: these are LAN hosts, and 101 of them. A port with nothing on it
    // refuses immediately; only a firewalled one burns the whole timeout.
    const timer = setTimeout(() => ctrl.abort(), 1200);
    try {
      const r = await fetch(`${scheme}${host}:${port}/vibeserver.json`, { signal: ctrl.signal });
      if (!r.ok) return null;
      const d = await r.json();
      return d && d.server === 'vibeserver' ? port : null;
    } catch {
      return null;
    } finally {
      clearTimeout(timer);
    }
  };

  // Batched rather than all-at-once: 101 simultaneous sockets is enough to upset
  // a phone's networking stack and some home routers. Ordered batches also mean
  // we can stop at the first hit instead of always paying for the full range.
  const BATCH = 20;
  for (let lo = VS_PORT_LO; lo <= VS_PORT_HI; lo += BATCH) {
    const ports: number[] = [];
    for (let p = lo; p < Math.min(lo + BATCH, VS_PORT_HI + 1); p++) ports.push(p);
    const hits = (await Promise.all(ports.map(probe))).filter((p): p is number => p != null);
    if (hits.length) return Math.min(...hits);
  }
  return null;
}

// ── The multi-radio front door ────────────────────────────────────────────────
//
// ★★★ A V3 SERVER IS A FRONT DOOR THAT OWNS NO RADIO. Every radio lives behind `/r/<id>/…`, so a
//     client that connects to the bare host asks for a radio the door does not have and is
//     refused — as a WebSocket handshake that surfaces as a bare 1006 with no error text, which
//     reads as "the server is down" rather than "choose a radio first". That is exactly how
//     VibeSDR 10.0 fails against the public demo.
//
// ★★ DETECTED FROM `/vibeserver.json`, WHICH WE ALREADY FETCH. The door reports `frontDoor:true`
//    there, so knowing costs no extra round trip; the directory below is fetched only when there
//    is actually something to choose.
//    ★ A MISSING key means "ordinary receiver" — every radio, and every server older than this,
//      omits it. So test `=== true`, never `!== false`.

/** One radio behind a front door, as the directory describes it. */
export type VibeRadio = {
  /** ★ The opaque id, and the ONLY thing that belongs in a URL — serials are deliberately kept
   *  out of them. The door still accepts a serial for old links, but we must not mint new ones. */
  id: string;
  label: string;
  driver: string;
  /** What the hardware can reach, and what the OWNER permits — [[loHz, hiHz], …]. */
  coverage: [number, number][];
  allowed: [number, number][];
  /** True when this radio is behind the admin password (a locked, shared receiver). */
  restricted: boolean;
  /** Owner's cap for this radio. */
  maxUsers: number;
  locked: boolean;
  centreHz: number;
  spanHz: number;
  mode: string;
  // ── the LIVE half, filled in per radio; undefined when that radio did not answer ──
  listeners?: number;
  busy?: boolean;
  waiting?: number;
  /** Seconds until the current occupant's limit expires; -1 = no limit. */
  freeInSec?: number;
  /** ★ False when the radio did not answer at all. A radio that is DOWN must be shown as down,
   *  not quietly rendered as free — "unknown" and "available" are very different promises. */
  reachable: boolean;
};

export type VibeDirectory = { name: string; radios: VibeRadio[] };

const asRanges = (v: any): [number, number][] =>
  Array.isArray(v) ? v.filter(r => Array.isArray(r) && r.length >= 2)
                      .map(r => [Number(r[0]), Number(r[1])] as [number, number])
                   : [];

/**
 * Is this a multi-radio front door, and if so what is behind it?
 *
 * Returns null for an ordinary receiver — the caller then behaves exactly as it always has, which
 * is what keeps single-radio servers unchanged.
 *
 * ★★ THE LIVE HALF COMES FROM EACH RADIO, NOT FROM THE DOOR. The directory is built from the
 *    config file and is honest about being a directory: it knows what exists, not who is
 *    listening. Each radio is its own PROCESS, so only that process knows whether it is busy —
 *    which is also why a radio that is down simply does not answer, and can be SHOWN as down
 *    instead of the directory claiming it is fine.
 * ★ Asked in parallel and independently: one slow or dead radio must not hold up the others.
 */
export async function fetchVibeDirectory(
  baseUrl: string, timeoutMs = 4000,
): Promise<VibeDirectory | null> {
  const base = baseUrl.replace(/\/+$/, '');
  const get = async (path: string, ms: number) => {
    const ctrl = new AbortController();
    const t = setTimeout(() => ctrl.abort(), ms);
    try {
      const r = await fetch(base + path, { signal: ctrl.signal, cache: 'no-store' });
      return r.ok ? await r.json() : null;
    } catch { return null; } finally { clearTimeout(t); }
  };

  const id = await get('/vibeserver.json', timeoutMs);
  if (!id || id.server !== 'vibeserver') return null;
  // ★ Not a door: an ordinary receiver, and the caller must treat it exactly as before.
  if (id.frontDoor !== true) return null;

  const dir = await get('/vibeserver/radios', timeoutMs);
  const list: any[] = Array.isArray(dir?.radios) ? dir.radios : [];
  if (!list.length) return { name: String(dir?.name || ''), radios: [] };

  const radios = await Promise.all(list.map(async (r: any): Promise<VibeRadio> => {
    const live = await get(`/r/${r.id}/vibeserver.json`, 2500);
    return {
      id: String(r.id ?? ''),
      label: String(r.label || r.driver || 'Radio'),
      driver: String(r.driver || ''),
      coverage: asRanges(r.coverage),
      allowed: asRanges(r.allowed),
      restricted: r.restricted === true,
      maxUsers: Number(r.users) || 1,
      locked: r.locked === true,
      centreHz: Number(r.centreHz) || 0,
      spanHz: Number(r.spanHz) || 0,
      mode: String(r.mode || ''),
      listeners: live ? Number(live.listeners) || 0 : undefined,
      busy: live ? live.busy === true : undefined,
      waiting: live ? Number(live.waiting) || 0 : undefined,
      freeInSec: live && typeof live.freeInSec === 'number' ? live.freeInSec : -1,
      reachable: !!live,
    };
  }));
  return { name: String(dir?.name || ''), radios };
}

/** The base URL for one radio behind a front door.
 *  ★ Everything in the client appends to its base URL, so addressing a radio is entirely a matter
 *    of handing it the right one — there is no per-request plumbing to thread through. */
export const radioBaseUrl = (baseUrl: string, id: string) =>
  `${baseUrl.replace(/\/+$/, '')}/r/${id}`;
