/**
 * spectrum.ts — VibeServer spectrum WebSocket client (browser).
 *
 * Browser port of src/services/UberSDRClient.ts, trimmed to what the shim
 * actually speaks. Shim reference: android/app/src/main/cpp/local_sdr_shim.cpp
 *
 *   /ws/user-spectrum
 *     <- text  {"type":"config"|"hwinfo"|"rds"|"pong", ...}
 *     <- bin   'SPEC' frames (22-byte header + binCount u8 bins)
 *     -> text  {"type":"zoom"|"tune"|"mode"|"bandwidth"|"gain"|... }
 *
 * Two things here are load-bearing and easy to get wrong:
 *   1. SPEC bins arrive in FFT order (DC first) — they MUST be rotated by
 *      binCount/2 to draw left-to-right.
 *   2. Zoom/pan sends are coalesced. Every view request triggers a config echo
 *      from the server; an un-throttled drag fires at 60–120 Hz and floods the
 *      link. Keep _sendView.
 */

import { nrMsg, notchMsg, type ClientNrWant } from './clientNr';
import { parseWide, WIDE_MAGIC, type WideRow } from './wfWide';
import { guard, guardCallbacks, noteFault, msgKind } from '../../../src/services/faultLog';
import { mapRows } from './memBudget';
import { DabWideJoin } from '../../../src/services/dabWideJoin';
import { DabAssembler } from '../../../src/services/dabAssemble';
import { AdsbInfoStore, type AdsbInfo } from '../../../src/services/adsbInfo';
import { AdsbDeltaStore } from '../../../src/services/adsbDelta';   // ★★ V12 beta96 ADS-B as deltas
import { ismSanitise, type IsmReport } from './ismWire';
import { ndbSanitise, type NdbReport } from './ndb';
import { aisSanitise, type AisReport } from './trackWire';   // ★★ 12-13 not tracks.ts (the map's look, loaded with the map)
import { parseAvReport, type AvReport } from '../../../src/services/aviation';   // ★ V12 the aircraft datalink
import { parseSondeReport, type SondeReport } from '../../../src/services/sondes';   // ★ V12 radiosondes
import { vorMapSanitise, type VorMapReport } from '../../../src/services/vorMap';   // ★ V12 the VOR / ILS map
import { parseSatHybrid, parseSatSingle, type SatHybridInfo, type SatSingle } from '../../../src/services/satSingle';   // ★★★ beta96 single mode: satellites
import { parseSatList, parseSatPicked, parseSatReadout, parseSatTrack, parseSatVfoB, SatFollowDial, satPickMsg, satDopplerMsg, satVfoBMsg, SAT_DROP_MSG, SAT_VFOB_OFF_MSG, type SatList, type SatPicked, type SatReadout, type SatTrack, type SatVfoB } from '../../../src/services/satellites';   // ★ V12 satellites
import { parseSatPlaceReply, satPlaceMsg, type SatPlaceReply } from '../../../src/services/satPlace';   // ★★ b101 VibeServer Simple
import { parseDecShared, type SharedDecoder } from '../../../src/services/sharedDecoders';   // ★★★ the room's decoder (2026-11-24)
import { TunePacer, tunePaceMs, healthThrottled } from '../../../src/services/tunePace';
import { heartbeat } from './keepAlive';   // ★★★ the ping on a worker's clock — a hidden tab's timers are throttled (WEB-KEEPALIVE.md)
import { vsSquelchMsg, vsSqlOn } from '../../../src/services/vibeSquelch';
import { type WatchState, watchSanitise } from './vfoAB';
import { vfoBDspMsg } from './vfoDsp';   // ★★★ beta93 VFO B's own NR / notch / blanker on the wire
import { clampBalance } from '../../../src/services/dualMix';
import { roomMode, roomPassband } from '../../../src/services/roomPassband';
import { parseAsk, askLocked, askHoldsFrame, setChatLangInputs, type AskState } from '../../../src/services/dialChat';
// ★★★ AN ICOM (driver "icom", RECEIVE ONLY) — the shared contract module the app reads too (ONE RULE, TWO READERS).
import { parseIcomStatus, icomControlMsg, nearestSpanIndex, spanStep,
         type IcomStatus, type IcomRadio, type IcomControlFields } from '../../../src/services/icomRadio';

import type { DrmState } from './drm';
import { drmIqSanitise, type DrmIq } from '../../../src/services/drm';
import { AM_SYNC_PASSBAND, AM_SYNC_MAX_BW, parseAmSync, type AmSyncState } from '../../../src/services/amSync';
import { parseAutoBwModes, parseBwAuto, type BwAutoState } from '../../../src/services/bwAuto';
import { parseBinaural, binauralMsg, type Binaural } from './binauralModes';   // ★★ b101 Binaural AM / I/Q   // ★★ V12 the AUTO key
// ★★ V12 FreeDV digital voice — the shared rules (src/services/freedv.ts): the report, the sideband, the sub-mode message
import { parseFreeDv, freedvPassband, freedvSidebandAt, freedvSubMessage,
         type FreeDvState, type FreeDvChoice, type FreeDvSideband } from '../../../src/services/freedv';
// ★★ V12 M17 digital voice — the shared rules (src/services/m17.ts): the report, its passband, the report request
import { parseM17, M17_PASSBAND, m17StatusMessage, type M17State } from '../../../src/services/m17';
// ★★ V12 digital-voice ID (DMR, D-STAR, YSF, NXDN, dPMR — never the voice): src/services/dvsig.ts
import { parseDvsig, DVSIG_PASSBAND, dvsigStatusMessage, dvsigPinMessage, type DvState, type DvPin } from '../../../src/services/dvsig';
import type { WholeKind } from '../../../src/services/wholeModeResume';   // ★ V12: coming back to a whole-radio mode
// ★ V12 synchronous AM: sau / sal / ecssu / ecssl / amst (src/services/amSync.ts) — offered only where the server lists them
// ★ V12 FreeDV: 'freedv' — offered only where the server lists it (freedvOffered)
export type SDRMode = 'usb' | 'lsb' | 'am' | 'sam' | 'fm' | 'nfm' | 'cwu' | 'cwl' | 'wfm' | 'drm'
                    | 'sau' | 'sal' | 'ecssu' | 'ecssl' | 'amst' | 'dsb' | 'freedv' | 'm17' | 'dvsig';

/** The server applies these on every mode change and never reports bandwidth
 *  back, so the client mirrors the table to stay in sync. */
export const MODE_BANDWIDTHS: Record<SDRMode, [number, number]> = {
  ...AM_SYNC_PASSBAND,   // ★ V12 synchronous AM (amSync.ts): AM-shaped ±5 kHz, ECSS one-sided like SSB
  usb: [50, 2700],     lsb: [-2700, -50],
  am:  [-5000, 5000],  sam: [-5000, 5000],
  cwu: [-200, 200],    cwl: [-200, 200],
  fm:  [-6000, 6000],  nfm: [-5000, 5000],
  wfm: [-100000, 100000],
  // ★ V12 DRM: the server cuts its own 10 kHz channel (spectrum occupancy 3, ±5 kHz about the dial); shown as such
  drm: [-5000, 5000],
  // ★ V12 FreeDV: an SSB passband on the side the SERVER demodulates — USB here; setMode and the report put it on the
  //   right side (freedvPassband / freedvSidebandAt: USB on every band since FreeDV 3.0)
  freedv: [50, 2700],
  // ★ V12 M17: its 9 kHz channel — drawn only; the server keeps the receiver's 12.5 kHz whatever width is sent
  m17: M17_PASSBAND,
  dvsig: DVSIG_PASSBAND,   // ★ V12 DV ID: the 12.5 kHz channel the server keeps
};

/** ★★★ THE NARROWEST WFM PASSBAND (total width, Hz) — mirrors RxPipeline::kWfmMinBwHz, which the
 *  server clamps to anyway. Below it the discriminator makes distortion, not audio (a broadcast
 *  carrier swings ±75 kHz; the narrowest real FM-DX filter is ~55 kHz). Enforced here too so the
 *  slider, a bookmark or a shared link can never show a width the server is not running. */
export const WFM_MIN_BW_HZ = 40_000;

/** ★★★ THE WIDEST PASSBAND (total width, Hz) VibeServer builds per mode — mirrors
 *  RxPipeline::maxBwHz, which the server clamps to anyway. Past the sliders a width's cost is not
 *  linear (USB at 500 kHz measured 55x its default; test-passband-cost.cpp), so the server refuses
 *  it; mirrored here so a bookmark, a shared link or a typed width shows what is actually running. */
export const MODE_MAX_BW_HZ: Record<SDRMode, number> = {
  ...AM_SYNC_MAX_BW,   // ★ V12 synchronous AM (RxPipeline::maxBwHz)
  usb: 12_000, lsb: 12_000, cwu: 12_000, cwl: 12_000,
  am:  48_000, sam: 48_000,
  fm:  64_000, nfm: 64_000,
  wfm: 500_000,
  drm: 10_000,   // ★ V12 DRM: fixed — the receiver cuts its own channel; the width row is hidden in DRM
  freedv: 3_000,   // ★ V12 FreeDV: fixed by the server (the modem's channel); the width row is hidden in FreeDV
  m17: 9_000,      // ★ V12 M17: fixed by the server (the receiver's channel); the width row is hidden in M17
  dvsig: 12_500,   // ★ V12 DV ID likewise
};

/** A passband the server will honour as given: WFM narrower than WFM_MIN_BW_HZ is widened about its
 *  own centre; any mode wider than MODE_MAX_BW_HZ is scaled down about the carrier (both edges by
 *  the same factor, so the carrier keeps its place inside it). */
export function clampPassband(mode: SDRMode, low: number, high: number): [number, number] {
  if (mode === 'wfm' && high - low < WFM_MIN_BW_HZ) {
    const extra = (WFM_MIN_BW_HZ - (high - low)) / 2;
    return [low - extra, high + extra];
  }
  const max = MODE_MAX_BW_HZ[mode];
  if (max && high - low > max) {
    const k = max / (high - low);
    return [low * k, high * k];
  }
  return [low, high];
}

const SPEC_MAGIC    = 0x43455053; // 'SPEC' little-endian
const FLAG_FULL_U8  = 0x03;
const U8_DBFS_OFFSET = -256;      // dBFS = u8 - 256

const VIEW_SEND_MS   = 33;
const VIEW_SETTLE_MS = 300;
// Gain is a USB CONTROL TRANSFER on the same bus as the IQ stream, so it is far
// more expensive than a view change — throttle it much harder. See setHwGain().
const GAIN_SEND_MS   = 120;
const MIN_SPAN_HZ    = 6_000;     // max-zoom floor; deeper looks frozen/artefacted

/** ★★ V12 hwinfo `afc` — the server's automatic frequency correction (vibe_afc.h LocalSdrShim::afcJson). */
export interface AfcState {
  available: boolean;
  on: boolean;
  state: 'off' | 'learning' | 'checking' | 'applied' | 'suspended';
  ppm: number; inForce: number; manual: number; cap: number;
  at: number; now: number; reverts: number;
  source: string; line: string; why: string;
  pll?: string;   // ★ beta79: "PLL −45.0 Hz removed" — an RTL's tuning step taken out of the IQ (absent otherwise)
}

export interface Config {
  centerFreq: number;
  binCount: number;
  binBandwidth: number;
  totalBandwidth: number;
  maxBandwidth: number;
  /** The server's own demodulator, if it reported one — authoritative for a fresh client's mode. */
  serverMode?: string;
  /** ★ Where the RADIO is actually tuned (Hz), from the server. Distinct from centerFreq, which
   *  is the VIEW centre — on a locked receiver the view sits at the locked centre while the VFO
   *  is wherever the owner's landing frequency put it. A first-time visitor has nothing
   *  remembered, so without this it parked on the view centre instead of where it was sent. */
  serverVfo?: number;
  /** ★ An Icom: the RADIO's own mode name ("usbd", "rtty", "cwr") beside the client-vocabulary `serverMode`. */
  radioMode?: string;
  /** ★ config.icom — the server is serving an Icom transceiver (the same fact as hwinfo.radio.driver). */
  icom?: boolean;
}

export interface RdsMeta {
  stereo: boolean;
  ps: string;
  radiotext: string;
  pi: number;
  ecc: number;
  /** Block error rate %, -1 = the decoder has not seen a full window yet. */
  ber: number;
  /** Recovered 57 kHz level relative to the pilot, dB (-99 = nothing). */
  sig: number;
  /** ★ TP · TA · AF for the station bar (servers from B17). Absent = this server cannot say. */
  flags?: { tp: boolean; ta: boolean; af: boolean };
  /** ★★ 12-12 RadioVIS for this station (the broadcaster's programme picture + text, from the internet), relayed by a
   *  VibeServer that follows it (vibeserver/radiovis.h fmWant). Only while there is something. */
  prog?: { img: string; text: string };
  /** ★ US call letters the PI encodes — sent only by a server that knows it is in the US (RC30). */
  call?: string;
}

/** The fields the normal RDS path discards, plus the constellation. */
export interface RdsExt {
  /** ★ TEF-style automatic demodulator bandwidth: whether it is on, and the width it settled on
   *  (Hz). Carried beside mpxSnr because that is the figure that decides it. */
  autobw?: boolean;
  autobwHz?: number;
  autobwStyle?: number;   // ★★★ b103
  /** ★ What IMS's multipath suppression is asking of the L-R corner (Hz); 0 = not acting, or the
   *  noise curve had already asked for narrower, in which case IMS is not the reason for it. */
  imsBlend?: number;
  /** Why IMS is not acting: 1 off · 2 CEQ has the job · 3 nothing to treat · 4 NR already narrower. */
  imsWhy?: number;
  pty: number; tp: number; ta: number; ms: number; di: number;
  // ★ The same five UNCONFIRMED — what is arriving right now, whether or not it passed
  // confirmation. Always sent; the RAW/CONFIRMED choice is entirely the client's.
  ptyRaw: number; tpRaw: number; taRaw: number; msRaw: number; diRaw: number;
  ct: number;            // minutes since UTC midnight, -1 = none
  ctoff: number;         // local offset, half-hours
  af: number[];          // kHz, CONFIRMED only
  afseen: number;        // distinct frequencies glimpsed, confirmed or not
  /** Every AF glimpsed as [kHz, confirmed] — so the list can be drawn with a tick each rather
   *  than reduced to a score. On a noisy station the unconfirmed entries are usually phantoms
   *  manufactured by block errors, and only the list shows WHICH frequencies they are. */
  afAll: [number, number][];
  grp: number[];         // 32 counters, gtype*2+version
  gtot: number;
  rtpTitle: string;      // RT+ tagged title (ODA 4BD7)
  rtpArtist: string;     // RT+ tagged artist
  longPs: string;        // 32-character Long PS (group 15A)
  ptyn: string;          // programme type NAME (10A) — the station's own words
  lang: number;          // RDS language code (1A variant 3)
  pinDay: number; pinHour: number; pinMin: number;
  eon: { pi: string; ps: string; af: number; ta: number }[];
  oda: { aid: string; grp: number }[];
  phase: number;         // RDS-to-pilot phase, degrees (-1 = no lock)
  /** ★ Signed, (−90, +90], + = RDS leads 3 × pilot (2026-10-10) — absent from older servers. See sdrProtocol.ts. */
  phaseSigned?: number;
  /** ★ LEFT / RIGHT peak deviation, kHz (2026-10-10) — absent when not measured. See src/services/lrMeter.ts. */
  lDev?: number; rDev?: number;
  phaseCoh: number;
  /** deg/s the RDS-to-pilot phase is turning. >0 means the station's encoder is not locked
   *  to its own pilot — a transmitter fault, not a reception one. */
  phaseDrift: number;      // 0..1 — how steady that phase is; below ~0.35 it is meaningless
  pilotDev: number;      // pilot injection, kHz deviation (spec 6.0–7.5)
  /** ★ Is the stereo PLL locked. Distinct from the constellation's lock, which is RDS —
   *  one word for two different failures misled the panel's own author. */
  pilotLock: boolean;
  rdsDev: number;        // RDS injection, kHz deviation (typical 2–4, max 5.6) — AVERAGED estimate
  /** ★★ The MEASURED PEAK RDS deviation — no assumed crest factor. `rdsDev` beside it scales a
   *  mean envelope by a fixed 1.520, which Hans's Pira table shows should be ~1.770 on real
   *  broadcasts: a 16.4 % under-read, the "~1.3 dB low against a Pira" the engine already knew
   *  about and wrongly blamed on a signal-path loss. Where the two disagree, THIS is the one an
   *  analyser agrees with. 0 = not measured (draw a dash, never a zero). */
  rdsDevPeak: number;
  /** ★★ THE UNCORRECTED average — `rdsDev` with the guard-band noise subtraction skipped and
   *  nothing else changed. A CALIBRATION CONTROL, not a third reading: the two together say
   *  whether the ~16 % deficit against MpxTool lives in the subtraction or in the 1.520 crest
   *  factor. Shown only when it differs from `rdsDev`. 0 on a server older than 5.6.56. */
  rdsDevRaw: number;
  /** Pilot against the transmitted-silence gap at 15–19 kHz, dB. NOT a textbook SNR — the
   *  measuring filter's own leakage caps it near 34 dB — but a real figure of merit, and the
   *  thing that drives high-blend and the audio high-cut. */
  mpxSnr: number;
  /** Envelope-AM depth: 0 for a clean carrier, rising with a REFLECTION. An FM carrier leaves the
   *  transmitter at constant amplitude, so this is damage done by the channel — multipath, not
   *  weakness. The two want opposite treatments, which is why it is measured separately. */
  multipath: number;
  /** Whether `multipath` means anything. Below ~12 dB MPX S/N the noise correction is subtracting
   *  nearly everything it measured, so the residual is the difference of two large numbers — a
   *  confident-looking figure about nothing. "Cannot tell" is an honest answer; a number is not. */
  multipathOk: boolean;
  /** Whether there is a usable 19 kHz pilot at all. Both mpxSnr and multipath are ratios against
   *  it, so with no pilot they are arithmetic rather than measurement — 70 dB and 580% together. */
  snrOk: boolean;
  hiCutLmr: number;      // where high-blend has rolled the stereo difference off, Hz
  hiCutAud: number;      // where the audio high-cut is sitting, Hz
  /** dB the signal would GAIN by narrowing the IF to ifCand. Positive = narrowing helps. Measured
   *  on a shadow copy of the live signal, so it is this aerial's answer, not a lab's. */
  ifGain: number;
  ifCand: number;        // the candidate IF width being evaluated, Hz
  /** The IF width in use now, Hz. 0 = wide open. `ifGain` is always "the OTHER option minus the
   *  current one", so this says which way round to read it. */
  ifBw: number;
  /** CEQ engaged, and the multipath depth measured AFTER it — against `multipath`, which is what
   *  arrived. Two numbers so the equaliser is judged on what it achieved, not on having run. */
  ceqOn: boolean;
  ceqAfter: number;
  /** Fraction of samples the noise blanker is excising, 0..1. Says whether impulse noise is even
   *  a problem here — otherwise a guess. */
  nbRate: number;
  /** Why CEQ is not running: 0 running, 1 off, 2 signal too weak, 3 nothing to correct. */
  ceqWhy: number;
  xy: number[];          // interleaved x,y as signed bytes (x100)
  mpx: number[];         // MPX spectrum, dB per bin, DC..100 kHz
  /** The composite eye: eyeW*eyeH intensities, row 0 = top (+peak), one character per cell
   *  from a fixed 64-character alphabet (EYE_ALPHABET in main.ts, kEyeAlphabet on the server —
   *  they must match). eyeDev is the kHz deviation full scale currently represents, because
   *  the plot autoscales. */
  /** One grid per component — [0] pilot 19 kHz, [1] stereo L-R 38 kHz, [2] RDS 57 kHz. Drawn
   *  ADDITIVELY they reproduce the composite picture, with the colour saying what makes each
   *  part of it. All three share one scale, so a weak component genuinely looks weak. */
  eyeP: string;
  eyeS: string;
  eyeR: string;
  eyeW: number;
  eyeH: number;
  eyeDev: number;
  /** Per-component deviation, kHz: pilot, stereo, RDS. */
  eyeAmp: number[];
  /** Total peak deviation of the whole composite INCLUDING audio, kHz. 75 is the limit. */
  mpxDev: number;
  /** ★ The STEADY figure: the 1.5 s average of the same 50 ms window maxima. Until 2026-09-25
   *  `mpxDev` carried THIS and called it peak, which is why the meter agreed with MPX Tool on
   *  processed programme and read about half the true peak on classical and speech. 0 = an older
   *  server that does not send it — draw no avg clause at all rather than "avg 0". */
  mpxAvg: number;
  /** The peak hold — a much slower decay than mpxDev. ★★ THE DIGITS SHOW THIS: a true peak moves
   *  far too fast to read as a number ("the number looks like a stopwatch" — Stuart, 2026-09-25).
   *  The bar follows mpxDev; this is the figure that sits still long enough to be read. */
  mpxHold: number;
  /** What the deviation bar removed as noise, kHz rms in its 66 kHz measurement band. 0 = not measured. */
  mpxNoise: number;
  /** ★★ MPX POWER, ITU-R BS.412 — dB against a ±19 kHz sine, mean over a rolling 60 s (MPXtool's
   *  "Power"). `mpxPowS` = seconds the mean covers; 0 = none yet, or an older server. */
  mpxPow: number;
  mpxPowS: number;
}

/** What the RUNNING receiver can actually do. A dongle and an RSP are different radios with
 *  different controls, and a client that assumes one will misrepresent the other. */
export interface RadioCaps {
  driver: 'rtl' | 'sdrplay' | 'airspyhf' | string;
  model?: string;
  lnaStates?: number;
  ifGrMin?: number;
  ifGrMax?: number;
  rfNotch?: boolean;
  dabNotch?: boolean;
  biasT?: boolean;
  /* ── SDRplay, the rest of the front end (2026-09-25) ───────────────────────────────────────
   * ★★★ THESE REACHED THE APP AND NOT THE BROWSER. The antenna selector, HDR, the AM notch and
   *  the reference output were built for GitHub #29 and wired into the phone's hardware panel
   *  only, so every listener on the web client — the one client nobody has to install — still had
   *  an RSPdx with no way to choose its aerial. Stuart, 2026-09-25: "make sure vibeserver inside
   *  android and everywhere else also has all the new controls for sdrplay and airspy".
   * ★★ Presence and STATE are separate fields throughout, exactly as the switches above: a radio
   *    that lacks HDR gets no HDR button rather than a dead one (AGENTS.md — never offer a control
   *    whose every use is a no-op), and only the radio knows which it is. */
  antennas?: string[];      // the ports this model actually has; <2 = nothing to choose
  antenna?: string;         // the one selected now
  antennaLocked?: boolean;  // the owner pinned it — admin only
  /** ★ V12 the owner's names for these ports, keyed by port ({"RX2":"Discone"}) — src/utils/antennaPortNames.ts. */
  antennaNames?: Record<string, string>;
  /** ★ b101 what each port covers, the preference order and whether the server switches by itself
   *  (vibe_antenna_ports.h hwinfoJson) — read with src/utils/antennaPortNames.ts coverageFrom. */
  antennaPorts?: unknown;
  /** ★ b101 "switchable" | "band-fixed" | "single" and, band-fixed, the inputs the hardware picks by frequency. */
  antennaMode?: string;
  bandInputs?: unknown;
  /** ★ Present when the aerials come from an external switch (2026-10-09): connected to its broker, and whether the
   *  read-back is clear ("ok"), unknown, or shows several on at once. */
  antennaSwitch?: { connected: boolean; state: 'ok' | 'unknown' | 'several'; error?: string };
  hdr?: boolean;            // has the dx family's high-dynamic-range path
  hdrOn?: boolean;
  amNotch?: boolean;        // has the MW notch (separate from the broadcast RF notch)
  amNotchOn?: boolean;
  extRef?: boolean;         // has a 24 MHz reference output
  extRefOn?: boolean;
  /* ★ V12 USRP B2xx (driver 'usrp'): the radio's OWN AGC (the AD9361's — not VibeAGC), offered only when the radio
   *  accepted it (hwAgc), and its reference as the owner set it in Setup (read-only here). */
  hwAgc?: boolean; agcOn?: boolean;
  /** ★ 12-19 a USRP's AUTO is VibeAGC (our loop), not the AD9361's own. Absent = an older server: the chip's. */
  vibeAgc?: boolean;
  clockSources?: string[]; clock?: string; refLocked?: boolean; gpsdo?: boolean; gpsLocked?: boolean;
  /** ★ VibeAGC (SDRplay): the owner's choice (0 auto · 1 VibeAGC · 2 the SDRplay's own) and what AUTO resolves to with
   *  this server's driver — the radio menu's AGC row (2026-10-30). Absent from an older server: no row is drawn. */
  vagcMode?: number; vagcAuto?: boolean;
  // ── Airspy HF+ ────────────────────────────────────────────────────────────
  attSteps?: number;      // count of attenuator positions (9 = 0..8)
  // ★ HackRF (EXPERIMENTAL): three MANUAL stages and no AGC. `amp`/`lna`/`vga`/`biast` are the
  //   radio's CURRENT state, sent because the two switches are set from the hardware and never
  //   from a saved preference — the amp is the part of a HackRF that most commonly dies.
  hrfAmp?: boolean; hrfLna?: boolean; hrfVga?: boolean; hrfBiasT?: boolean;
  amp?: number; lna?: number; vga?: number; biast?: number;
  attStepDb?: number;     // dB per step (6)
  /* ── Airspy R2 / Mini ──────────────────────────────────────────────────────
   * ★ The three stage values here are the radio's CURRENT state, like the HackRF's above and for
   *   the same reason: two of them can be driven by the radio's own AGC, so a saved preference
   *   would be a guess about a number the hardware owns. `lna`/`vga` are shared with the HackRF
   *   block — the same words for the same stages — and `mixer` is this radio's third.           */
  gainPresets?: number;   // positions on the preset curve (22 = 0..21)
  stageMax?: number;      // top of each manual stage (15)
  curve?: 'linearity' | 'sensitivity' | string;
  gainMode?: number;      // ★ 0 sensitive, 1 linear, 2 free — SDR++'s three modes
  /** ★★ The owner's per-band rule on THIS band (vibe_airspy_limit.h): the band's curve, the top
   *  position (LIMIT) or the fixed one (LOCK). null = no rule here, every control as normal.
   *  Absent on every radio but the R2 / Mini. */
  aspLimit?: { curve: 'linearity' | 'sensitivity'; max: number; locked: boolean } | null;

  lnaAgc?: boolean;       // the radio's own AGC for the LNA...
  mixerAgc?: boolean;     // ...and for the mixer. The VGA has none.
  mixer?: number;
  packing?: boolean;      // USB sample packing is ON
  hasBiasT?: boolean;
  hasPacking?: boolean;
  /** ★ 24-1800 MHz, so the direct-sampling row must not be drawn for it — see applyRadioCaps. */
  noDirectSampling?: boolean;
  hfLna?: boolean;        // has the +6 dB preamp
  hfAgc?: boolean;        // has its own AGC
  agcThreshold?: boolean; // ...with a low/high threshold
  calPpb?: boolean;       // calibration is in parts per BILLION, not ppm
  rates?: number[];       // the rates THIS radio offers, ascending
  /** ★ Tunable windows, Hz. An HF+ Discovery has a REAL GAP at 31-60 MHz — not a weak spot,
   *  absent — so a client that does not know will let a user park on a dead frequency. */
  ranges?: [number, number][];
}

/** ★ One aircraft in an ADS-B report — dump1090 aircraft.json field names; absent = unknown (docs/v12/ADSB.md). */
/** ★ V12 aircraft data: the details the server sends ONCE per aircraft (adsb_info, adsbInfo.ts), merged in. */
export interface AdsbAircraft extends AdsbInfo {
  hex: string; flight?: string; category?: string;
  lat?: number; lon?: number; seen_pos?: number;
  alt_baro?: number | 'ground'; alt_geom?: number;
  gs?: number; track?: number; mag_heading?: number; tas?: number; ias?: number;
  baro_rate?: number; squawk?: string; emergency?: string | number;
  seen?: number; messages?: number; rssi?: number; snr?: number;   // ★ beta96 snr: dB over the 1090 MHz floor
  /** ★ how far the server has followed it, NM — the sum of its position steps (vibe_adsb.h setPos) */
  tracked_nm?: number;
}
/** ★ The ADS-B report, once a second while the receiver is in ADS-B (docs/v12/ADSB.md). */
export interface AdsbReport {
  now?: number; messages?: number; aircraft: AdsbAircraft[];
  /** ★★ beta98-2 how many aircraft the server held when it (or this browser, past its map ceiling) sent fewer — "N of M" */
  acTotal?: number;
  rate?: number; noise?: number; msgRate?: number; dropped?: number;
  /** ★ % of the promised samples the server's decoder RECEIVED over ~10 s; -1 until known (vibe_adsb_capture.h). */
  capture?: number;
  /** ★ the gain ADS-B is at (dB), whether the server is choosing it (gainAuto 1) and still measuring (gainBusy 1) */
  gain?: number; gainAuto?: number; gainBusy?: number;
  /** ★ why the server's rule chose this gain, a short line (vibeadsb::GainControl::why) — only while it is automatic */
  gainWhy?: string;
  /** ★★ the owner's warning: at full gain and hearing little — the antenna or feed may be faulty (GainControl::warning) */
  feedWarn?: string;
}

/** What the server reports about a DAB multiplex. Every field is MEASURED — see briefs/BRIEF-dab.md;
 *  nothing here is inferred, which is the standard the Advanced RDS panel already sets. */
export interface DabState {
  /** ★★ V12 OWN STATION (docs/v12/DAB-OWN-STATION.md): a pick is this listener's own (`own.on`); every service playing on
   *  this radio and its listener count; the service THIS listener hears. Absent on an older server. */
  own?: { on: boolean; n: number; limit: number };
  playing?: { sid: number; n: number }[];
  mine?: number;
  channel: string; centreHz: number; label: string; eid: number;
  locked: boolean; nullDepthDb: number; offsetHz: number; offsetPpm: number;
  carrierShift: number; prs: number;
  fibOk: number; fibTotal: number; fibRate: number; frames: number;
  sid: number; bitrate: number; protection: string;
  services: { sid: number; label: string; codec: string; subch: number; short?: string; pty?: number;
              slides?: boolean; kbps?: number; prot?: string; cuStart?: number; cuSize?: number;
              scids?: number; ecc?: number; dls?: string; dlsAge?: number; logoAir?: boolean; logoSlide?: boolean; ptyDyn?: boolean;
    /** FIG 0/6 + 0/21: the FM stations that are this programme and the other DAB services carrying it. */
    pi?: number[]; fm?: number[]; linkSids?: number[]; linkHard?: boolean; linkActive?: boolean; piImplicit?: boolean }[];
  /** The playing service's codec as DECODED (super frame / Layer II header), not as promised. */
  /** True while the server is still measuring the decoder's real output rate (the start-up glide). */
  aacSettling?: boolean;
  codecDetail?: string; audioRateHz?: number; coreRateHz?: number; sbr?: boolean; ps?: boolean; audioCh?: number;
  /** ★ The playing service is stereo, from its own audio headers (absent while acquiring, and from
   *  servers before 2026-10-01) — the stereo light in DAB; src/services/dabTypes.ts dabServiceStereo. */
  stereo?: boolean;
  /** Layer II only: the header's mode (0 stereo, 1 joint, 2 dual channel, 3 mono). */
  mp2Mode?: number;
  ecc?: number; cif?: number; mci?: boolean; nsvc?: number;
  /** Transmitter Identification: which transmitters of the SFN the null symbol says we hear. */
  /*  ★ `c` (2026-11-04): 1 = resolved from a SHARED Sub Id (several sites on one comb) by the transmitter
   *    directory; 2 = one of several candidates on a shared Sub Id where no directory covers the ensemble.
   *    Absent = measured on its own. */
  /*  ★★ `o` (2026-11-15): the line's place in the server's list (the order codes were confirmed). `tiiHeld`: the listed
   *    codes NOT on the air now ("signal lost"), at their last reading, until the server expires them (5 min,
   *    vibe_dab_tii.h TiiTrack). Its presence means the server keeps the list: a panel draws it and remembers nothing. */
  tii?: { main: number; sub: number; db: number; site?: string; area?: string; km?: number; lat?: number; lon?: number; ambiguous?: boolean; c?: number; o?: number; erpKw?: number; htM?: number; htRef?: string }[];
  tiiHeld?: { main: number; sub: number; db: number; site?: string; area?: string; km?: number; lat?: number; lon?: number; ambiguous?: boolean; c?: number; o?: number; erpKw?: number; htM?: number; htRef?: string }[];
  /** Signal analysis: MER (dB), raw MSC bit error rate, PRS impulse response (128 x uint8 dB
   *  bins, 4 samples each, 255 = peak), constellation (192 int8 x,y pairs, ideal radius 60). */
  mer?: number; mscBer?: number; irPeak?: number; ir?: number[]; iq?: number[];
  /** V12: the DAB+ decoder in use, its CPU (% of a core) and the units it concealed (FAAD2). */
  aacDec?: string; aacCpu?: number; aacConcealed?: number; aacDropped?: number;
  /* ★ The diagnostics the server has sent all along and the client never typed. `rfCentreHz` is
   *  what the RADIO is on, beside `centreHz` which is what was asked for — the one pair that told
   *  the 2026-09-04 bring-up apart from a dead decoder (see vibe_dab_service.h). */
  rfCentreHz?: number; rfRateHz?: number;
  prsRef?: number; prsRatio?: number; erased?: number; reacquires?: number; syncJumps?: number;
  rsFixed?: number; rsLost?: number; sfOk?: number; sfTried?: number; sfFireBad?: number;
  auIn?: number; auBad?: number;   // ★ DAB+ access units due / failed CRC (RC17+)
  /** ★ The decoder's PCM output counter (cumulative frames pushed, DAB+ and MP2 alike) — the
   *  digital flow: audio exists at the server when this is climbing, whatever the player does. */
  pcmPushed?: number;
  mp2In?: number; mp2Bad?: number; mp2Concealed?: number; mp2NoSync?: number;
  /** MP2 sub-band groups whose scale-factor CRC failed and kept their last good factors. */
  scfConcealed?: number;
  dls?: string; dlsCrcOk?: number; dlsCrcFail?: number;
  /** ★ DL Plus (TS 102 980): the station's own division of the label into artist, title and the
   *  rest — DAB's RT+, keyed by name. `dlpRunning` false means the ITEM has ended (an ad break,
   *  the news) under a label the station has not cleared. */
  dlp?: Record<string, string>; dlpRunning?: boolean;
  /** ★ Announcements (FIG 0/18 and 0/19). `announce` is what is ON AIR now and relevant to the
   *  tuned service (plus any alarm, which is relevant to everyone); `announceSupport` is what this
   *  service can carry at all. Reported only — switching the audio would hijack a shared VFO. */
  announce?: { cluster: number; types: string[]; subChId: number; on: string; alarm: boolean }[];
  announceSupport?: string[];
  /** ★ The multiplex's own schedule (TS 102 371 Programme Information). `epgPi` counts the PI
   *  objects seen — zero everywhere in the UK, which is why the row says so rather than hiding. */
  epgPi?: number;
  /** ★ 12-12 `img`: the programme's own picture (an http(s) URL or a carousel object name → /vibeserver/dabmot?name=). */
  epgNow?:  { name: string; desc: string; at: string; mins: number; lto: number; img?: string };
  /** ★★ 12-12 RadioVIS / internet programme info for the TUNED service, relayed by a VibeServer that follows it
   *  (vibeserver/radiovis.h): the image URL and the text, only while there is something. Absent on older servers. */
  prog?: { img?: string; text?: string; src?: string };
  epgNext?: { name: string; desc: string; at: string; mins: number; lto: number };
  /** ★ Categorised slideshow (TS 101 499 5.3.5): a browsable gallery rather than one picture
   *  replacing the last. `slideAlert` 1 is an emergency warning (table 4). */
  slideCats?: { id: number; title: string; slides: { n: string; i: number }[] }[];
  slideAlert?: number; slideClick?: string;
  /** The RDS equivalents the ensemble broadcasts: clock (FIG 0/10), local offset, other blocks (0/21). */
  mjd?: number; utc?: string; lto?: number; altHz?: number[];
  /** A regulator's licensed sites for this ensemble (nearest first when the receiver's position is known).
   *  `code` is the TII ("" when the source has none); `src` whose record it is — absent = Ofcom (older servers). */
  licensed?: { site: string; area: string; code: string; km: number; src?: string; erpKw?: number; htM?: number; htRef?: string }[];
  /** The newest slideshow image off the air for the playing service; fetch /vibeserver/dabslide?h= (or ?seq= from an older server) — see dabSlide.ts. */
  slide?: { seq: number; mime: string; bytes: number; name: string; h?: string };   // ★ h: dab=2 only — see dabSlide.ts
  motGroups?: number; motCrcFail?: number; motObjects?: number;
  spi?: { sid: number; packets: number; groups: number; crcFail: number; lost: number; dir: boolean; named: number; complete: number; logoSvcs: number };
  tiiDiag?: { comb: number; f4s: number; f45: number; frames: number; act?: number; n?: number };
  aacRateHz?: number; aacCh?: number; aacServerSide?: boolean;
  dropped?: number;
  /** Set (to the length snprintf wanted) when the server had to send a stub instead of the block. */
  truncated?: number;
  /** Client-side: the list is the last good one, held while the server reports none. */
  held?: boolean;
  /** ★ V12: the server opened on 12B with no scan list and no national multiplex for its country (vibe_dab_landing.h) —
   *  the box says "no scan yet" (dabUnscannedLine). Absent on an older server = false. */
  unscanned?: boolean;
}

export interface SpectrumCallbacks {
  onBins?:   (bins: Float32Array, centerHz: number, bwHz: number) => void;
  /** ★ V12 the full-capture row (SPWB, wfWide.ts): the WHOLE capture, coarse, while the view is narrower than it. */
  onWide?:   (row: WideRow) => void;
  onConfig?: (cfg: Config) => void;
  /** ★ 12-12 the DAB gain's stage: 'settling' | 'set' | 'saved' | '' (left the block). */
  onDabGain?: (stage: string, db: number) => void;
  /** Lightning for THIS listener: flashes/min (0 = nothing to say), and how long ago. */
  onLightning?: (ratePerMin: number, agoSecs: number) => void;
  /** ★★ V12 signal tags (vibe_varatag.h): what the server identified from a signal's shape — the raw message, checked by
   *  knownSignals.ts parseSigTags. The VARA HF tag only for now (identify only — never decoded). */
  onSigTags?: (msg: unknown) => void;
  /** ★★ beta91 satellite labels (vibe_sat_engine.h skyLabels): the birds in range in this radio's capture, Doppler-shifted —
   *  the raw message, checked by knownSignals.ts parseSatLabels. */
  onSatLabels?: (msg: unknown) => void;
  /** ★★★ b101 the HF voice skimmer's list (services/voiceSkim.ts parseVoices) and the scanner's channel check (parseScanAct). */
  onVoices?: (data: unknown) => void;
  onScanAct?: (data: unknown) => void;
  /** The server's radio was unplugged (false) or came back (true). */
  /** ★ `inUse` = the server KNOWS another program has the radio (inUseElsewhere); `radioName` names it. */
  onDevice?: (present: boolean, reason?: string, inUse?: boolean, radioName?: string) => void;
  /** The owner's notice to listeners, pushed when it is posted or cleared ('' = nothing). */
  onNotice?: (text: string) => void;
  /** ★ The server host's battery — level, charging, the owner's floor, and whether it is suspended. */
  onBattery?: (b: { level: number; charging: boolean; pauseAt: number; resumeAt: number; paused: boolean }) => void;
  /** ★★★ THE SERVER'S HEALTH, AS LEVELS — never figures (BRIEF-server-health-pill.md).
   *  0 OK, 1 elevated, 2 high, 3 critical. `temp.kind` says what the slot is showing: a real sensor,
   *  a throttle with a known cause, or nothing at all (the slot is then omitted and the pill
   *  narrows). Absent on an older server, which keeps the plain battery pill. */
  onHealth?: (h: {
    cpu: number; ram: number;
    /** ★ Continuous position on the same four-rung ladder as `cpu`/`ram`, for the blended tint —
     *  see Health::cpuPos. Absent on a server older than 5.6.58; the pill then uses the rung. */
    cpuPos?: number; ramPos?: number;
    temp: { kind: 'sensor' | 'thermal' | 'power' | 'throttle' | 'none'; level: number; pos?: number };
    bat: { present: boolean; pct?: number; charging?: boolean; level?: number };
    /** ★ Decoders that dropped input in the last minute (vibe_health.h BehindWatch). Absent = none, or an older server. */
    behind?: string[];
    /** ★ The radio's USB link losing samples, 1–3 (vibe_health.h UsbWatch). Absent = none, or an older server. */
    usb?: number;
    /** ★ V12 2026-11-24: work eased ON PURPOSE (vibe_health.h Health::notes) — information, not a fault. */
    notes?: string[];
    /** ★ beta94: whole warning lines in the listener's words (vibe_health.h Health::warns), drawn as sent. */
    warn?: string[];
  }) => void;
  /** ★ The server REFUSED something this listener asked for, in its own words — a different
   *  message from the owner's standing notice, and it must not displace it. See case 'notice'. */
  onRefused?: (why: string) => void;
  /** ★ An Icom's `{"type":"icom"}` status line (src/services/icomRadio.ts). */
  onIcomStatus?: (st: IcomStatus) => void;
  /** ★★ A TEF6686's `{"type":"tef"}` state and `{"type":"tefRds"}` RDS detail (tefUi.ts). */
  onTefStatus?: (st: Record<string, unknown>) => void;
  onTefRds?: (r: Record<string, unknown>) => void;
  /** ★ Something tried to move an Icom the owner has locked — nothing was sent (see icomFollowLocked). */
  onIcomFollowLocked?: () => void;
  /** ★ A transient server message for the VTS bar — the gain start-up, a direct-sampling
   *  switch. Neither the owner's standing notice nor a refusal pill: those slots are taken
   *  (Stuart, 2026-09-15: "gain warning should be in the VTS like it is in the app"). */
  onVts?: (text: string) => void;
  /** The person at the server is looking for this window. */
  onSummon?: () => void;
  /** ★★ lockedRate is an UP-TO CEILING (offer rates at or below it). lockedCentre is a real
   *  LOCK — the operator pinned the captured window, so the rate is fixed too and the picker
   *  must go entirely. Two different meanings, deliberately two different fields: reusing the
   *  ceiling as a lock hid the picker in the app and merely filtered it here. */
  onHwInfo?: (gains: number[], rates: number[], lockedRate: number, maxFftRate: number,
              forceIdleSaver?: boolean, radio?: RadioCaps | null, lockedCentre?: number,
              /** ★★★ The owner's gain CEILING in force at the frequency being listened to, in the
               *  radio's own units, or -1 for none. A cap the client does not know about is a
               *  control that springs back — the listener drags the slider, the server clamps it,
               *  and the UI shows a value the radio is not using, which reads as a broken
               *  receiver rather than as somebody's rule. */
              gainCap?: number,
              /** The owner has locked the AGC on: the switch must show as locked rather than
               *  appear to ignore the tap. */
              agcLocked?: boolean,
              /** ★★★ THE CEILING IS THE SETTING, so there is nothing to offer. `gainCap` says "no
               *  higher than this" and leaves a working control below it; this says the gain is
               *  FIXED on this band and every gain message will be refused. Stuart, 2026-08-28:
               *  "on a gain locked server all the listener sees is no controls at all." Sent per
               *  band, so it arrives and departs with the ceiling as the listener tunes. */
              gainLocked?: boolean,
              /** The LEAST IF gain reduction the owner allows at this frequency, in dB — the same
               *  units this slider already shows; -1 = none. Clamped by the server rather than
               *  refused, so a client that cannot see it lets the slider spring back. */
              ifGrFloor?: number,
              /** ★★★ WHERE THE GAIN ACTUALLY IS, in the radio's own units; -1 = auto/AGC. The
               *  slider follows the RADIO, because the radio is the authority on its own gain and
               *  we may not be the only listener. Restoring a remembered value and pushing it on
               *  connect overrode the owner's resting gain and re-gained a shared receiver for
               *  everyone already on it. */
              gainNow?: number,
              /** RTL only: is VibeSDR's AGC running, and how many steps below the ceiling is it? */
              agc?: boolean, ovlSteps?: number,
              /** Peak ADC level in dBFS — what the AGC is actually aiming at. */
              adcPeak?: number,
              /** ★★★ WHERE THE RATE ACTUALLY IS — the capture rate the radio is RUNNING, in Hz.
               *  Exactly `gainNow` one field over, and for exactly the same reason: without it a
               *  client has nothing to adopt and can only assert, so both of ours restored a
               *  remembered rate on connect and PUSHED it — silently overriding the owner's setting
               *  and re-spanning a shared receiver for everyone already listening. The picker
               *  follows the radio. 0 = an older server that does not say, and only then may the
               *  old assert-a-default behaviour stand in. */
              rateNow?: number) => void;
  /** ★★★ Demodulators/decoders the owner has switched off on this receiver. The server refuses
   *  them anyway; this exists so the client can HIDE them. Per AGENTS.md, a control that is
   *  visible and refused reads as a broken feature, not a blocked one. */
  /** How many are listening, and the owner's cap. Sent when the count CHANGES. */
  onUsers?: (n: number, max: number, away: number) => void;   // ★ beta96 away = held places (dialChat DialState.away)
  /** ★ Global server-side DSP state. These SURVIVE a listener leaving, so the next
   *  listener inherits them — the client must render what the server says rather
   *  than its own saved prefs, or the control lies about the radio.
   *  ★★ EVERY STICKY CONTROL, not just the two that got reported. `nr`/`notch` were
   *  added alone and the RSP notches and the NR STRENGTH kept lying for another
   *  fortnight. Fields are OPTIONAL: absent means the server has no opinion, which
   *  is not the same as off — render nothing rather than forcing a default. */
  onDspState?: (s: {
    nr: boolean; notch: boolean;
    /** FM weak-signal processing: stereo high-blend + audio high-cut, one switch. Reported so a
     *  reconnecting client restores the button rather than showing a state the radio is not in. */
    wsp: boolean;
    /** IMS — multipath suppression. Separate from wsp: noise and a reflection want opposite cures. */
    ims: boolean;
    /** CEQ — the blind channel equaliser. Separate again: it corrects a REFLECTION. */
    ceq: boolean;
    /** Noise blanker — impulses, the fourth fault and the fourth switch. */
    nb: boolean;
    /** ★ The audio-menu NOISE BLANKER (every mode but WFM); undefined from a server without it. */
    nbx?: boolean;
    /** ★★ b101 Binaural AM / I/Q — the modes each is offered in and this listener's state; undefined = an older server. */
    binaural?: Binaural;
    /** ★★ b101 this listener's WHISTLE NOTCH (the AM family's AUTO NOTCH); absent = an older server, not offered */
    hetNotch?: boolean;
    /** ★★ b101 this listener's ELECTRIC NOTCH (mains hum / buzz) and the grid it runs on — their pick, else the server's
     *  region (mainsHzPicked says which); absent = an older server, not offered */
    mainsNotch?: boolean;
    mainsHz?: number;
    mainsHzPicked?: boolean;
    /** ★★ b102 present only on a SHARED DIAL without this listener's own pipeline: the owner's shared-dial extras (true =
     *  the channel blanker is this listener's own — the NB twin). src/services/noiseRestate.ts listenerOwns */
    sharedExtras?: boolean;
    /** ★ NFM audio: true = Voice (300 Hz-3 kHz), false = Raw; undefined from a server without it. */
    nfmVoice?: boolean;
    /** ★ TEF-style automatic demodulator bandwidth, and the width it has settled on (Hz). */
    autobw?: boolean;
    autobwHz?: number;
    autobwStyle?: number;   // ★★★ b103
    /** ★★ V12 the modes this server's AUTO (bandwidth) can act on, for this listener (bwAuto.ts); [] = older server. */
    autoBwModes?: string[];
    imsBlend?: number;
    nrStrength?: number;      // 0..2.0 (>1 = over-suppression), absent = never set
    /** ★★★ Adaptive NR's switch; absent = a server without it (hide the button). */
    nrAuto?: boolean;
    rfNotch?: boolean; dabNotch?: boolean; rfAgc?: boolean;
    /** ★ TWO SEPARATE BIAS-TEES: `biasT` is the dongle's, `rspBiasT` the RSP's. Different
     *  hardware, different setter, different button — never fold them into one field. */
    biasT?: boolean; rspBiasT?: boolean;
    /** ★ FM de-emphasis (SECONDS) and stereo as the server runs them (from 11.0.4); undefined from an older server. */
    deemph?: number; stereo?: boolean;
  }) => void;
  /** ★ Demodulators the owner has switched off, from hwinfo. Called since it was added and never
   *  DECLARED here — so every caller was an implicit-any under a strict check. Harmless at run
   *  time, invisible in the narrow build gate, and exactly the kind of gap that hides a real
   *  signature mismatch later. */
  onBlockedModes?: (list: string[]) => void;
  onRds?:    (meta: RdsMeta) => void;
  /** Advanced RDS payload — only sent while the RDS decoder is attached. */
  onRdsX?:   (x: RdsExt) => void;
  /** Admin unlock result, or a refusal of a protected control. */
  onAdmin?:  (ok: boolean, refused: boolean) => void;
  /** Live RSP gain state — the AGC moves the IF reduction, so slider positions are not it. */
  /** Channel power and noise floor in the engine's dBFS, measured on the FULL-RATE FFT and so
   *  independent of zoom, view and bin width. The meter must prefer these over anything it
   *  derives from a spectrum frame — a frame's resolution is whatever the user zoomed to. */
  /** ★ b101 `calDb` — the server's meter calibration (dB to ADD for display; undefined = none, an older server or a
   *  radio whose gain cannot be read). See meterCalDb in local_sdr_shim.cpp. */
  onSigStat?: (chanDb: number, floorDb: number, chanBDb?: number, calDb?: number, snrDb?: number, nrLive?: number,
               ovlDbfs?: number, adcOvl?: boolean, snrPkDb?: number) => void;
  /* ★★★ b101 `ovlDbfs` — the radio's RAW overload edge for the signal bar (meterOvlDbfs in local_sdr_shim.cpp; undefined =
   *  none sent → the bar's fixed edge) and `adcOvl` — the converter overloaded on this frame (sent only while true). */
  /** ★★★ b101 `snrPkDb` = sig.snrPk, the DISPLAY SNR (peak over floor at 100 Hz RBW): what the meter shows when sent. */
  /** ★ The CONVERTER, once a second — see the 'adc' message. `clip` is the percentage of samples
   *  ON THE RAIL, which is the figure that decides harm; the peak can read a comfortable -1 dBFS
   *  a moment before the front end is 7% railed. */
  onAdcStat?: (peakDbfs: number, clipPct: number) => void;
  /** ★ The tuner's IF filter in Hz, 0 = automatic. Its own callback rather than a fourteenth
   *  argument on onHwInfo — that signature is already at the length where a caller gets one
   *  positional wrong and nothing complains. */
  /** ★ ifCap: the owner's per-band IF ceiling in Hz at the tuned frequency, -1 for none.
   *  Carried here rather than in onHwInfo's positional list, which is long enough already. */
  /** ★★ V12 beta25: the radio's DC spike (Hz; 0 = none to show) and its centre, from hwinfo and the `dc` message. */
  onDcSpike?: (dcHz: number, rfCentreHz: number) => void;
  onTunerBw?: (hz: number, rfCentreHz: number, auto: boolean, ifCap: number,
               /** ★ The manual widths the server can set (hwinfo `tunerBws`), null from an older
                *  server — then the page's own <option>s stand. */
               widths?: number[] | null) => void;
  /** ★★★ THE DONGLE'S DIGITAL AGC — the flag the AGC BUTTON actually commands. `agc` on hwinfo is
   *  VibeAGC; setHwAgc() sends {type:'agc'}, which the server routes to the RTL2832's digital AGC.
   *  The button was painted from the first and wired to the second, so it could never agree with
   *  the radio (Stuart: "it looks like its on but when pressed I think it actually turns on").
   *  ★ Its own callback for the reason onTunerBw has one — onHwInfo's positional list is already
   *    past the length where a wrong argument goes unnoticed. */
  onDigitalAgc?: (on: boolean) => void;
  /** ★★ V12 DAB ONLY: the owner's locked range is DAB only — EXIT DAB greyed with the reason (false for the admin). */
  onDabOnly?: (on: boolean) => void;
  /** ★★ V12 THE ONLY MODE: the one whole-radio mode a listener may not leave ("adsb", …; "" none, "" for the admin). */
  onOnlyMode?: (mode: string) => void;
  /** ★★★ beta96 hwinfo `singleMode` ("" = General, "sat" = SATELLITES: this listener watches unless signed in) */
  onSingleMode?: (mode: string) => void;
  /** ★★★ beta96 single mode: satellites — the watch view's facts, and the linear-transponder hybrid (null = over) */
  onSatSingle?: (s: SatSingle) => void;
  onSatHybrid?: (h: SatHybridInfo | null) => void;
  /** ★ Direct sampling IN FORCE now (auto switches it at the crossover): the tuner gain is bypassed
   *  and VibeAGC stands down. Its own callback, like onTunerBw — onHwInfo's list is long enough.
   *  Called BEFORE onHwInfo so the chip paints right on the same message. */
  /** ★ ...and the SETTING behind it, which `on` cannot express. `on` is what the hardware is doing
   *  this second; a receiver set to AUTOMATIC reads false above the crossover and true below it,
   *  and the control drawn from that alone could only ever offer OFF and ON — so a server set to
   *  auto showed OFF while it was switching the tuner out by itself (Stuart, 2026-09-21).
   *  ★ Optional, so a server too old to send it leaves AUTO unoffered rather than showing a
   *    position it cannot honour. */
  onDsActive?: (on: boolean, setting?: { auto: boolean; belowHz: number; mode: number }) => void;
  /** ★ The RECEIVER's clock — signed minutes from UTC, and what it calls its zone. Its own callback
   *  for the reason onTunerBw has one: onHwInfo's positional list is already past the length where
   *  a wrong argument goes unnoticed. Absent on a server too old to send it, and the client then
   *  keeps showing the browser's time rather than a blank. */
  /** ★ tz = the server's IANA zone name ('' from an older server) — the offset is then worked out from
   *  THIS browser's rules where it knows the name (src/utils/serverZone.ts). */
  onServerClock?: (offsetMin: number, abbr: string, tz: string) => void;
  /* ★★★ AND THE WHOLE MESSAGE, because rspstat has GROWN and a positional list cannot grow with
   *     it. The server sends agcSet, rfNotch, dabNotch, autoNotch, userNotch and rfAgc; this
   *     boundary forwarded five positional numbers and DROPPED every one of them, so the handler
   *     in main.ts read `m.agcSet` off a variable that was never bound to this message. The
   *     server had been telling the truth the whole time — "the AGC target slider not moving in
   *     DAB mode", the notch indicators not tracking, the RF AGC toggle not reflecting the
   *     server: all of it is this one dropped argument (Stuart, 2026-09-12).
   * ★ New fields go in `msg` from here on. Do not extend the positional list again — that is the
   *   shape that let six fields go missing without a single error anywhere. */
  /** ★ V12 RX888 {agc, att, vga, peakDbfs, clips, usbDrops, convDrops; b101 + rmsDbfs, agcTarget, ovrPerSec,
   *  clipWinPerMin, stableS} once a second. */
  onRx888Stat?: (m: any) => void;
  onRspStat?: (systemGainDb: number, lna: number, ifgr: number, overload: boolean,
               settling: boolean, msg?: any) => void;
  onStatus?: (s: 'connecting' | 'open' | 'closed' | 'error', detail?: string) => void;
  /** The server is already serving someone else — do not retry. */
  onBusy?: (q?: { queuePos?: number; queueLen?: number; freeIn?: number; queueFull?: boolean }) => void;
  /** ★★ THE OCCUPANCY STRIP on a shared-dial receiver: which mode this radio runs, how many are
   *  listening, who moved the dial last (an ordinal — never an identity), and whether somebody is
   *  mid-decode. Absent on an exclusive receiver, which is every existing one. */
  onDial?: (d: { mode: string; tuner: number; mine: boolean; you: number;
                 listeners: number; away?: number; decoding?: boolean } & AskState) => void;
  /** ★★ Ask before tuning: a tune was refused here because the server has not let this listener in yet. */
  onTuneLocked?: () => void;
  /** Spectator mode refused a control. ★ Said out loud, because a control that silently does
   *  nothing reads as a broken radio rather than as a receiver somebody has parked deliberately. */
  /** The RTL overload protection stepped the gain: `steps` below the owner's ceiling, `dir` -1
   *  when backing off and +1 when recovering. */
  onOverload?: (steps: number, dir: number, gainTenthDb: number, agc: boolean,
                adcPeak?: number) => void;
  onDialRefused?: () => void;
  /** ★ DAB: the ensemble, the station list and the signal block, twice a second.
   *  Sent whole every time — the list changes rarely, and sending it entire means a client that
   *  joins mid-stream is never missing rows. */
  onDab?: (d: DabState) => void;
  /** ★ V12 DRM: the listener's DRM receiver reports (vibe_drm_listener.h) — see drm.ts. */
  onDrm?: (d: DrmState) => void;
  /** ★★ V12 the DRM constellation ({"type":"drm_iq"}, already checked — drmIqSanitise): only after drmScopes(true). */
  onDrmIq?: (q: DrmIq) => void;
  /** ★★ V12 FreeDV: the listener's FreeDV receiver ({"type":"freedv"}, already parsed — parseFreeDv), on every change. */
  onFreeDv?: (s: FreeDvState) => void;
  /** ★★ V12 M17: the listener's M17 receiver ({"type":"m17"}, already parsed — parseM17), on every change. */
  onM17?: (s: M17State) => void;
  /** ★★ V12 DV ID: the listener's digital-voice ID receiver ({"type":"dvsig"}, parsed — parseDvsig), on every change. */
  onDvsig?: (s: DvState) => void;
  /** ★ V12 CTCSS / DCS tone ID on NFM: the label on change ("CTCSS 88.5 Hz", "DCS 023N (= 047I)"), '' = none locked. */
  onToneId?: (label: string) => void;
  /** ★ V12 the AM family's carrier lock, applied auto-bandwidth edges and AM-stereo pilot (shim sendAmSync). */
  onAmSync?: (s: AmSyncState) => void;
  /** ★★ V12 what AUTO has done to this listener's passband (shim sendBwAutoAll) — see bwAuto.ts. */
  onBwAuto?: (s: BwAutoState) => void;
  /** ★★ V12: the DAB band scan's state as the server publishes it (`dab_scan`) — see src/services/dabBandScan.ts. */
  onDabScan?: (m: unknown) => void;
  /** ★★ V12: the owner's FM scan (`fm_scan`) — its `lock` locks this listener out while it runs. */
  onFmScan?: (m: unknown) => void;
  /** ★★ V12: hwinfo `dabScan` — may THIS listener scan (a single-user radio, or the admin)? */
  onDabScanOk?: (ok: boolean) => void;
  /** ★★ V12 auto-PPM (vibe_afc.h): what the server's automatic frequency correction is doing on this radio. null = an
   *  older server (nothing to draw). */
  onAfc?: (a: AfcState | null) => void;
  /** ★★★ V12: hwinfo `dxLog` — does this server keep a DX log THIS listener may see? Absent = no DX LOG key. */
  onDxLogOk?: (ok: boolean) => void;
  /** ★★★ b104 hwinfo `paging` + `pagingModes` — the PAGE key's choices for THIS listener, [] = no key (and no hint). */
  onPagingModes?: (modes: unknown) => void;
  /** ★★★ b101 hwinfo `ownerOnly` — the controls on this radio the server refuses unless signed in as admin (src/utils/ownerOnly.ts).
   *  null = an older server that does not say; the client keeps its old rules. Called BEFORE onHwInfo. */
  onOwnerOnly?: (keys: unknown[] | null) => void;
  /** ★★★ b101 the RTL DAB AGC's SIGNAL row (src/utils/dabAgc.ts): {"type":"dabagc"} every 2 s, only where it runs. */
  onDabAgc?: (msg: unknown) => void;
  /** ★ ADS-B (V12, docs/v12/ADSB.md): the aircraft report, once a second while the receiver is in ADS-B
   *  and at once on joining — its arrival MEANS ADS-B is on. null = the server left ADS-B (`adsb_off`). */
  onAdsb?: (r: AdsbReport | null) => void;
  /** The server refused ADS-B (`adsb_error`) — the reason, in words, for the listener. */
  onAdsbError?: (why: string) => void;
  /** ★ ISM (V12, docs/v12/ISM-DECODER.md): the device list, once a second while the receiver is in ISM and at once on
   *  joining — its arrival MEANS ISM is on, on the band it names. null = the server left ISM (`ism_off`). */
  onIsm?: (r: IsmReport | null) => void;
  onIsmError?: (why: string) => void;
  /** ★★ b98-2 the server LANDED this listener on a map mode (src/utils/landedMap.ts) — the raw message, checked there */
  onLanded?: (msg: unknown) => void;
  /** ★★ NDB (V12): a report (on) or null (`ndb_off`); refusals; Find NDB / stats answers. */
  onNdb?: (r: NdbReport | null) => void;
  onNdbError?: (why: string) => void;
  onNdbFound?: (msg: any) => void;
  onNdbStats?: (msg: any) => void;
  /** ★ AIS (V12, docs/v12/AIS-APRS.md): the ship list once a second while the receiver is in AIS and at once on joining
   *  — its arrival MEANS AIS is on. null = the server left AIS (`ais_off`). */
  onAis?: (r: AisReport | null) => void;
  onAisError?: (why: string) => void;
  /** ★★ V12 AIRCRAFT DATALINK (ACARS / VDL2): a report once a second while the receiver is in the mode — its arrival MEANS
   *  it is on; null = the server left it (`avdata_off`). Parsed by the app's own src/services/aviation.ts. */
  onAvdata?: (r: AvReport | null) => void;
  onAvdataError?: (why: string) => void;
  /** ★★ V12 RADIOSONDES (RS41): a report once a second while the receiver is in the SONDES mode — its arrival MEANS it is
   *  on; null = the server left it (`sondes_off`). Parsed by the app's own src/services/sondes.ts. */
  onSondes?: (r: SondeReport | null) => void;
  onSondesError?: (why: string) => void;
  /** ★ V12 the VOR / ILS map: a report means the mode is on; null = the server left it (`vormap_off`). Parsed by the app's
   *  own src/services/vorMap.ts. */
  onVormap?: (r: VorMapReport | null) => void;
  onVormapError?: (why: string) => void;
  /** ★★ V12 SATELLITES (docs/v12/SATELLITE-ENGINE.md): the picker's list, a Doppler lock's readout (twice a second while
   *  locked; OFF with `why` when it ends or is refused), and one pass's sky track. Parsed by src/services/satellites.ts. */
  onSatList?: (l: SatList) => void;
  onSat?: (r: SatReadout) => void;
  onSatTrack?: (t: SatTrack) => void;
  /** ★★★ SATELLITE MODE: the server's answer to a pick (it tuned, locked and attached `decoder`). */
  onSatPicked?: (p: SatPicked) => void;
  /** ★★ b101 VibeServer Simple: the server's answer to this listener's position (placed / cleared / refused) */
  onSatPlace?: (r: SatPlaceReply) => void;
  /** ★★★ SHARED DECODERS (2026-11-24): what the room's decoder host runs on a shared dial — on change and on arrival. */
  onDecShared?: (l: SharedDecoder[]) => void;
  /** ★★★ beta92 OPEN IN VFO B: the server's answer (on), a refusal, or B leaving the satellite (on false) */
  onSatVfoB?: (b: SatVfoB) => void;
  /** ★ AIS: one ship's track, asked for when the map's card opens (aisTrail). */
  onAisTrail?: (mmsi: number, pts: [number, number][]) => void;
  /** ★★ The answer to modeResume (src/services/wholeModeResume.ts): may this listener have the whole-radio mode the
   *  server left while they were away back? `why` = the refusal, in words. */
  onModeResume?: (kind: WholeKind, ok: boolean, why?: string) => void;
  /** ★ Raw IQ out: the server's answer to iqOut() — where the stream is, or why not. */
  /** ★★ V12 EXPORT FOR ANALYSIS — the server's word on the clean minute ({type:'cleanrec', on, why|error, codec, nb, tap}). */
  onCleanRec?: (m: Record<string, unknown>) => void;
  onIqOut?: (m: { on: boolean; rate?: number; host?: string; port?: number; code?: string; token?: string; public?: boolean; full?: boolean; why?: string }) => void;
  /** Somebody said one of the canned phrases. `id` is a phrase id, never text. */
  /** `admin` is what the sender WAS when they said it — the server records it per line, so it
   *  does not change when the lock changes hands. */
  /** ★ `msg` is the whole line: a "check_out" carries the SERVER's validated, server-named station share
   *  (src/services/chatShare.ts parseShared). Nothing a client typed travels with a phrase. */
  onSaid?: (from: number, id: string, admin?: boolean, msg?: Record<string, unknown>) => void;
  onYourTurn?: (withinSec: number) => void;
  /** Session limit: seconds remaining (fires at 2 min and 30 s). Still connected. */
  onSessionWarning?: (secs: number) => void;
  /** The limit expired; we have been disconnected. `cooldown` = seconds before we may return,
   *  `fresh` = seconds away before a FULL turn returns, `borrow` = the server lets us back onto a FREE
   *  radio after the cooldown, kept until somebody else wants it (B10; false on an older server). */
  onSessionEnded?: (cooldown: number, fresh?: number, borrow?: boolean) => void;
  /** ★ B10: we are on BORROWED time — our turn was already used, and the radio is ours until somebody
   *  else wants it. Sent on hwinfo; the clock must say so rather than sit at a red 0:00. */
  onBorrowed?: () => void;
  /** Refused because we are still inside our cooldown. */
  onCooldown?: (secs: number) => void;
  /** The owner took the radio back using the admin password. */
  onEvicted?: () => void;
  /** This address is on the receiver's ban list. Terminal — there is no waiting it out. */
  onBanned?: () => void;
  /** The owner pressed DISCONNECT on this listener in the admin page. Terminal for a while — the
   *  server refuses this session for a cool-off, so retrying is only noise. */
  onKicked?: (secs: number) => void;
  onElsewhere?: (radio: string) => void;
  onHandover?: (secs: number) => void;
  onIdleCheck?: (secs: number) => void;
  onIdleClosed?: () => void;
  onHandoverOff?: () => void;
  /** ★ The dial has JUMPED far enough that anything already buffered is a different signal.
   *  main.ts uses this to drop queued audio — see AudioPlayer.flush(). */
  onRetuneJump?: () => void;
  /** ★★ SOMEBODY ELSE TURNED THE DIAL. Only ever fires on a shared receiver: the page redraws its
   *  readout, its mode and its VFO marker from values it did not choose. */
  onDialMoved?: (hz: number, mode: SDRMode) => void;
  /** ★★★ THE ROOM'S MODE OR PASSBAND CHANGED without the dial moving — somebody else dragged the
   *  passband sliders, or switched the demodulator on the same frequency. Already written into
   *  `mode`/`bandwidthLow`/`bandwidthHigh`; the page redraws its sliders and readout and SENDS
   *  NOTHING. `mode` is set only when the mode itself changed. */
  onRoomPassband?: (mode?: SDRMode) => void;
  /** ★ Admin controls were re-locked after an idle period. NOT a disconnection: the session,
   *  the audio and any decoder are all still running. `idleMin` is how long it waited. */
  /** Another session proved the owner's password more recently; this one is now an ordinary
   *  listener. Still connected, still listening — only the controls are gone. */
  onAdminSuperseded?: () => void;
  onAdminRelocked?: (idleMin: number) => void;
  onRtt?:    (ms: number) => void;
  /** ★★ V12 VFO A/B: the watch state changed (or the selection did) — the page redraws its needles, its key and its
   *  readout. `note` is the server's sentence when it refused something or closed VFO B (outside the window, full…). */
  onWatch?:  (note?: string) => void;
  /** Bytes received on the spectrum socket — the BIGGER half of the link. */
  onBytes?:  (n: number) => void;
}

export class SpectrumClient {
  private ws: WebSocket | null = null;
  private url: string;
  private cb: SpectrumCallbacks;
  private closedByUs = false;

  // Server-reported geometry.
  cfg: Config = {
    centerFreq: 0, binCount: 4096, binBandwidth: 0,
    totalBandwidth: 0, maxBandwidth: 0,
  };

  // VFO state (client-owned; the server never reports it back).
  frequency = 0;
  mode: SDRMode = 'nfm';
  bandwidthLow = -5000;
  bandwidthHigh = 5000;

  /** Locked = the view follows the VFO. Unlocked = pan freely. */
  followVfo = true;

  // ── ★★ V12 VFO A/B (docs/v12/VFO-AB.md; the server's watch channels, vibe_watch.h) ─────────────────────────────────
  /* ★★★ THE LIVE FIELDS ABOVE ARE ALWAYS THE *SELECTED* VFO. Selecting B swaps B's frequency/mode/passband/squelch into
   *  them and parks A's in `abOther`, so every reader on the page — the readout, the needle, the mode picker, the
   *  passband sliders, the squelch bar, the step keys, the spectrum click, the pad — acts on whichever VFO is selected
   *  without knowing there are two. Only the WIRE differs: A's changes are the ordinary tune/mode/bandwidth/squelch
   *  messages, B's are `watch` messages (tune(), setMode(), setBandwidth(), setSquelch()). Inbound config/dial
   *  messages are always A's, so they are handled with A swapped back in (_handleMessage).
   *  ★ PER SESSION: nothing here is saved. A reload starts with one VFO; a socket that reconnects inside the same
   *    session finds VFO B still running on the server and adopts it from the server's watch state. */
  /** How many watch channels this server offers a listener (hwinfo.watch). 0 = no VFO A/B here — no toggle. */
  watchMax = 0;
  /** VFO B exists. */
  abOn = false;
  abSel: 'A' | 'B' = 'A';
  /** The VFO that is NOT selected — A's state while B is selected, B's while A is. */
  abOther = { frequency: 0, mode: 'nfm' as SDRMode, bandwidthLow: -5000, bandwidthHigh: 5000, sqlDb: -150 };
  /** This listener's squelch threshold for the SELECTED VFO (swapped with abOther.sqlDb). */
  sqlDb = -150;
  /** The server's last watch state (levels, open/shut, parked, the window). */
  watchState: WatchState | null = null;
  /** The listener's STEREO choice (audio menu, remembered per device by main.ts). */
  abStereo = true;
  /** The output is mono (main.ts decides — a mono stream asked for, or a mono device). */
  abMonoOut = false;
  /** ★★ Round 3: each VFO muted in this listener's mix (the server's word, from its watch state). Per session. */
  abMuteA = false;
  abMuteB = false;
  /** ★★★ This server takes the A ⟷ B BALANCE (hwinfo watchBal, or `bal` in its watch state). False = no balance row. */
  watchBal = false;
  /** ★★★ The listener's A ⟷ B balance, −1 all A … +1 all B (remembered per device by main.ts). Sent while B is on, with
   *  B's `on`, and again on every hwinfo (a reconnect) — only ever to a server that takes it. */
  abBalance = 0;
  /** ★★★ V12 PER-VFO RECORDING: this server sends each VFO's own audio to a listener recording it (`recVfo` in its watch
   *  state). False (an older server) = REC records the mix, as before. */
  watchRecVfo = false;
  /** Which VFOs this listener wants the own-audio stream of (recording, or holding a record buffer for it). */
  abRecA = false;
  abRecB = false;
  setAbRec(a: boolean, b: boolean) {
    if (a === this.abRecA && b === this.abRecB) return;
    this.abRecA = a; this.abRecB = b;
    if (this.abOn && this.watchRecVfo) this._send({ type: 'watch', recA: a, recB: b });
  }
  private lastLocalWatchAt = -Infinity;
  /** ★★★ beta93 true while handling the FIRST hwinfo on the current socket (see the hwinfo case). */
  hwFirst = false;
  /** ★★ V12 EXPORT FOR ANALYSIS: this server sends a clean minute (hwinfo cleanRec) — and the last hwinfo, whose DSP
   *  switches the export's text file lists. */
  cleanRecOk = false;
  lastHw: Record<string, unknown> | null = null;
  private hwSeenWs: WebSocket | null = null;
  /** ★★★ beta93 THIS LISTENER SWITCHED VFO B OFF and the server has not yet said B is gone (Stuart 2026-11-24, during the NR
   *  echo storm: "could NOT switch VFO B off" — the toggle stayed ON). The off went out with no echo window of its own, so
   *  the server's next half-second watch beat — still carrying B, the off queued behind the storm — ADOPTED B back as "a
   *  reconnect that still has VFO B". While this is set, a state with B in it is answered with the off again (at most
   *  once a second), never adopted; a state without B clears it. Survives a reconnect: the off still stands. */
  private abOffPending = false;
  private abOffSentAt = -Infinity;
  private watchTimer: number | null = null;
  private swapLive() {
    const o = this.abOther;
    [this.frequency, o.frequency] = [o.frequency, this.frequency];
    [this.mode, o.mode] = [o.mode, this.mode];
    [this.bandwidthLow, o.bandwidthLow] = [o.bandwidthLow, this.bandwidthLow];
    [this.bandwidthHigh, o.bandwidthHigh] = [o.bandwidthHigh, this.bandwidthHigh];
    [this.sqlDb, o.sqlDb] = [o.sqlDb, this.sqlDb];
  }
  /** VFO B's state, wherever it is held right now. */
  vfoB(): { frequency: number; mode: SDRMode; bandwidthLow: number; bandwidthHigh: number } {
    return this.abSel === 'B' ? { frequency: this.frequency, mode: this.mode, bandwidthLow: this.bandwidthLow, bandwidthHigh: this.bandwidthHigh }
                              : { ...this.abOther };
  }
  /** VFO A's state, wherever it is held right now. */
  vfoA(): { frequency: number; mode: SDRMode; bandwidthLow: number; bandwidthHigh: number } {
    return this.abSel === 'A' ? { frequency: this.frequency, mode: this.mode, bandwidthLow: this.bandwidthLow, bandwidthHigh: this.bandwidthHigh }
                              : { ...this.abOther };
  }
  /** The TUNING menu's toggle — the ONLY way VFO B is made or removed (Stuart's spec). B starts on A's frequency. */
  setAB(on: boolean) {
    if (on === this.abOn || (on && this.watchMax < 1)) return;
    if (on) {
      this.abOn = true;
      this.abOffPending = false;   // ★★★ beta93 a new B supersedes an off still on its way
      this.abOther = { frequency: this.frequency, mode: this.mode, bandwidthLow: this.bandwidthLow, bandwidthHigh: this.bandwidthHigh, sqlDb: -150 };
      this.lastLocalWatchAt = performance.now();
      this._send({ type: 'watch', id: 1, on: true, stereo: this.abStereo, monoOut: this.abMonoOut,
                   ...(this.watchBal ? { balance: this.abBalance } : {}) });
      // ★ the per-VFO streams follow (the set exists once B is on) — only to a server that offers them
      if (this.watchRecVfo && (this.abRecA || this.abRecB)) this._send({ type: 'watch', recA: this.abRecA, recB: this.abRecB });
    } else {
      if (this.abSel === 'B') { this.swapLive(); this.abSel = 'A'; }
      this.abOn = false;
      this.abMuteA = this.abMuteB = false;
      this.abOffPending = true; this.abOffSentAt = performance.now();   // ★★★ beta93 see abOffPending
      this._send({ type: 'watch', id: 1, off: true });
    }
    this.cb.onWatch?.();
  }
  /** ★★ Round 3 — MUTE A VFO (Stuart, 2026-10-27: "mute a VFO that is decoding so for WEFAX no need to hear the WEFAX
   *  noises whilst listening to SSB"). The server takes it out of the mix and pans the other home to both ears; the
   *  muted VFO keeps decoding and metering. Only while VFO B exists. */
  setAbMute(v: 'A' | 'B', on: boolean) {
    if (!this.abOn) return;
    this.lastLocalWatchAt = performance.now();
    if (v === 'A') { this.abMuteA = on; this._send({ type: 'watch', muteA: on }); }
    else { this.abMuteB = on; this._send({ type: 'watch', id: 1, mute: on }); }
    this.cb.onWatch?.();
  }
  /** ★★ Round 3 — each VFO's squelch row: VFO `v`'s threshold, wherever its slot is right now. */
  sqlDbOf(v: 'A' | 'B'): number { return !this.abOn || v === this.abSel ? this.sqlDb : this.abOther.sqlDb; }
  /** ★★ Round 3 — set VFO `v`'s squelch whichever VFO the controls tune (the Audio menu has a row for each). */
  setSquelchVfo(v: 'A' | 'B', db: number) {
    if (!this.abOn || v === this.abSel) { this.setSquelch(db); return; }
    this.abOther.sqlDb = db;
    if (v === 'B') { this.lastLocalWatchAt = performance.now(); this._send({ type: 'watch', id: 1, sql: db, sqlOn: vsSqlOn(db) }); }
    else this._send(vsSquelchMsg(db));
  }
  /** Which VFO the controls tune — the A/B key, a needle tap, the pad's swap key. */
  selectVfo(v: 'A' | 'B') {
    if (!this.abOn || v === this.abSel) return;
    this.swapLive();
    this.abSel = v;
    this.tunePacer.cancel();
    // ★★★ Zoomed in, the view moves to the VFO just selected (Stuart, 2026-11-02: "switching between the VFO's moves
    //   the window back and forth between the 2 if zoomed in") — inside the radio's window, so the radio never moves.
    this.viewToVfo(true);
    this.cb.onWatch?.();
  }
  /** ★★★ The view to the SELECTED VFO (the app's VibeServerWsClient._followB, the same rule). `force` = locked, a
   *  recentre or a VFO switch; otherwise only when the VFO would leave the view. The centre is held inside the radio's
   *  window (watch lo–hi), so the whole view stays inside the capture: VFO A stays where it is and the window slides as
   *  far as the capture lets B go (Stuart: "the window moves as far as the spectrum will allow B to go before A needs
   *  to be retuned"). Zoomed out to the whole window, it has nowhere to go and nothing is sent. */
  private viewToVfo(force: boolean) {
    if (!this.frequency || this.icomSpans) return;
    const bb = this.view.binBandwidth || this.cfg.binBandwidth, span = this.spanHz(), c = this.viewCenterHz();
    if (!bb || !(span > 0) || !(c > 0)) return;
    if (!force && Math.abs(this.frequency - c) <= span / 2) return;
    const w = this.watchState; let centre = this.frequency;
    if (w && w.hi > w.lo) centre = w.hi - w.lo <= span ? (w.lo + w.hi) / 2 : Math.max(w.lo + span / 2, Math.min(w.hi - span / 2, centre));
    if (Math.abs(centre - c) >= bb) this.zoom(Math.round(centre), bb);
  }
  swapVfo() { this.selectVfo(this.abSel === 'A' ? 'B' : 'A'); }
  /** ★★★ TUNE VFO `v` WHICHEVER VFO THE CONTROLS TUNE (decode on either VFO, 2026-10-27). The decoder box tunes the VFO
   *  its decoder runs on — a station or spot tapped in it, a channel key, a band — and selecting the other VFO later
   *  must not make those taps move the wrong one. The selected VFO is simply tune(); the other is moved where it is held
   *  (abOther) with its own wire message, and the controls stay where they were. A's tune is still a user action on the
   *  room's dial, so it asks before tuning and respects a held mode exactly as tune() does. */
  tuneVfo(v: 'A' | 'B', frequency: number, mode?: SDRMode, opts?: { recenter?: boolean; retarget?: boolean }) {
    if (!this.abOn || v === this.abSel) { this.tune(frequency, mode, opts); return; }
    const o = this.abOther;
    const newMode = !!mode && mode !== o.mode;
    if (v === 'A') {
      if (this.askBlocked()) return;
      if (this.dabHeld || this.adsbHeld || this.ismHeld || this.aisHeld || this.ndbHeld || this.vorHeld) return;
      this.lastLocalTuneAt = performance.now();
    }
    if (frequency) o.frequency = Math.round(frequency);
    if (newMode) {
      o.mode = mode!;
      const bw = MODE_BANDWIDTHS[mode!];
      if (bw) { o.bandwidthLow = bw[0]; o.bandwidthHigh = bw[1]; }
    }
    if (v === 'B') {
      this.lastLocalWatchAt = performance.now();
      this._send({ type: 'watch', id: 1, frequency: o.frequency, ...(newMode ? { mode: o.mode } : {}),
                   bandwidthLow: o.bandwidthLow, bandwidthHigh: o.bandwidthHigh });
    } else if (newMode) {
      // ★ as setMode: the shim ignores bandwidth fields on a tune that also changes mode — mode, then bandwidth
      this._send({ type: 'tune', frequency: o.frequency, mode: o.mode, modeSet: 1 });
      this._send({ type: 'bandwidth', bandwidthLow: o.bandwidthLow, bandwidthHigh: o.bandwidthHigh });
    } else this._send({ type: 'tune', frequency: o.frequency, mode: o.mode });
    this.cb.onWatch?.();
  }
  /** ★★★ beta93 VFO B's OWN NR / auto notch / blanker (vfoDsp.ts) — the VFO-B channel convention (watch, id 1), so it can
   *  never land on A's pipeline. Only while B exists. The listener's own: not an ask-before-tuning setting. */
  setVfoBDsp(s: { nr?: boolean; nrStrength?: number; notch?: boolean; nbx?: boolean }) {
    if (!this.abOn) return;
    this.lastLocalWatchAt = performance.now();
    this._send(vfoBDspMsg(s));
  }
  setAbStereo(on: boolean) { this.abStereo = on; if (this.abOn) this._send({ type: 'watch', stereo: on }); }
  /** ★★★ The A ⟷ B balance (Stuart, 2026-10-30: "to compensate for a louder broadcast station and an SSB contact"). The
   *  server applies it as a level before placement (vibe_watch.h PanMixer::setBalance): stereo, stereo off and mono. */
  setAbBalance(b: number) {
    this.abBalance = Math.round(clampBalance(b) * 100) / 100;
    if (this.abOn && this.watchBal) this._send({ type: 'watch', balance: this.abBalance });
  }
  setAbMonoOut(on: boolean) { if (on === this.abMonoOut) return; this.abMonoOut = on; if (this.abOn) this._send({ type: 'watch', monoOut: on }); }
  /** B's frequency/mode/passband out — latest wins, at most every 40 ms (a held step key is dozens a second). */
  private sendWatchAim(withMode: boolean) {
    this.lastLocalWatchAt = performance.now();
    const go = () => {
      this.watchTimer = null;
      const b = this.vfoB();
      this._send({ type: 'watch', id: 1, frequency: Math.round(b.frequency), ...(withMode ? { mode: b.mode } : {}),
                   bandwidthLow: b.bandwidthLow, bandwidthHigh: b.bandwidthHigh });
    };
    if (withMode) { if (this.watchTimer) { clearTimeout(this.watchTimer); this.watchTimer = null; } go(); return; }
    if (this.watchTimer == null) this.watchTimer = window.setTimeout(go, 40);
  }
  /** The server's watch state — VFO B as it really is. */
  private onWatchMsg(msg: any) {
    const w = watchSanitise(msg);
    if (!w) return;
    this.watchState = w;
    if (w.max >= 0) this.watchMax = w.max;
    if (w.bal !== null) this.watchBal = true;   // ★★★ a state carrying `bal` IS a server that takes the balance
    if (msg.recVfo === true) this.watchRecVfo = true;   // ★★★ per-VFO recording offered
    if (typeof msg.stereo === 'boolean') this.abStereo = msg.stereo;
    const ch = w.chans.find((c) => c.id === 1);
    // ★ Round 3: the mutes are the server's (it unmutes A itself when B goes)
    this.abMuteA = !!ch && w.muteA;
    this.abMuteB = !!ch && ch.mute;
    const recent = performance.now() - this.lastLocalWatchAt < 900;
    if (!ch) this.abOffPending = false;   // ★★★ beta93 the server has closed it: the off has landed
    if (ch && !this.abOn && this.abOffPending) {
      // ★★★ beta93 OUR OFF HAS NOT LANDED YET — say it again (idempotent on the server), never adopt the B we closed.
      if (performance.now() - this.abOffSentAt >= 1000) { this.abOffSentAt = performance.now(); this._send({ type: 'watch', id: 1, off: true }); }
    } else if (ch && !this.abOn && !recent) {
      // ★ The server still has VFO B for this session (the socket reconnected) — adopt it rather than orphan it.
      this.abOn = true;
      this.abOther = { frequency: ch.freq, mode: (ch.mode as SDRMode) || this.mode, bandwidthLow: -ch.bw / 2, bandwidthHigh: ch.bw / 2, sqlDb: ch.sqlOn ? ch.sql : -150 };
      const d = MODE_BANDWIDTHS[ch.mode as SDRMode];
      if (d && Math.abs((d[1] - d[0]) - ch.bw) < 1) { this.abOther.bandwidthLow = d[0]; this.abOther.bandwidthHigh = d[1]; }
    } else if (!ch && this.abOn && (!recent || w.refused)) {
      // ★ The server closed it (a listener needed the place, a mode with no room for it) — say so, go back to A.
      if (this.abSel === 'B') { this.swapLive(); this.abSel = 'A'; }
      this.abOn = false;
    } else if (ch && this.abOn && (w.refused || !recent)) {
      // ★ The server's B is the truth. After a refusal it snaps back at once; otherwise not while we are moving it.
      const b: { frequency: number; mode: SDRMode; bandwidthLow: number; bandwidthHigh: number } = this.abSel === 'B' ? this : this.abOther;
      b.frequency = ch.freq;
      if (ch.mode && ch.mode !== b.mode) {
        b.mode = ch.mode as SDRMode;
        const d = MODE_BANDWIDTHS[b.mode];
        if (d) { b.bandwidthLow = d[0]; b.bandwidthHigh = d[1]; }
      }
    }
    // ★★★ The server's set lost (a reconnect, B made again) what this listener asked: ask again
    if (ch && this.abOn && this.watchRecVfo && !recent && ((msg.recA === true) !== this.abRecA || (msg.recB === true) !== this.abRecB))
      this._send({ type: 'watch', recA: this.abRecA, recB: this.abRecB });
    this.cb.onWatch?.(w.note);
  }

  // Predicted view (what we've asked for), vs cfg (what the server acked).
  /** What we last believed about being admin, so the LOSS of it can be noticed. See the hwinfo
   *  handler: reporting only the positive left a relocked client showing UNLOCKED for ever. */
  private adminBelief = false;
  private view = { centerHz: 0, binBandwidth: 0 };
  private pendingView: { frequency: number; binBandwidth: number } | null = null;
  private sendTimer: number | null = null;
  /** When this client last tuned itself — see the dial-follow in the config handler. */
  /** ★ When this listener last moved the passband itself — so the configs answering a drag are not read
   *  as somebody else's passband (see roomPassband.ts). -Infinity for the same reason as below. */
  private lastLocalBwAt = -Infinity;
  private lastLocalTuneAt = -Infinity;   // ★ -Infinity, not 0: performance.now() starts at 0 with the page
  /** ★★★ A WHOLE-RADIO MODE (DAB, ADS-B, ISM, NDB, AIS, datalink, sondes) or a SATELLITE pick / drop HANDS THE DIAL TO THE
   *  SERVER — the request is the person's, the frequency that follows is the server's, and the config carrying it is sent
   *  ONCE. A tune just before it must not have its 1.5 s echo window swallow that config (the readout stayed on the old
   *  dial — Stuart, 2026-11-21). The app's VibeServerWsClient.serverTakesDial, the same rule. */
  private serverTakesDial() { this.lastLocalTuneAt = -Infinity; }
  /** ★★★ beta94 THE DIAL FOLLOWS THE FOLLOWED STATION (src/services/satellites.ts SatFollowDial — the app's same rule):
   *  while the transponder finder follows, VFO A's dial reads nominal + follow. Set here, LOCALLY — the readout, the step
   *  base, bookmarks — and never sent: a tune would end the follow, and a joiner never transmits what it was told. The
   *  page redraws in onSat (renderFreq); the marker reads satMarkerShiftHz. */
  readonly satFollow = new SatFollowDial();
  private satFollowApply(r: SatReadout) {
    const hz = this.satFollow.onReadout(r, performance.now() - this.lastLocalTuneAt, this.vfoA().frequency);
    if (hz == null) return;
    if (this.abOn && this.abSel === 'B') this.abOther.frequency = hz; else this.frequency = hz;
  }
  private lastSendAt = -Infinity;
  /** ★★★ The 5 s ping's stop() — it runs on keepAlive.ts's WORKER clock, not window.setInterval (WEB-KEEPALIVE.md). */
  private stopPing: (() => void) | null = null;
  private lastPingAt = 0;
  /* ★★★ TUNES ON THE WIRE ARE PACED BY THE SERVER'S LOAD (src/services/tunePace.ts — the app's rule, one
   *  file). Stuart, 2026-10-05: "if the server's CPU is reporting that it is struggling we need to slow
   *  down the amount of tune commands". The page sent EVERY tune at once — a held step key or a drag
   *  is dozens a second. Latest wins, the trailing send is guaranteed, the dial moves at once; on a
   *  healthy server the gap is 0 and the send is synchronous, exactly as before.
   *  ★ The payload is BUILT AT SEND TIME from the current fields, so a passband or mode set while a
   *    tune is held goes out with it rather than being overwritten by a stale copy. */
  private tunePacer = new TunePacer<null>(() => this._send({
    type: 'tune', frequency: this.frequency, mode: this.mode,
    bandwidthLow: this.bandwidthLow, bandwidthHigh: this.bandwidthHigh,
  }));
  private tuneLoad: { cpuLevel: number; throttled: boolean } = { cpuLevel: 0, throttled: false };
  /** The last 8 ping RTTs — a median, as the app keeps, so one late ping on Wi-Fi moves nothing. */
  private rttHist: number[] = [];
  private _retuneTunePace() {
    const s = [...this.rttHist].sort((a, b) => a - b);
    this.tunePacer.setGap(tunePaceMs({ ...this.tuneLoad, rttMs: s.length ? s[s.length >> 1] : 0 }));
  }
  private pendingGain: { tenthDb: number; auto: boolean } | null = null;
  private gainTimer: number | null = null;
  private lastGainAt = -Infinity;
  private reconnectTimer: number | null = null;
  /** Set when the server told us it is busy — suppresses the auto-reconnect. */
  private refused = false;
  /**
   * ★★★ WHEN DID ANYTHING LAST ARRIVE? A WebSocket that has gone dead WITHOUT CLOSING is the
   *     failure this exists for: `onclose` never fires, so the 3-second reconnect below never
   *     runs, and the client sits there believing it is connected. Stuart, 2026-08-23, on the
   *     XCover through its tunnel: "I've been connected to the xcover listening to a station and
   *     I wanted to change the station but now its still playing audio but not tuning or showing
   *     the spectrum properly" — 0.0 fps in the status bar, and a page refresh cured it, which is
   *     what says client rather than server.
   * ★★★ AND IT EXPLAINS BOTH HALVES AT ONCE. **Every control rides this socket** — tune, mode,
   *     bandwidth, gain, squelch, the lot — while audio has one of its own. So a spectrum socket
   *     that dies quietly takes the waterfall AND the dial with it and leaves the music playing,
   *     which reads as "the server has half broken" and is nothing of the kind. The rule from
   *     memory/spectrum_socket_is_not_the_listener applies in reverse here: ask of anything that
   *     looks server-side, would it still be true with only the AUDIO socket alive?
   * ★★ The 5-second ping was never a watchdog. It measures round-trip time for the readout and
   *    nothing ever checked that an answer came back, so it could not notice silence.
   */
  private lastRxAt = 0;
  private aliveTimer: number | null = null;

  // Scratch buffers, resized on bin-count change.
  private bins: Float32Array | null = null;

  constructor(url: string, cb: SpectrumCallbacks) {
    this.url = url;
    /* ★★★ EVERY CALLBACK GUARDED. The callbacks are the page's UI sections — the RDS panel, the
     *  analyser, the maps, the meters — and one of them throwing used to abort this client half-way
     *  through its own update (after `config` had moved cfg, before it had told anyone). Now a
     *  throw is contained to that callback, logged and counted (faultLog, window.__vibeFaults). */
    this.cb = guardCallbacks('web-ui', cb);
  }

  connect() {
    this.closedByUs = false;
    this.cb.onStatus?.('connecting');
    const ws = new WebSocket(this.url);
    ws.binaryType = 'arraybuffer';
    this.ws = ws;

    ws.onopen = () => {
      this.cb.onStatus?.('open');
      if (this.ws === ws) this.specOpenAt = Date.now();   // ★ see spectrumOpenSince
      // Ask for the view we want (server echoes a config back).
      if (this.view.centerHz && this.view.binBandwidth) {
        this._flushView();
      }
      // ★ V12 FreeDV: a new socket has no report yet — ask, so the VTS line is not left on the old one
      if (this.mode === 'freedv') this._send(freedvSubMessage(null));
      if (this.mode === 'm17') this._send(m17StatusMessage());   // ★ V12 M17 likewise
      if (this.mode === 'dvsig') this._send(dvsigStatusMessage());   // ★ V12 DV ID likewise
      this.lastRxAt = performance.now();
      /* ★★★ THE PING IS THE SESSION'S LIFE, NOT JUST THE RTT READOUT. The server releases a proto ≥ 1 session that sends
       *  no application message for 30 s (kAppLivenessMs), and in a hidden, silent tab window.setInterval fell to about
       *  once a MINUTE (Safari's increasing hidden-page alignment, Chromium's intensive throttling) — Stuart's Pi 500,
       *  2026-11-22: frozen and reconnected once a minute behind Discord. The worker's clock is not throttled that way. */
      this.stopPing?.();
      this.stopPing = heartbeat(5000, () => {
        if (this.ws !== ws) return;
        this.lastPingAt = performance.now();
        this._send({ type: 'ping', ka: 1 });   // ★ beta91 ka:1 = an automatic keep-alive: liveness, not presence (the idle prompt)
      });
      this.aliveTickAt = performance.now();
      // ★★ THE WATCHDOG. A ping every 5s and a frame rate of at least a few per second mean a
      //    silence of RX_DEAD_MS cannot be normal — so treat it as dead and close, which drops
      //    into the reconnect path that already exists and is already careful about refusals.
      //  ★ Closing rather than reconnecting directly keeps ONE recovery path: everything that
      //    happens after a drop (status, timers, the busy check) is written once, in onclose.
      this.aliveTimer = window.setInterval(() => {
        if (!this.ws || this.ws.readyState !== WebSocket.OPEN) return;
        /* ★★ A LATE WATCHDOG IS THE PAGE ASLEEP, NOT THE SOCKET DEAD. In a throttled tab this 2 s check can come round
         *  a minute late, or first after the page was suspended — ahead of the frames that queued meanwhile — and a
         *  silence measured across a gap in which THIS PAGE ran nothing says nothing about the socket. So a check that
         *  comes more than 5 s after the one before only re-arms: the silence is measured from here, and the next on-time check decides. */
        const n = performance.now(), gap = n - this.aliveTickAt;
        this.aliveTickAt = n;
        if (gap > SpectrumClient.ALIVE_LATE_MS) { this.lastRxAt = Math.max(this.lastRxAt, n - SpectrumClient.ALIVE_LATE_MS); return; }
        if (n - this.lastRxAt < SpectrumClient.RX_DEAD_MS) return;
        this.cb.onStatus?.('error', 'no data — reconnecting');
        try { this.ws.close(); } catch { /* already going */ }
      }, 2000);
    };

    ws.onmessage = (e) => {
      // ★ ANY inbound traffic counts as life, not just spectrum frames: a paused or squelched
      //   radio still answers pings and still sends state, and calling that dead would reconnect
      //   a perfectly good socket every fifteen seconds.
      this.lastRxAt = performance.now();
      /* ★★★ ONE BAD MESSAGE COSTS ONE MESSAGE — dropped, counted per type, logged (rate-limited)
       *  and listed by window.__vibeFaults(). The JSON parse used to be `catch { return; }`, and
       *  a handler throw left the rest of that message's work undone with nothing counted. */
      if (typeof e.data === 'string') {
        this.cb.onBytes?.(e.data.length);
        const text = e.data;
        this._handleText(text);
      } else {
        const buf = e.data as ArrayBuffer;
        this.cb.onBytes?.(buf.byteLength);
        guard('web-spec', 'binary', () => this._handleBinary(buf), `len=${buf.byteLength}`);
      }
    };

    ws.onerror = () => this.cb.onStatus?.('error', 'websocket error');

    ws.onclose = (e) => {
      this._stopTimers();
      if (this.ws === ws) this.specOpenAt = 0;
      this.cb.onStatus?.('closed', e.code === 1006 ? 'connection lost' : `closed (${e.code})`);
      if (!this.closedByUs && !this.refused) {
        // ★ Clear the handle as it fires: it is now also read as "a reconnect is already pending"
        //   by _send, and a stale handle there would suppress the immediate retry for ever.
        this.reconnectTimer = window.setTimeout(() => { this.reconnectTimer = null; this.connect(); }, 3000);
      }
    };
  }

  close() {
    this.tunePacer.flush();   // ★ the last tune is never dropped (tunePace.ts)
    this.closedByUs = true;
    this._stopTimers();
    if (this.reconnectTimer) { clearTimeout(this.reconnectTimer); this.reconnectTimer = null; }
    this.ws?.close();
    this.ws = null;
  }

  private _stopTimers() {
    if (this.stopPing) { this.stopPing(); this.stopPing = null; }
    if (this.aliveTimer) { clearInterval(this.aliveTimer); this.aliveTimer = null; }
    if (this.sendTimer) { clearTimeout(this.sendTimer); this.sendTimer = null; }
  }

  /** ★ Fifteen seconds of nothing at all. Long enough that a stalled radio or a slow uplink is
   *  not mistaken for a dead socket, short enough that a listener who reaches for the dial gets
   *  it back before they give up and refresh the page — which is what they did instead. */
  private static readonly RX_DEAD_MS = 15000;
  /** The watchdog ticks every 2 s; one later than this ran in a page that was throttled or suspended (see above). */
  private static readonly ALIVE_LATE_MS = 5000;
  private aliveTickAt = 0;

  /** Send an arbitrary control message. Used for radio-specific controls (RSP gain, notches)
   *  that have no place in the shared tune/gain vocabulary. */
  send(obj: Record<string, unknown>) { this._send(obj); }

  private _send(obj: Record<string, unknown>) {
    // ★★ Ask before tuning: the room's receiver settings (gain, AGC, the shared DSP…) are not ours to send yet —
    //    dropped SILENTLY, because pushSettingsToServer's restore on connect is not somebody reaching. The touch
    //    shield in main.ts is what nudges. See dialChat.ASK_SHARED_SETTINGS.
    if (this.tuneLocked && askHoldsFrame(obj, this.sharedExtrasNow)) return;   // ★★★ 12-09 a listener's own NR / blanker passes
    const ws = this.ws;
    if (ws && ws.readyState === WebSocket.OPEN) { ws.send(JSON.stringify(obj)); return; }
    // ★★★ A CONTROL THAT GOES NOWHERE MUST NOT GO QUIETLY. This dropped every tune, mode and gain
    //     on the floor whenever the socket was not open, so the dial moved on screen and the radio
    //     ignored it with nothing said — the exact experience that ended in a page refresh. A ping
    //     is exempt: it is our own heartbeat and saying "connection lost" because a heartbeat could
    //     not be sent, when the watchdog is already about to say it, is noise. ★ V12 so is PRESENCE (presence / bye /
    //     leave): what the page says about itself, never a control — a hidden tab must not wake the socket to say so.
    const t = obj ? (obj as { type?: string }).type : undefined;
    if (obj && t !== 'ping' && t !== 'presence' && t !== 'bye' && t !== 'leave') {
      this.cb.onStatus?.('error', 'not connected — reconnecting');
      // ★ And ASK FOR IT BACK NOW. Somebody reaching for the dial is the best possible signal that
      //   the socket is wanted; waiting out the watchdog's remaining seconds serves nobody.
      if (!this.closedByUs && !this.refused && !this.reconnectTimer
          && (!ws || ws.readyState === WebSocket.CLOSED || ws.readyState === WebSocket.CLOSING)) {
        this.reconnectTimer = window.setTimeout(() => { this.reconnectTimer = null; this.connect(); }, 250);
      } else if (ws && ws.readyState === WebSocket.OPEN) {
        /* unreachable — kept for the reader: OPEN is handled above */
      } else if (ws && ws.readyState === WebSocket.CONNECTING) {
        /* ★ Already on its way back; the caller's control is lost but the socket is not. */
      }
    }
  }

  // ── Inbound ────────────────────────────────────────────────────────────────

  private _handleText(raw: string) {
    let msg: any;
    try { msg = JSON.parse(raw); }
    catch (err) { noteFault('web-spec', 'bad-json', err, `len=${raw.length} head=${JSON.stringify(raw.slice(0, 40))}`); return; }
    if (!msg || typeof msg !== 'object') { noteFault('web-spec', 'bad-json', new Error('not an object'), typeof msg); return; }
    guard('web-spec', msgKind(msg), () => this._handleMessage(msg));
  }

  private _handleMessage(msg: any) {
    if (msg.type === 'watch') { this.onWatchMsg(msg); return; }
    // ★ 12-12 the DAB gain's stage (vibe_dab_agc_impl.inc dabGainStageSend): the signal line says when it is settling
    if (msg.type === 'dabgain') { this.cb.onDabGain?.(String(msg.stage ?? ''), Number(msg.db)); return; }
    // ★★ V12 VFO A/B: every other inbound message speaks of VFO A (the server's config, the room's dial) — so while B
    //    is selected, A is swapped back into the live fields to receive it, and B returns after. The page is told to
    //    redraw once B is back (the callbacks inside ran with A's figures).
    if (this.abSel === 'B' && (msg.type === 'config' || msg.type === 'dial')) {
      this.swapLive();
      try { this._handleMessageA(msg); } finally { this.swapLive(); }
      this.cb.onWatch?.();
      return;
    }
    this._handleMessageA(msg);
  }

  private _handleMessageA(msg: any) {
    /* ★★ V12 beta96 ADS-B AS DELTAS (adsbd=1 — src/services/adsbDelta.ts, shared with the app): the table is kept here
     *  and comes back as an ordinary `adsb` message, so the case below is unchanged. Always applied, even while the
     *  ghost guard drops reports, so the table never misses a tick; a gap asks for the whole table again. */
    if (msg.type === 'adsb_k' || msg.type === 'adsb_d') {
      const r = this.adsbDelta.take(msg);
      if (r.resync) this._send({ type: 'adsb_resync' });
      if (!r.report) return;
      msg = r.report;
    }
    if (msg.type === 'adsb_off') this.adsbDelta.clear();
    switch (msg.type) {
      /* ★★★ THE REPORT IN PIECES (dab=2 — src/services/dabAssemble.ts, shared with the app). `dab_list` / `dab_dls`
       *  are only stored; a `dab` comes back whole, in the legacy shape — and an older server's full report passes
       *  straight through. */
      case 'amsync': { const a = parseAmSync(msg); if (a) this.cb.onAmSync?.(a); return; }
      case 'bwauto': { const b = parseBwAuto(msg); if (b) this.cb.onBwAuto?.(b); return; }
      case 'drm': {
        /* ★ Self-healing, as DAB's scopes: a new socket (a reconnect) starts with the constellation off, so while the pane
         *  is open and no cells have come for a while, say so again — at most every 5 s. An older server never sends any;
         *  restating to it is a message it ignores. */
        const now = Date.now();
        if (this.drmScopesOn && msg.locked === true && now - this.drmIqAt > 5000 && now - this.drmScopesSaidAt > 5000) {
          this.drmScopesSaidAt = now;
          this._send({ type: 'drm_scopes', on: 1 });
        }
        // ★★ V12 the listener's RAW choice for an out-of-spec PS station: restated while the server reports the fold, at
        //    most every 20 s — a reconnected socket, or a range-locked listener's new receiver, hears it again
        if ((msg.psFix === 'recentre' || msg.psFix === 'mono') && (this.drmPsRaw || this.drmPsSaidAt === 0) && now - this.drmPsSaidAt > 20000) {
          this.drmPsSaidAt = now;   // ★ the first report says the choice either way (a reload keeps the server's session)
          this._send({ type: 'drm_ps', raw: this.drmPsRaw ? 1 : 0 });
        }
        this.cb.onDrm?.(msg as DrmState);
        return;
      }
      case 'freedv': { const f = parseFreeDv(msg); if (f) this.cb.onFreeDv?.(f); return; }
      case 'm17': { const f = parseM17(msg); if (f) this.cb.onM17?.(f); return; }
      case 'dvsig': { const f = parseDvsig(msg); if (f) this.cb.onDvsig?.(f); return; }
      case 'drm_iq': {
        const q = drmIqSanitise(msg);
        if (q) { this.drmIqAt = Date.now(); this.cb.onDrmIq?.(q); }
        return;
      }
      case 'tone':
        this.cb.onToneId?.(typeof msg.label === 'string' ? msg.label.replace(/[^\x20-\x7e]/g, '').slice(0, 40) : '');
        return;
      case 'dab_list':
      case 'dab_dls':
        this.dabAsm.ingest(msg, Date.now());
        return;
      case 'dab': {
        // ★★★ A report after our own exit is a ghost — see dabQuietUntil.
        const now = Date.now();
        if (now < this.dabQuietUntil) return;
        const r = this.dabAsm.ingest(msg, now);
        this.dabOwnOn = !!(msg.own && (msg.own as { on?: boolean }).on);
        if (r.resync) this._send({ type: 'dab_resync' });
        // ★ Self-healing scopes: a new socket (a reconnect) starts with them off; restate while the pane is open.
        if (this.dabScopesOn && msg.v === 2 && !('iq' in msg) && now - this.dabScopesSaidAt > 3000) {
          this.dabScopesSaidAt = now;
          this._send({ type: 'dab_scopes', on: 1 });
        }
        // ★★★ 12-20 a wide range opens whole: our own landing tune may have narrowed the view just before DAB held it
        //     (Stuart: "the web client sometimes does it too but a refresh fixes it" — dabWideJoin.ts, the app's rule)
        if (this.dabWideJoin.ask(now, this.captureBandwidth(), this.cfg.binBandwidth * this.cfg.binCount, this.cfgShared)) this._send({ type: 'reset' });
        this.cb.onDab?.((r.report ?? msg) as unknown as DabState);
        return;
      }
      case 'dab_off': {
        this.dabAsm.reset();
        this.dabWideJoin.clear();
        const now = Date.now();
        if (this.dabQuietUntil > now) this.dabQuietUntil = Math.min(this.dabQuietUntil, now + 1500);
        this.cb.onDab?.(null as unknown as DabState);
        return;
      }
      case 'dab_scan':
        this.cb.onDabScan?.(msg);
        return;
      case 'fm_scan':   // ★★ V12: the owner's FM scan — only its lock matters to a listener (the banner slot)
        this.cb.onFmScan?.(msg);
        return;
      case 'dab_error':
        this.cb.onNotice?.(String(msg.why ?? 'DAB is not available on this receiver'));
        return;
      /* ★★ ADS-B (V12) — the same three messages as DAB, and the same ghost guard (adsbQuietUntil). */
      case 'adsb': {
        if (Date.now() < this.adsbQuietUntil) return;
        this.adsbHeld = true;           // ★ arrival = the receiver is in ADS-B, whoever put it there
        this.wholeLastAt.adsb = Date.now();
        const list = Array.isArray(msg.aircraft) ? msg.aircraft.filter((a: any) => a && typeof a === 'object' && typeof a.hex === 'string') : [];
        // ★ each aircraft with what it IS (registration, type, operator, route) — sent once, kept here per hex
        // ★★ beta98-2 this browser's map ceiling (memBudget mapRows: 4 096 … 32 768), never a fixed 2000 — and a cut is SAID
        const cap = mapRows(), held = Math.max(list.length, Number(msg.acTotal) || 0);
        this.cb.onAdsb?.({ ...msg, aircraft: this.adsbInfo.apply(list.slice(0, cap)), ...(held > Math.min(cap, list.length) ? { acTotal: held } : { acTotal: undefined }) } as AdsbReport);
        return;
      }
      /* ★★ V12 aircraft data: what each aircraft is, new or changed ones only (full:1 = all, to a joiner). Arrives just
       *  BEFORE the report it belongs to, so that report is drawn with it. */
      case 'adsb_info':
        if (Date.now() < this.adsbQuietUntil) return;
        this.adsbInfo.take(msg);
        return;
      case 'adsb_off': {
        this.adsbHeld = false;
        this.adsbInfo.clear();
        const now = Date.now();
        if (this.adsbQuietUntil > now) this.adsbQuietUntil = Math.min(this.adsbQuietUntil, now + 1500);
        this.cb.onAdsb?.(null);
        return;
      }
      case 'adsb_error':
        this.cb.onAdsbError?.(String(msg.why ?? 'ADS-B is not available on this receiver'));
        return;
      /* ★★ ISM (V12) — the same three messages and the same ghost guard as ADS-B. */
      case 'ism': {
        if (Date.now() < this.ismQuietUntil) return;
        const r = ismSanitise(msg);
        if (!r) return;
        this.ismHeld = true;            // ★ arrival = the receiver is in ISM, whoever put it there
        this.wholeLastAt.ism = Date.now();
        this.cb.onIsm?.(r);
        return;
      }
      case 'ism_off': {
        this.ismHeld = false;
        const now = Date.now();
        if (this.ismQuietUntil > now) this.ismQuietUntil = Math.min(this.ismQuietUntil, now + 1500);
        this.cb.onIsm?.(null);
        return;
      }
      case 'landed':   // ★★ b98-2 the owner's landing map: this listener was landed, not joined (src/utils/landedMap.ts)
        this.cb.onLanded?.(msg);
        return;
      case 'ism_error':
        this.cb.onIsmError?.(String(msg.why ?? 'ISM is not available on this receiver'));
        return;
      /* ★★ NDB (V12): the same three messages and ghost guard; Find NDB and the stats answer the asker only. */
      case 'ndb': {
        if (Date.now() < this.ndbQuietUntil) return;
        const r = ndbSanitise(msg);
        if (!r) return;
        this.ndbHeld = true;
        this.wholeLastAt.ndb = Date.now();
        this.cb.onNdb?.(r);
        return;
      }
      case 'ndb_off': {
        this.ndbHeld = false;
        const now = Date.now();
        if (this.ndbQuietUntil > now) this.ndbQuietUntil = Math.min(this.ndbQuietUntil, now + 1500);
        this.cb.onNdb?.(null);
        return;
      }
      case 'ndb_error':
        this.cb.onNdbError?.(String(msg.why ?? 'NDB is not available on this receiver').slice(0, 200));
        return;
      case 'ndb_found': this.cb.onNdbFound?.(msg); return;
      case 'ndb_stats': this.cb.onNdbStats?.(msg); return;
      /* ★★ AIS (V12) — the same three messages and the same ghost guard as ISM, and a ship's track on request. */
      case 'ais': {
        if (Date.now() < this.aisQuietUntil) return;
        const r = aisSanitise(msg);
        if (!r) return;
        this.aisHeld = true;            // ★ arrival = the receiver is in AIS, whoever put it there
        this.wholeLastAt.ais = Date.now();
        this.cb.onAis?.(r);
        return;
      }
      case 'ais_off': {
        this.aisHeld = false;
        const now = Date.now();
        if (this.aisQuietUntil > now) this.aisQuietUntil = Math.min(this.aisQuietUntil, now + 1500);
        this.cb.onAis?.(null);
        return;
      }
      /* ★★ The answer to modeResume — ok = the server is in the mode (or going back in: its reports follow). */
      case 'mode_resume': {
        const k = String(msg.mode);
        if (k !== 'adsb' && k !== 'ndb' && k !== 'ism' && k !== 'ais') return;
        this.cb.onModeResume?.(k, Number(msg.ok) === 1, typeof msg.why === 'string' ? msg.why.slice(0, 200) : undefined);
        return;
      }
      case 'ais_error':
        this.cb.onAisError?.(String(msg.why ?? 'AIS is not available on this receiver'));
        return;
      /* ★★ V12 AIRCRAFT DATALINK — AIS's three messages and its ghost guard. */
      case 'avdata': {
        if (Date.now() < this.avQuietUntil) return;
        const r = parseAvReport(msg);
        if (!r) return;
        this.avHeld = true;
        this.cb.onAvdata?.(r);
        return;
      }
      case 'avdata_off': {
        this.avHeld = false;
        const now = Date.now();
        if (this.avQuietUntil > now) this.avQuietUntil = Math.min(this.avQuietUntil, now + 1500);
        this.cb.onAvdata?.(null);
        return;
      }
      case 'avdata_error':
        this.cb.onAvdataError?.(String(msg.why ?? 'The aircraft datalink is not available on this receiver').slice(0, 200));
        return;
      /* ★★ V12 RADIOSONDES — the datalink's three messages and its ghost guard. */
      case 'sondes': {
        if (Date.now() < this.sdQuietUntil) return;
        const r = parseSondeReport(msg);
        if (!r) return;
        this.sdHeld = true;
        this.cb.onSondes?.(r);
        return;
      }
      case 'sondes_off': {
        this.sdHeld = false;
        const now = Date.now();
        if (this.sdQuietUntil > now) this.sdQuietUntil = Math.min(this.sdQuietUntil, now + 1500);
        this.cb.onSondes?.(null);
        return;
      }
      case 'sondes_error':
        this.cb.onSondesError?.(String(msg.why ?? 'Radiosondes are not available on this receiver').slice(0, 200));
        return;
      /* ★★ V12 THE VOR / ILS MAP — NDB's three messages and the datalink's ghost guard. */
      case 'vormap': {
        if (Date.now() < this.vorQuietUntil) return;
        const r = vorMapSanitise(msg);
        if (!r) return;
        this.vorHeld = true;
        this.cb.onVormap?.(r);
        return;
      }
      case 'vormap_off': {
        this.vorHeld = false;
        const now = Date.now();
        if (this.vorQuietUntil > now) this.vorQuietUntil = Math.min(this.vorQuietUntil, now + 1500);
        this.cb.onVormap?.(null);
        return;
      }
      case 'vormap_error':
        this.cb.onVormapError?.(String(msg.why ?? 'The VOR / ILS map is not available on this receiver').slice(0, 200));
        return;
      /* ★★ V12 SATELLITES */
      case 'sat_list': { const l = parseSatList(msg); if (l) this.cb.onSatList?.(l); return; }
      case 'sat': {
        const pk = parseSatPicked(msg);   // ★★★ SATELLITE MODE: {"state":"picked"} is the pick's answer, not a readout
        if (pk) { this.cb.onSatPicked?.(pk); return; }
        const pl = parseSatPlaceReply(msg);   // ★★ b101 the answer to a position (a refusal is not the lock's OFF)
        if (pl) { this.cb.onSatPlace?.(pl); return; }
        const r = parseSatReadout(msg); if (r) { this.satFollowApply(r); this.cb.onSat?.(r); } return;
      }
      case 'sat_track': { const t = parseSatTrack(msg); if (t) this.cb.onSatTrack?.(t); return; }
      case 'sat_single': { const s1 = parseSatSingle(msg); if (s1) this.cb.onSatSingle?.(s1); return; }   // ★★★ beta96
      case 'sat_hybrid': this.cb.onSatHybrid?.(parseSatHybrid(msg)); return;                            // ★★★ beta96
      case 'dec_shared': { const l = parseDecShared(msg); if (l) this.cb.onDecShared?.(l); return; }   // ★★★ the room's decoder
      case 'sat_vfob': { const b = parseSatVfoB(msg); if (b) this.cb.onSatVfoB?.(b); return; }   // ★★★ beta92 OPEN IN VFO B
      case 'ais_trail': {
        const m = Number(msg.mmsi);
        const pts: [number, number][] = Array.isArray(msg.pts) ? msg.pts.slice(-400).filter((p: any) => Array.isArray(p) && isFinite(p[0]) && isFinite(p[1])).map((p: any) => [Number(p[0]), Number(p[1])] as [number, number]) : [];
        if (m > 0) this.cb.onAisTrail?.(m, pts);
        return;
      }
      case 'config': {
        const cfg: Config = {
          centerFreq:     msg.centerFreq ?? this.cfg.centerFreq,
          binCount:       msg.binCount ?? this.cfg.binCount,
          binBandwidth:   msg.binBandwidth ?? this.cfg.binBandwidth,
          totalBandwidth: msg.totalBandwidth ?? this.cfg.totalBandwidth,
          maxBandwidth:   msg.maxBandwidth ?? this.cfg.maxBandwidth,
          serverMode:     typeof msg.mode === 'string' ? msg.mode : this.cfg.serverMode,
          serverVfo:      typeof msg.vfo === 'number' && msg.vfo > 0 ? msg.vfo : this.cfg.serverVfo,
          radioMode:      typeof msg.radioMode === 'string' ? msg.radioMode : undefined,
          icom:           msg.icom === true,
        };
        // ★★★ SOMEBODY ELSE MOVED THE DIAL — GIVE THIS LISTENER THE SAME RESET THE TUNER GETS.
        //
        //     A LOCAL tune flushes the audio buffer and re-arms it (see onRetuneJump in tune()):
        //     everything queued was demodulated at the old frequency, so playing it out is the
        //     previous station arriving late. On a shared dial the person tuning gets that reset
        //     and every MIRROR gets nothing — the retune simply lands mid-buffer, and any state
        //     that gets stuck stays stuck for the mirrors and never for the tuner.
        //
        //  ★★ Stuart put it exactly right (2026-08-20): "the stereo mono thing doesn't have an
        //     issue when the single user is controlling the VFO, so why does it if I am just
        //     listening to a mirror of it?" — because one of them is reset and the other is not.
        //     This is that asymmetry removed, not a workaround for it.
        //  ★ Same threshold as the local path, and for the same reason: below one bandwidth the
        //    buffered audio is still substantially what you are listening to, and flushing on
        //    every nudge would turn somebody else's smooth tune into stuttering silence here.
        {
          const oldVfo = this.cfg.serverVfo;
          const bw = Math.abs(this.bandwidthHigh - this.bandwidthLow) || 3000;
          if (oldVfo && cfg.serverVfo && Math.abs(cfg.serverVfo - oldVfo) > bw
              && Math.abs(cfg.serverVfo - this.frequency) > bw) {
            this.cb.onRetuneJump?.();
          }
        }
        this.cfg = cfg;
        if (typeof msg.shared === 'boolean') this.cfgShared = msg.shared;
        // ★ Never let the view be WIDER than the capture. On a sample-rate DROP the device span
        // shrinks, but our old (wider) view span would persist and over-spread the axis — signals
        // bunch toward the VFO and the ticker reads a span the dongle can't actually see (Stuart
        // 2026-07-24). Clamp the held span to the new maxBandwidth and re-request so the server's
        // crop matches. Runs even mid-gesture, because an over-wide view is never valid.
        // ★★ NOT ON AN ICOM: there config.maxBandwidth is the CURRENT scope span (displaySpan()), so this clamp
        //    would pin the view to the rung it is on and a zoom-out could never reach a wider one. The
        //    ladder's own widest rung is the cap there — see zoom().
        if (cfg.maxBandwidth > 0 && cfg.binCount > 0 && !this.icomSpans && !cfg.icom) {
          const widestBinBw = cfg.maxBandwidth / cfg.binCount;   // binBw for the full-capture span
          if (this.view.binBandwidth > widestBinBw * 1.001) {
            this.view.binBandwidth = widestBinBw;
            if (this.view.centerHz) this.zoom(this.view.centerHz, this.view.binBandwidth);
          }
        }
        // Adopt the server's view once our own sends have settled. While a
        // gesture is in flight our predicted view wins, otherwise the config
        // echoes fight the drag.
        if (!this._viewInFlight()) {
          this.view.centerHz     = cfg.centerFreq;
          this.view.binBandwidth = cfg.binBandwidth;
          // ★★ V12 11-30 the server's widest view on a locked range, centred on the dial → the whole window (fitLocked)
          const fit = this.fitLocked(cfg.centerFreq, cfg.binBandwidth);
          if (fit !== cfg.centerFreq && cfg.binBandwidth > 0) this.zoom(fit, cfg.binBandwidth);
        }
        // ★★★ FOLLOW THE DIAL. On a shared receiver somebody ELSE moves the VFO, and this client
        //     adopted the server's frequency only on the FIRST config — so the audio moved and the
        //     readout, the VFO marker and the view all stayed where they were: "I can hear the
        //     audio moving about but my spectrum and my tuning readout are not updating" (Stuart,
        //     2026-08-20, listening to a dial I was turning).
        //  ★★ NOT WHILE OUR OWN TUNE IS IN FLIGHT. The server echoes every tune back as a config,
        //     so adopting blindly would fight a drag or a held step key with a value from before
        //     it — the same reason the view above waits for sends to settle.
        //  ★ Threshold and guard match the local path: below one bandwidth this is the same
        //    station and moving the readout would just make it jitter.
        {
          const bw = Math.abs(this.bandwidthHigh - this.bandwidthLow) || 3000;
          const settled = performance.now() - this.lastLocalTuneAt > 1500;
          // ★★★ THE READOUT FOLLOWS EVERY MOVE; only the EXPENSIVE half waits for a real jump.
          //     Gating the adopt on the demodulator's bandwidth meant 100 kHz steps on WFM (~200
          //     kHz wide) never registered, so a mirror lagged and then settled on the wrong
          //     frequency — found on the phone, fixed in both clients (2026-08-20).
          const moved = cfg.serverVfo ? Math.abs(cfg.serverVfo - this.frequency) : 0;
          // ★★★ beta94 …but not the followed lock's nominal: the digits show nominal + follow (satFollowApply)
          if (settled && cfg.serverVfo && moved > 100 && !this.satFollow.holds(cfg.serverVfo)) {
            this.frequency = Math.round(cfg.serverVfo);
            if (cfg.serverMode && cfg.serverMode !== this.mode) {
              this.mode = cfg.serverMode as SDRMode;
              const b = MODE_BANDWIDTHS[this.mode];
              if (b) { this.bandwidthLow = b[0]; this.bandwidthHigh = b[1]; }
            }
            // ★ Bring the VIEW with it when this client is following the VFO, exactly as a local
            //   tune does — otherwise the dial moves to a station that is off the side of the
            //   spectrum somebody is watching.
            // ★★★ AND WHEN SMALL STEPS ADD UP. An rtl_tcp app walked the dial in 100 kHz steps on
            //     WFM (bw 200 kHz): every step was under one bandwidth, so the readout followed and
            //     the view never did, and the VFO walked off to the edge of a LOCKed view (Stuart,
            //     2026-09-10, full-rate raw IQ from SDR++). LOCK means the VFO stays centred, so
            //     also recentre once the dial has drifted more than a tenth of the view from its
            //     middle — rare enough that a nudged dial does not make the view twitch.
            const n = this.cfg.binCount || 4096;
            const viewSpan = (this.view.binBandwidth || (this.cfg.totalBandwidth / n)) * n;
            const followAt = this.followCentreHz(this.frequency, viewSpan / n);   // ★★★ b100 the same follow point as tune()
            const drifted = Math.abs(followAt - this.view.centerHz) > viewSpan * 0.1;
            // ★★ NOT ON AN ICOM: its scope follows the radio's VFO by itself, and zoom() there SENDS a span rung — so the
            //    owner turning the knob made every page send its own span back, undoing a span change still in flight
            //    (found by test-web-icom.mjs, 2026-11-04: a 200 kHz tap reverted to 50 kHz by the next knob config).
            if (this.followVfo && !this.icomSpans && (moved > bw || drifted)) {
              this.view.centerHz = followAt;
              this.zoom(followAt, this.view.binBandwidth || (this.cfg.totalBandwidth / n));
            }
            this.cb.onDialMoved?.(this.frequency, this.mode);
          }
        }
        /* ★★★ THE ROOM'S MODE AND PASSBAND, WHETHER OR NOT THE DIAL MOVED (2026-10-17). Stuart: "on
         *  shared VFO, if a user changes the bandwidth sliders I am hearing them but they aren't
         *  synchronising with mine." The server applied the edges to the one shared demodulator and
         *  config never carried them; it does now, and the mode above was only ever adopted with a
         *  move of the dial. Rule and guards in src/services/roomPassband.ts — the app reads it too.
         *  ★★★ WRITTEN STRAIGHT INTO OUR STATE, never through setBandwidth()/setMode(): those send, and
         *      an adopted value sent back as a change is the loop the shared-dial contract forbids.
         *  ★ After the follow-the-dial block, so a move AND a passband in one config both land (the
         *    page's onDialMoved resets nothing it should keep — see main.ts). */
        {
          const ctx = {
            shared: msg.shared === true, mode: this.mode as string,
            low: this.bandwidthLow, high: this.bandwidthHigh,
            sinceLocalMs: performance.now() - Math.max(this.lastLocalTuneAt, this.lastLocalBwAt),
          };
          let modeMoved: SDRMode | undefined;
          const rm = roomMode(msg, ctx);
          if (rm && MODE_BANDWIDTHS[rm as SDRMode]) {
            modeMoved = this.mode = rm as SDRMode;
            [this.bandwidthLow, this.bandwidthHigh] = MODE_BANDWIDTHS[modeMoved];   // until the room says otherwise
          }
          const pb = roomPassband(msg, { ...ctx, mode: this.mode, low: this.bandwidthLow, high: this.bandwidthHigh });
          if (pb) [this.bandwidthLow, this.bandwidthHigh] = pb;
          if (modeMoved || pb) this.cb.onRoomPassband?.(modeMoved);
        }
        this.cb.onConfig?.(cfg);
        break;
      }
      case 'busy':
        // Someone else has the radio. DON'T reconnect (the default 3s retry would hammer a busy
        // server forever, which is the OWRX-style bad-neighbour behaviour we avoid elsewhere).
        // ★★ The server now HOLDS this socket open rather than closing it, and re-sends this
        //    frame as our place in the queue changes — so `busy` arrives repeatedly and is an
        //    UPDATE, not just a refusal. Still terminal for reconnect purposes: the socket we
        //    already have is the thing keeping our place, and dropping it loses it.
        this.refused = true;
        this.cb.onBusy?.({ queuePos: Number(msg.queuePos) || undefined,
                           queueLen: Number(msg.queueLen) || undefined,
                           freeIn:   msg.freeIn === undefined ? undefined : Number(msg.freeIn),
                           queueFull: !!msg.queueFull });
        break;
      case 'your_turn':
        // ★★★ Our turn came up. The server has RESERVED the slot for this session for a short
        //     window, so reconnecting now is not a race — but it is also the only thing that
        //     claims it, and the window is short.
        this.refused = true;
        this.cb.onYourTurn?.(Number(msg.withinSec) || 20);
        break;
      // ★★★ ALL THREE OF THESE SET `refused`, and that is the whole safety of the feature.
      // Every one is the server DELIBERATELY turning us away, and the default 3s retry would
      // hammer it forever — the same reconnect war that made takeover the wrong default for
      // ordinary clients. A deliberate refusal must be terminal until the user acts.
      case 'session_expired':
        // Our time was up. Say so plainly, with how long before we may try again.
        this.refused = true;
        // ★ `fresh` = when a FULL turn returns — a different, longer window than the
        //   cooldown. See the server's note; 0 on a server that does not say.
        this.cb.onSessionEnded?.(Number(msg.cooldown) || 0, Number(msg.fresh) || 0, msg.borrow === true);
        break;
      case 'cooldown':
        // We came back too soon after a timeout.
        this.refused = true;
        this.cb.onCooldown?.(Number(msg.secs) || 0);
        break;
      case 'evicted':
        // The owner took their radio back with the admin password. Not a fault, and not
        // something to retry into.
        this.refused = true;
        this.cb.onEvicted?.();
        break;
      // ★★★ ALREADY ON ANOTHER RADIO HERE. Terminal like the rest, and it names the radio: "in
      //     use" would send the visitor to wait for a slot that is not coming, when the fix is one
      //     click away — close the other radio.
      case 'elsewhere':
        this.refused = true;
        this.cb.onElsewhere?.(String(msg.radio || 'another radio'));
        break;
      case 'banned':
        // ★ The most terminal refusal there is: unlike busy or cooldown there is nothing to
        //   wait for, so retrying is pure noise on both ends. `refused` is what stops the
        //   auto-reconnect, and it matters most here.
        this.refused = true;
        this.cb.onBanned?.();
        break;
      case 'kicked':
        // ★★★ THE OWNER'S DISCONNECT. The server has always sent this and the page never read it,
        //     so a kicked listener was simply dropped, auto-reconnected and was back in seconds
        //     (M7EIW, 2026-11-01: "the disconnect feature ... does not seem to be working").
        this.refused = true;
        this.cb.onKicked?.(Number(msg.secs) || 0);   // ★ time LEFT before they may rejoin
        break;
      // ★★★ SOFT LIMIT: SOMEBODY IS WAITING, AND THIS IS THE ONLY WARNING THERE IS. NOT terminal —
      //     the listener is still connected and still listening, and setting `refused` here would
      //     stop the reconnect they are entitled to attempt afterwards.
      // ★★★ "STILL LISTENING?" — NOT a refusal, and not terminal. The listener is connected and
      //     hearing the radio; this only asks whether anybody is there. Setting `refused` here
      //     would stop the reconnect they are perfectly entitled to.
      case 'idle_check':
        this.cb.onIdleCheck?.(Number(msg.secs) || 0);
        break;
      // ★ They did not answer. Terminal, so the client does not treat it as a dropped socket and
      //   silently reconnect into the slot it was just asked to give up.
      case 'idle_closed':
        this.refused = true;
        this.cb.onIdleClosed?.();
        break;
      case 'session_handover':
        this.cb.onHandover?.(Number(msg.secs) || 0);
        break;
      // ★ The waiter gave up before the clock ran out, so the notice is withdrawn. Without this
      //   the listener sits watching a countdown that will never fire and assumes the receiver
      //   has hung — the reprieve has to be as visible as the threat.
      case 'session_handover_off':
        this.cb.onHandoverOff?.();
        break;
      case 'session_warning':
        // Still connected — this is a countdown, not a refusal. Do NOT set refused.
        this.cb.onSessionWarning?.(Number(msg.secs) || 0);
        break;
      case 'battery':
        this.cb.onBattery?.({ level: Number(msg.level), charging: msg.charging === true,
                              pauseAt: Number(msg.pauseAt ?? 0), resumeAt: Number(msg.resumeAt ?? 0), paused: msg.paused === true });
        break;
      case 'health':
        // ★ The tune pacing reads the SAME verdict the pill draws (tunePace.ts) — the CPU rung and the snail.
        this.tuneLoad = { cpuLevel: Number(msg.cpu) || 0, throttled: healthThrottled(msg.temp?.kind) };
        this._retuneTunePace();
        this.cb.onHealth?.({
          cpu: Number(msg.cpu) || 0, ram: Number(msg.ram) || 0,
          /* ★★ UNDEFINED, NOT ZERO, WHEN ABSENT — and this layer is where that is decided. `Number(x)
           *  || 0` would turn a missing position into 0.0, i.e. "bottom of OK", so an OLD server
           *  would paint every icon pure green whatever its level said. The pill distinguishes the
           *  two, so this must hand it a real absence. */
          cpuPos: msg.cpuPos === undefined ? undefined : Number(msg.cpuPos),
          ramPos: msg.ramPos === undefined ? undefined : Number(msg.ramPos),
          temp: { kind: (msg.temp?.kind ?? 'none'), level: Number(msg.temp?.level) || 0,
                  pos: msg.temp?.pos === undefined ? undefined : Number(msg.temp.pos) },
          bat: msg.bat?.present
            ? { present: true, pct: Number(msg.bat.pct), charging: msg.bat.charging === true,
                level: Number(msg.bat.level) || 0 }
            : { present: false },
          behind: Array.isArray(msg.behind) ? msg.behind.filter((b: unknown) => typeof b === 'string') : undefined,
          usb: Number(msg.usb) || 0,
          notes: Array.isArray(msg.notes) ? msg.notes.filter((b: unknown) => typeof b === 'string') : undefined,
          warn: Array.isArray(msg.warn) ? msg.warn.filter((b: unknown) => typeof b === 'string') : undefined,
        });
        break;
      /* ★★★ AN ICOM'S STATUS LINE — mode, FIL, the S-meter (≤4/s), TX, link, scope rate/span/mode. Sent on join,
       *  on every change. The S-meter is drawn from THIS, never from SPEC bins (they are relative to REF). */
      case 'icom': {
        const st = parseIcomStatus(msg);
        if (st) this.cb.onIcomStatus?.(st);
        break;
      }
      // ★★ A TEF6686 (driver "tef"): the receiver's state for the tuning dial, and its full RDS (tefUi.ts)
      case 'tef':    this.cb.onTefStatus?.(msg as Record<string, unknown>); break;
      case 'tefRds': this.cb.onTefRds?.(msg as Record<string, unknown>); break;
      case 'notice':
        /* ★★★ ONE TYPE, TWO COMPLETELY DIFFERENT MESSAGES — AND ONE OF THEM WAS BEING DROPPED.
         *
         *  `text` is the OWNER'S STANDING NOTICE to listeners: persistent, posted and cleared
         *  from the setup page, and it owns its slot until withdrawn.
         *  `why` is a REFUSAL of something this listener just tried: transient, and about an
         *  action rather than about the receiver.
         *
         *  Only `text` was ever read. So every refusal the server sends arrived here and was
         *  turned into the empty string — "the notches are on automatic — …", "the operator has
         *  reserved the notch filters", "the server owner has fixed this …". The server explained
         *  itself and the client discarded the explanation, which is exactly why a locked control
         *  reads as a DEAD control: you press it, nothing happens, and nothing says why.
         *  Stuart, 2026-09-13: "there are things the app leaves in a settings menu that get locked
         *  out by a server owner and then the controls just appear dead."
         *
         *  ★★ AND THEY MUST NOT SHARE A SLOT. Routing a refusal into the owner's notice would
         *     clobber a standing message that somebody deliberately posted, and leave it clobbered.
         *     A refusal goes to the transient channel — which this file already does for the raw-IQ
         *     refusal (`showPill(\`Raw IQ out: ${m.why}\`)`), so the pattern was here all along and
         *     this one case never used it.
         *  ★ Same shape as the `needs_codec` message in audio.ts, which was also sent, also
         *    ignored, and also left the only evidence being a control that appeared not to work. */
        // ★★ Ask before tuning's refusal (`ask`) is for older pages. This one never sends a locked frame on purpose (its
        //    gates nudge when a PERSON reaches), so one arriving here answers a restore or a race — dropped, not flashed.
        if (typeof msg.why === 'string' && msg.why && msg.ask) break;
        if (typeof msg.why === 'string' && msg.why) { this.cb.onRefused?.(msg.why); break; }
        if (typeof msg.vts === 'string' && msg.vts) { this.cb.onVts?.(msg.vts); break; }
        // ★ The owner's message to listeners, pushed the moment it is posted or cleared.
        this.cb.onNotice?.(typeof msg.text === 'string' ? msg.text : '');
        break;
      case 'device':
        // The server has lost (or regained) its radio. Without this the page just stops updating
        // and looks broken — a black waterfall with working controls, which tells the user nothing.
        this.cb.onDevice?.(msg.present !== false, typeof msg.reason === 'string' ? msg.reason : undefined,
                           msg.inUseElsewhere === true,
                           typeof msg.radio === 'string' ? msg.radio.slice(0, 80) : undefined);
        break;
      case 'summon':
        // The host machine is looking for this tab. Handled by main.ts (flash + focus attempt).
        this.cb.onSummon?.();
        break;
      /* ★★★ ITS OWN CASE. This began life as an `if (msg.type === 'lx')` INSIDE case 'hwinfo:',
       *   which cannot ever be true — inside that case msg.type is 'hwinfo' by construction. It
       *   compiled, it type-checked, and it was dead on arrival: the server sent the message ~15
       *   times a second and nothing on this side ever read one (Stuart: "nothing showing").
       * ★★ The lesson is the anchor, not the typo. I placed it next to the line that reads
       *   msg.tunerBw because that was the nearest RELATED code, without checking what enclosed
       *   it — the second time in this feature that a correct-looking line sat in a scope where
       *   it could not run. Adding a message type means adding a CASE. */
      case 'lx':
        this.cb.onLightning?.(Number(msg.rate) || 0, Number(msg.ago));
        break;
      // ★★ V12 signal tags — ITS OWN CASE (see the lx note above): the VARA HF tag, identify only (vibe_varatag.h)
      case 'sigtags':
        this.cb.onSigTags?.(msg);
        break;
      // ★★ beta91 satellite labels — ITS OWN CASE (a message type means a CASE)
      case 'sat_labels':
        this.cb.onSatLabels?.(msg);
        break;
      // ★★★ b101 the voice skimmer and the scanner's channel check — each ITS OWN CASE (a message type means a CASE)
      case 'voices':
        this.cb.onVoices?.(msg.data);
        break;
      case 'scanact':
        this.cb.onScanAct?.(msg.data);
        break;
      case 'cleanrec':   // ★★ V12 EXPORT FOR ANALYSIS (a message type means a CASE)
        this.cb.onCleanRec?.(msg);
        break;
      case 'iqout':
        this.cb.onIqOut?.({ on: Number(msg.on) === 1, rate: Number(msg.rate) || undefined, host: typeof msg.host === 'string' ? msg.host : undefined,
                            port: Number(msg.port) || undefined, code: typeof msg.code === 'string' ? msg.code : undefined,
                            token: typeof msg.token === 'string' ? msg.token : undefined, public: msg.public === true, full: msg.full === true,
                            why: typeof msg.why === 'string' ? msg.why : undefined });
        break;
      /* ★★ V12 beta25 — THE RADIO MOVED ITS CENTRE (a DC nudge in FREE tuning, a recentre): where the centre and the DC
       *  spike are now, so the RF-centre line and the red "DC Spike" label follow the radio itself. */
      case 'dc':
        this.cb.onDcSpike?.(Number(msg.dcHz) || 0, Number(msg.rfCentre) || 0);
        break;
      case 'dabagc':   // ★★★ b101 the RTL DAB AGC's SIGNAL row, every 2 s (src/utils/dabAgc.ts)
        this.cb.onDabAgc?.(msg);
        break;
      case 'hwinfo':
        /* ★★★ beta93 THE FIRST hwinfo ON THIS SOCKET (hwFirst). hwinfo is the server's standing word and comes again on
         *  every change — under the 2026-11-24 NR echo storm, hundreds a second. Anything that SENDS or FETCHES because
         *  hwinfo arrived must do so once per socket (or on a real change), never per message: the DX Log fetches it re-armed
         *  blew the account's Workers limit (134k requests from one page in 20 min). */
        this.hwFirst = this.hwSeenWs !== this.ws;
        this.hwSeenWs = this.ws;
        this.cleanRecOk = msg.cleanRec === true;   // ★★ V12 EXPORT FOR ANALYSIS
        this.lastHw = msg;
        this.cb.onDcSpike?.(Number(msg.dcHz) || 0, Number(msg.rfCentre) || 0);   // ★ V12 beta25 — absent dcHz = no spike to show
        this.cb.onDabScanOk?.(msg.dabScan === true);   // ★ absent (an older server, a shared radio) = no SCAN key
        this.cb.onAfc?.(msg.afc && typeof msg.afc === 'object' ? (msg.afc as AfcState) : null);   // ★★ V12 auto-PPM
        this.cb.onDxLogOk?.(msg.dxLog === true);
        this.cb.onPagingModes?.(msg.paging === true && Array.isArray(msg.pagingModes) ? msg.pagingModes : []);
        this.cb.onOwnerOnly?.(Array.isArray(msg.ownerOnly) ? (msg.ownerOnly as unknown[]) : null);   // ★★★ b101 before onHwInfo       // ★★★ V12 the DX LOG key beside GALLERY — absent = not drawn
        // ★★ V12 VFO A/B: how many watch channels a listener may add here. Absent (an older server) = 0 = no toggle.
        // ★★★ …and whether it takes the A ⟷ B balance; re-sent here so a reconnect keeps the listener's balance.
        { const wb = msg.watchBal === true;
          if (wb !== this.watchBal) { this.watchBal = wb; this.cb.onWatch?.(); }
          if (wb && this.abOn && this.hwFirst) this._send({ type: 'watch', balance: this.abBalance }); }   // ★★★ beta93 once a socket
        { const wm = Number(msg.watch) || 0;
          if (wm !== this.watchMax) { this.watchMax = wm; if (wm < 1 && this.abOn) { if (this.abSel === 'B') { this.swapLive(); this.abSel = 'A'; } this.abOn = false; } this.cb.onWatch?.(); } }
        if (msg.tunerBw !== undefined)
          this.cb.onTunerBw?.(Number(msg.tunerBw) || 0, Number(msg.rfCentre) || 0,
                              msg.tunerBwAuto === true,
                              /* ★ -1 when an older server does not send it, which reads as
                               *  "no ceiling" and leaves the readout exactly as it was. */
                              msg.ifCap === undefined ? -1 : Number(msg.ifCap),
                              Array.isArray(msg.tunerBws)
                                ? (msg.tunerBws as unknown[]).map(Number).filter((n) => Number.isFinite(n) && n > 0)
                                : null);
        if (typeof msg.tzOffsetMin === 'number')
          this.cb.onServerClock?.(Number(msg.tzOffsetMin), String(msg.tzAbbr || ''),
                                  typeof msg.tz === 'string' ? msg.tz : '');
        this.cb.onDsActive?.(msg.dsActive === true,
          typeof msg.autoDs === 'boolean'
            ? { auto: msg.autoDs === true,
                belowHz: Number(msg.dsBelowHz) || 24e6,
                mode: Number(msg.ds) }
            : undefined);
        this.cb.onHwInfo?.(msg.gains ?? [], msg.rates ?? [], Number(msg.lockedRate) || 0,
                           Number(msg.maxFftRate) || 0, Number(msg.forceIdleSaver) === 1,
                           (msg.radio ?? null) as RadioCaps | null,
                           Number(msg.lockedCentre) || 0,
                           typeof msg.gainCap === 'number' ? msg.gainCap : -1,
                           msg.agcLocked === true,
                           msg.gainLocked === true,
                           typeof msg.ifGrFloor === 'number' ? msg.ifGrFloor : -1,
                           typeof msg.gainNow === 'number' ? msg.gainNow : undefined,
                           msg.agc === 1 || msg.agc === true,
                           Number(msg.ovlSteps) || 0,
                           typeof msg.adcPeak === 'number' ? msg.adcPeak : undefined,
                           Number(msg.rateNow) || 0);
        // ★★ Demodulators the OWNER has switched off. The server also REFUSES them, so this is
        //    not the enforcement — it is what lets us leave them out of the menu entirely.
        //    Offering a mode that will be refused reads as "the feature is broken"; not offering
        //    it reads as "this receiver is for HF", which is the truth.
        if (msg.digitalAgc !== undefined)
          this.cb.onDigitalAgc?.(msg.digitalAgc === 1 || msg.digitalAgc === true);
        if (msg.dabOnly !== undefined) this.cb.onDabOnly?.(msg.dabOnly === true);
        if (typeof msg.onlyMode === 'string') this.cb.onOnlyMode?.(msg.onlyMode);   // ★★ V12 the only mode ("" none)
        this.cb.onSingleMode?.(typeof msg.singleMode === 'string' ? msg.singleMode : '');   // ★★★ beta96 (absent = General)
        if (Array.isArray(msg.blocked)) this.cb.onBlockedModes?.(msg.blocked as string[]);
        if (typeof msg.nr === 'boolean' || typeof msg.notch === 'boolean') {
          this.cb.onDspState?.({
            nr: msg.nr === true, notch: msg.notch === true,
            // ★ Defaults TRUE when absent: an older server that does not report it still HAS the
            //   treatment on, so showing OFF would be a lie about the radio.
            wsp: msg.wsp !== false,
            ims: msg.ims !== false,
            ceq: msg.ceq !== false,
            nb: msg.nb !== false,
            nbx: typeof msg.nbx === 'boolean' ? msg.nbx : undefined,
            binaural: parseBinaural(msg.binaural),   // ★★ b101 Binaural AM / I/Q (absent = not offered)
            hetNotch: typeof msg.hetNotch === 'boolean' ? msg.hetNotch : undefined,   // ★★ b101 the whistle notch
            mainsNotch: typeof msg.mainsNotch === 'boolean' ? msg.mainsNotch : undefined,   // ★★ b101 ELECTRIC NOTCH
            mainsHz: msg.mainsHz === 60 ? 60 : msg.mainsHz === 50 ? 50 : undefined,
            mainsHzPicked: msg.mainsHzPicked === true,
            sharedExtras: (this.sharedExtrasNow = typeof msg.sharedExtras === 'boolean' ? msg.sharedExtras : undefined),   // ★★ b102 whose blanker (★ 12-09 kept for askHoldsFrame)
            nfmVoice: typeof msg.nfmvoice === 'boolean' ? msg.nfmvoice : undefined,
            // ★ Only forward what the server actually stated. `undefined` travels through as
            //   "no opinion" and the renderer leaves that control alone.
            /* ★★★ DECLARED IN THE TYPE IS NOT COPIED ON THE WIRE. `autobw` sat in this callback's
             *     parameter type for hours while never being copied here, so `s.autobw` was
             *     ALWAYS undefined — and `!!undefined` is false, which pinned AUTO BW's button OFF
             *     no matter what the radio reported or how many times the default was changed.
             *     The identical omission in onRdsX kept the IMS status blank. Both are the same
             *     trap: an object literal builds the payload, TypeScript checks only the fields
             *     you DID write, and a missing one is indistinguishable from a false one.
             *  ★ Forwarded as undefined when absent — "no opinion" is not "off", exactly as the
             *    comment above this callback says, and the renderer leaves the control alone. */
            autobw:   typeof msg.autobw === 'boolean' ? msg.autobw : undefined,
            autobwHz: typeof msg.autobwHz === 'number' ? msg.autobwHz : undefined,
            autobwStyle: typeof msg.autobwStyle === 'number' ? msg.autobwStyle : undefined,   // ★★★ b103
            autoBwModes: parseAutoBwModes(msg.autoBwModes),   // ★★ V12 where the AUTO key is drawn
            nrStrength: typeof msg.nrStrength === 'number' ? msg.nrStrength : undefined,
            nrAuto:   typeof msg.nrAuto   === 'boolean' ? msg.nrAuto   : undefined,
            rfNotch:  typeof msg.rfNotch  === 'boolean' ? msg.rfNotch  : undefined,
            dabNotch: typeof msg.dabNotch === 'boolean' ? msg.dabNotch : undefined,
            biasT:    typeof msg.biasT    === 'boolean' ? msg.biasT    : undefined,
            rspBiasT: typeof msg.rspBiasT === 'boolean' ? msg.rspBiasT : undefined,
            deemph:   typeof msg.deemph   === 'number'  ? msg.deemph   : undefined,
            stereo:   typeof msg.stereo   === 'boolean' ? msg.stereo   : undefined,
          });
        }
        // ★ Seconds left on a limited session, sent on connect so the clock starts THEN
        // rather than at the first warning. -1 = no limit / exempt.
        if (typeof msg.sessionSecsLeft === 'number' && msg.sessionSecsLeft >= 0) {
          // ★ Borrowed FIRST, so the clock paints in the right words the moment it starts (B10).
          if (msg.borrowed === true) this.cb.onBorrowed?.();
          this.cb.onSessionWarning?.(msg.sessionSecsLeft);
        }
        // ★★★ ARE WE ALREADY ADMIN? `hwinfo` has carried adminOk since the lock was built and
        //     NOTHING IN THIS CLIENT EVER READ IT — so an owner who connected as admin from the
        //     splash screen arrived with the server treating them as admin and the UI drawing
        //     every protected control greyed out. The only way back was to type the password a
        //     second time into the menu, which made the splash field look broken.
        //     ★ Same family as `doAdminUnlock` never being called: the state existed, the
        //       transport existed, and the two were never joined up.
        // ★★ ONLY THE POSITIVE. onAdmin(false) means "the password you just typed was refused"
        //    and pops an alert — but adminOk is false for every ordinary listener, so reporting
        //    it here would alert "that admin password was not accepted" on every single connect,
        //    to people who never typed one. Locked is already the default the UI draws.
        // ★★★ ...AND THE LOSS OF IT, WHICH IS THE HALF THAT WAS MISSING. Reporting only the
        //     POSITIVE is right for a listener who never typed a password — but it left a client
        //     that HAD been admin with no way to learn it no longer was. After the server's idle
        //     re-lock the menu still said UNLOCKED, the password row stayed hidden because
        //     unlocking had hidden it, and the admin page meanwhile asked for the password again:
        //     one receiver telling the owner two different things (Stuart, 2026-08-14).
        // ★★ The relock MESSAGE exists and is handled, but a message can be missed — a socket that
        //    reconnects, a client that joined after it was sent. hwinfo is the SERVER'S STANDING
        //    WORD and arrives continuously, so believing it in both directions is what makes this
        //    self-heal rather than depend on catching one packet.
        // ★ Only reported on a CHANGE, and never as a refusal, so it greys the controls without
        //   the "that password was not accepted" alert.
        if (msg.adminOk === true && (!this.adminBelief || this.hwFirst)) {   // ★★★ beta93 a change (or a new socket) only
          this.adminBelief = true;
          this.cb.onAdmin?.(true, false);
        } else if (msg.adminOk === false && this.adminBelief) {
          this.adminBelief = false;
          this.cb.onAdmin?.(false, true);
        }
        break;
      case 'rds':
        this.cb.onRds?.({
          // ★ Typed at the door: a wrong-typed field (ps as a number) used to reach the page's
          //   `.trim()` and throw. The callback guard would contain that; better not to need it.
          stereo: msg.stereo === true,
          ps: typeof msg.ps === 'string' ? msg.ps : '',
          radiotext: typeof msg.radiotext === 'string' ? msg.radiotext : '',
          pi: typeof msg.pi === 'number' ? msg.pi : -1, ecc: typeof msg.ecc === 'number' ? msg.ecc : 0,
          ber: typeof msg.ber === 'number' ? msg.ber : -1,
          sig: typeof msg.sig === 'number' ? msg.sig : -99,
          flags: typeof msg.tp === 'number' && typeof msg.ta === 'number' && typeof msg.af === 'number'
            ? { tp: msg.tp === 1, ta: msg.ta === 1, af: msg.af > 0 } : undefined,
          call: typeof msg.call === 'string' && /^[KW][A-Z]{3}$/.test(msg.call) ? msg.call : undefined,
          prog: msg.prog && typeof msg.prog === 'object'
            ? { img: String((msg.prog as { img?: unknown }).img ?? '').slice(0, 1000), text: String((msg.prog as { text?: unknown }).text ?? '').slice(0, 300) }
            : undefined,
        });
        break;
      case 'dial': {
        // ★★ Ask before tuning — the server's answer, through the app's own reader (dialChat.parseAsk).
        // ★ This listener's own country (server GeoIP, sent to this socket only) — the chat's language when the device's
        //   is not one it speaks (dialChat chatLangChoice). Absent on an old server, on loopback / LAN: English then.
        setChatLangInputs({ cc: typeof msg.cc === 'string' ? msg.cc : null });
        const ask = parseAsk(msg);
        this.tuneLocked = askLocked(ask);
        this.cb.onDial?.({
          mode: String(msg.mode || 'exclusive'),
          tuner: Number(msg.tuner) || 0,
          mine: msg.mine === true,
          you: Number(msg.you) || 0,
          listeners: Number(msg.listeners) || 0,
          away: Number(msg.away) || 0,   // ★ beta96 held places (dialChat DialState.away)
          decoding: msg.decoding === true,
          ...ask,
        });
        break;
      }
      // ★★★ THE DONGLE'S OVERLOAD PROTECTION MOVED THE GAIN. Distinct from the RSP's `rspstat`
      //     overload flag, which reports a HARDWARE condition: this reports an ACTION we took, so
      //     the chip can say which way the gain went rather than only that something is wrong.
      case 'ovl':
        this.cb.onOverload?.(Number(msg.steps) || 0, Number(msg.dir) || 0,
                            Number(msg.gain) || 0, msg.agc === 1 || msg.agc === true,
                            typeof msg.adcPeak === 'number' ? msg.adcPeak : undefined);
        break;
      case 'dial_refused':
        this.cb.onDialRefused?.();
        break;
      case 'said':
        // ★ An id we do not know how to draw is DROPPED, not shown raw — the client half of the
        //   rule that keeps free text off this channel in both directions.
        this.cb.onSaid?.(Number(msg.from) || 0, String(msg.id || ''), msg.admin === true,
                         msg as Record<string, unknown>);
        break;
      case 'users':
        this.cb.onUsers?.(Number(msg.n) || 0, Number(msg.max) || 0, Number(msg.away) || 0);
        break;
      case 'admin':
        // ok=true after a correct password; refused=true when a protected control was
        // rejected, which is how a client learns it is locked without having asked.
        // ★ relocked=true is the idle re-lock. It is NOT a refusal and NOT a failed password,
        //   so it must not raise the "that password was not accepted" alert — it gets its own
        //   callback and its own quiet pill.
        if (msg.relocked === true) {
          this.cb.onAdminRelocked?.(Number(msg.idleMin) || 0);
          this.cb.onAdmin?.(false, true);   // grey the controls, without the alert
          break;
        }
        // ★★ SUPERSEDED: somebody proved the owner's password more recently, somewhere else.
        //    Admin is exclusive and the latest login wins — an owner who has left a session open
        //    on another machine must still be able to take control from the one in their hand.
        //    ★ Not a refusal and not a wrong password, so it takes the relock path's quiet
        //      treatment rather than the alert: the controls grey, and it says why.
        if (msg.superseded === true) {
          this.cb.onAdminSuperseded?.();
          this.cb.onAdmin?.(false, true);
          break;
        }
        this.cb.onAdmin?.(msg.ok === true, msg.refused === true);
        break;
      case 'rdsx':
        this.cb.onRdsX?.({
          pty: Number(msg.pty ?? -1), tp: Number(msg.tp ?? -1),
          ta: Number(msg.ta ?? -1), ms: Number(msg.ms ?? -1),
          di: Number(msg.di ?? -1),
          ptyRaw: Number(msg.ptyRaw ?? -1), tpRaw: Number(msg.tpRaw ?? -1),
          taRaw: Number(msg.taRaw ?? -1), msRaw: Number(msg.msRaw ?? -1),
          diRaw: Number(msg.diRaw ?? -1),
          ct: Number(msg.ct ?? -1), ctoff: Number(msg.ctoff ?? 0),
          af: Array.isArray(msg.af) ? msg.af : [],
          afseen: Number(msg.afseen ?? 0),
          afAll: Array.isArray(msg.afAll) ? msg.afAll : [],
          grp: Array.isArray(msg.grp) ? msg.grp : [],
          gtot: Number(msg.gtot ?? 0),
          rtpTitle: String(msg.rtpTitle ?? ''),
          rtpArtist: String(msg.rtpArtist ?? ''),
          longPs: String(msg.longPs ?? ''),
          ptyn: String(msg.ptyn ?? ''),
          lang: Number(msg.lang ?? 0),
          pinDay: Number(msg.pinDay ?? 0),
          pinHour: Number(msg.pinHour ?? -1),
          pinMin: Number(msg.pinMin ?? 0),
          eon: Array.isArray(msg.eon) ? msg.eon : [],
          oda: Array.isArray(msg.oda) ? msg.oda : [],
          phase: Number(msg.phase ?? -1),
          ...(typeof msg.phaseSigned === 'number' && Number.isFinite(msg.phaseSigned) ? { phaseSigned: Number(msg.phaseSigned) } : {}),
          ...(typeof msg.lDev === 'number' && typeof msg.rDev === 'number' && Number.isFinite(msg.lDev) && Number.isFinite(msg.rDev)
              ? { lDev: Number(msg.lDev), rDev: Number(msg.rDev) } : {}),
          phaseCoh: Number(msg.phaseCoh ?? 0),
          phaseDrift: Number(msg.phaseDrift ?? 0),
          pilotDev: Number(msg.pilotDev ?? 0),
          pilotLock: Boolean(msg.pilotLock),
          rdsDev: Number(msg.rdsDev ?? 0),
          rdsDevPeak: Number(msg.rdsDevPeak ?? 0),   // ★ 0 on an older server — see the type
          rdsDevRaw: Number(msg.rdsDevRaw ?? 0),     // ★ diagnostic; 0 on an older server
          mpxSnr: Number(msg.mpxSnr ?? 0),
          multipath: Number(msg.multipath ?? 0),
          multipathOk: Number(msg.multipathOk ?? 0) === 1,
          snrOk: Number(msg.snrOk ?? 1) === 1,
          // ★ Default to 15000 (wide open), NOT 0. A server too old to send these would otherwise
          //   report a 0 Hz corner, which reads as "everything is being cut" — the alarming
          //   opposite of the truth.
          hiCutLmr: Number(msg.hiCutLmr ?? 15000),
          hiCutAud: Number(msg.hiCutAud ?? 15000),
          ifGain: Number(msg.ifGain ?? 0),
          ifCand: Number(msg.ifCand ?? 0),
          ifBw: Number(msg.ifBw ?? 0),
          /* ★★★ EVERY FIELD MUST BE COPIED HERE — THE INTERFACE DOES NOT DO IT. This builds an
           *     explicit object literal, so a field added to the server's message AND to the
           *     RdsExt type still arrives as `undefined` until it is named on this line. Nothing
           *     warns: the type says it exists, the wire carries it, the panel reads it, and it is
           *     silently absent. Three rounds of "still no IMS status" — after the message, the
           *     placement and the computation had each been fixed — came down to this. The old
           *     AUTO BW readout's permanent dash was the same omission.
           *  ★ If you add a field to RdsExt, add it here in the same edit. */
          imsBlend: Number(msg.imsBlend ?? 0),
          imsWhy: Number(msg.imsWhy ?? 1),
          ceqOn: Number(msg.ceqOn ?? 0) === 1,
          ceqAfter: Number(msg.ceqAfter ?? 0),
          nbRate: Number(msg.nbRate ?? 0),
          ceqWhy: Number(msg.ceqWhy ?? 3),
          xy: Array.isArray(msg.xy) ? msg.xy : [],
          mpx: Array.isArray(msg.mpx) ? msg.mpx : [],
          // ★ ABSENT = UNCHANGED, not empty: with eyeEvery the server sends the grids in every 3rd message only.
          eyeP: typeof msg.eyeP === 'string' ? (this.lastEye.P = msg.eyeP) : this.lastEye.P,
          eyeS: typeof msg.eyeS === 'string' ? (this.lastEye.S = msg.eyeS) : this.lastEye.S,
          eyeR: typeof msg.eyeR === 'string' ? (this.lastEye.R = msg.eyeR) : this.lastEye.R,
          eyeW: Number(msg.eyeW ?? 0),
          eyeH: Number(msg.eyeH ?? 0),
          eyeDev: Number(msg.eyeDev ?? 0),
          eyeAmp: Array.isArray(msg.eyeAmp) ? msg.eyeAmp.map(Number) : [0, 0, 0],
          mpxDev: Number(msg.mpxDev ?? 0),
          mpxAvg: Number(msg.mpxAvg ?? 0),      // ★ 0 on an older server — see the type
          mpxHold: Number(msg.mpxHold ?? 0),
          mpxNoise: Number(msg.mpxNoise ?? 0),
          mpxPow: Number(msg.mpxPow ?? 0),
          mpxPowS: Number(msg.mpxPowS ?? 0),      // ★ 0 = not sent (fresh tune, older server)
        });
        break;
      case 'sig':
        // Channel power and noise floor, both measured server-side on the full-rate FFT so
        // they do NOT move with the view. See onSpectrum's signal-meter note.
        // ★★ V12 VFO A/B round 3: `chanB` = VFO B's own level, the same measurement (absent = no VFO B / older server).
        // ★ b101 `cal` = the meter calibration (display only — see meterCalDb in the server).
        this.cb.onSigStat?.(Number(msg.chan), Number(msg.floor), typeof msg.chanB === 'number' ? msg.chanB : undefined,
                            typeof msg.cal === 'number' && Number.isFinite(msg.cal) ? msg.cal : undefined,
                            typeof msg.snr === 'number' && Number.isFinite(msg.snr) ? msg.snr : undefined,   // ★ b101 channel SNR
                            typeof msg.nrLive === 'number' && Number.isFinite(msg.nrLive) ? msg.nrLive : undefined,   // ★★★ Adaptive NR's level in use
                            typeof msg.ovlDbfs === 'number' && Number.isFinite(msg.ovlDbfs) ? msg.ovlDbfs : undefined,   // ★★★ b101 the bar's raw overload edge
                            msg.adcOvl === 1 || msg.adcOvl === true,   // ★★★ b101 the converter overloaded
                            typeof msg.snrPk === 'number' && Number.isFinite(msg.snrPk) ? msg.snrPk : undefined);   // ★★★ b101 display SNR
        break;
      case 'adc':
        this.cb.onAdcStat?.(Number(msg.peak), Number(msg.clip));
        break;
      case 'rx888stat':   // ★ V12 RX888: the AGC STATUS line, once a second (local_sdr_shim hotplug tick)
        this.cb.onRx888Stat?.(msg);
        break;
      case 'rspstat':
        this.cb.onRspStat?.(Number(msg.sysGain) || 0, Number(msg.lna) || 0, Number(msg.ifgr) || 0,
                            Number(msg.overload) === 1, Number(msg.settling) === 1, msg);
        break;
      case 'pong':
        if (this.lastPingAt) {
          const rtt = performance.now() - this.lastPingAt;
          this.cb.onRtt?.(rtt);
          this.rttHist.push(rtt);
          if (this.rttHist.length > 8) this.rttHist.shift();
          this._retuneTunePace();   // ★ a slow path clumps tunes too — the "ping" half of tunePace.ts
        }
        break;
    }
  }

  private _handleBinary(buf: ArrayBuffer) {
    // ★ Every drop counted — a frame thrown away in silence reads as a frozen waterfall.
    if (buf.byteLength < 22) { noteFault('web-spec', 'short-frame', new Error('frame too short'), `len=${buf.byteLength}`); return; }
    const dv = new DataView(buf);
    // ★ V12 the full-capture row (SPWB) — asked for with `wide=1`; the layer under the waterfall's history (wfWide.ts).
    if (dv.getUint32(0, true) === WIDE_MAGIC) {
      const w = parseWide(buf, U8_DBFS_OFFSET);
      if (w) this.cb.onWide?.(w);
      return;
    }
    if (dv.getUint32(0, true) !== SPEC_MAGIC) { noteFault('web-spec', 'bad-magic', new Error('bad magic'), `len=${buf.byteLength}`); return; }
    const flags = dv.getUint8(5);
    // shim only ever emits FULL_UINT8
    if (flags !== FLAG_FULL_U8) { noteFault('web-spec', 'unknown-flags', new Error('unexpected frame flags'), `flags=${flags}`); return; }

    const centerHz = Number(dv.getBigUint64(14, true));
    /* ★★ V12 beta83 THE SPAN STAMP (asked with `span=1`): a version-2 frame carries the Hz per bin of ITS OWN bins (f64 at
     *  22, body at 30). The rows go where those bins really are; a version-1 frame has only the config's span, as always. */
    let hdr = 22, binHz = 0;
    if (dv.getUint8(4) === 2) {
      if (buf.byteLength < 30) { noteFault('web-spec', 'short-frame', new Error('v2 frame too short'), `len=${buf.byteLength}`); return; }
      const b = dv.getFloat64(22, true);
      if (b > 0 && b < 1e9) binHz = b;
      hdr = 30;
    }
    const n = buf.byteLength - hdr;
    if (n <= 0) { noteFault('web-spec', 'empty-frame', new Error('frame with no bins')); return; }

    if (!this.bins || this.bins.length !== n) this.bins = new Float32Array(n);
    const bins = this.bins;
    const u8 = new Uint8Array(buf, hdr, n);

    // Bins arrive in FFT order (DC first, then +f, then -f). Rotate by n/2 so
    // the array runs low→high frequency for the renderer.
    const half = n >> 1;
    for (let i = 0; i < n; i++) {
      const src = (i + half) % n;
      bins[i] = u8[src] + U8_DBFS_OFFSET;
    }

    if (binHz > 0) this.stampHeal(binHz);
    const bwHz = (binHz > 0 ? binHz : this.cfg.binBandwidth) * n;
    this.cb.onBins?.(bins, centerHz, bwHz);
  }

  /** ★★★ V12 beta83 THE FRAMES ARE THE TRUTH ABOUT THEIR SPAN (NickB, HF+, 2026-11-18: after a big keypad jump the span stayed
   *  wrong until a tune or zoom). The app's VibeServerWsClient._stampHeal, the same rule: a stamp that has disagreed with the
   *  config for a whole second with nothing of ours in flight means the config is stale — the view takes the frames' span.
   *  ★ The second keeps a zoom on a slow link (old-span frames for a while after its config) from bouncing back. */
  private stampOffSince = 0;
  private stampHeal(binHz: number) {
    const cur = this.cfg.binBandwidth;
    if (this._viewInFlight() || !(cur > 0) || Math.abs(binHz - cur) <= binHz * 1e-4) { this.stampOffSince = 0; return; }
    const now = performance.now();
    if (this.stampOffSince === 0) { this.stampOffSince = now; return; }
    if (now - this.stampOffSince < 1000) return;
    this.cfg = { ...this.cfg, binBandwidth: binHz };
    this.view.binBandwidth = binHz;
    this.stampOffSince = 0;
  }

  // ── Outbound ───────────────────────────────────────────────────────────────

  /**
   * A sensible display span for a mode: roughly ten times the demod bandwidth.
   * Wide enough to see the signal in context, narrow enough that it isn't a
   * speck. (Same rule we settled on for the watch.)
   */
  private defaultSpanHz(mode: SDRMode): number {
    const [lo, hi] = MODE_BANDWIDTHS[mode];
    const bw = Math.abs(hi - lo);
    const span = bw * 10;
    const cap = this.cfg.maxBandwidth || span;
    return Math.max(MIN_SPAN_HZ, Math.min(span, cap));
  }

  /**
   * Tune the VFO. Recentres the view when locked (or when forced).
   *
   * `retarget` — for a DISCRETE JUMP (frequency entry, bookmark, search, spot):
   * also reset the span to something sensible for the mode. Carrying the old span
   * across a jump is how you end up tuning from 648 kHz AM (zoomed right in) to
   * 96.6 MHz FM and finding a single station filling a 250 kHz window. A jump to
   * a different band should not inherit the zoom of the one you left.
   */
  tune(frequency: number, mode?: SDRMode, opts?: { recenter?: boolean; retarget?: boolean }) {
    // ★★★ A JUMP INVALIDATES BUFFERED AUDIO. Everything in the playout buffer was demodulated at
    //     the old frequency, so after a big move it is the PREVIOUS station arriving late — up to
    //     a second of it, which is exactly the "audio lags the waterfall when I tune" report
    //     (Stuart, 2026-08-07: frequency entry and waterfall clicks).
    // ★★ ONLY ON A JUMP, and the threshold is the demodulator's own bandwidth. Flushing on every
    //    call would ruin holding the step button down: each 100 Hz nudge would drop the buffer and
    //    re-arm it, turning a smooth tune into stuttering silence. Below one bandwidth the
    //    buffered audio is still substantially the signal you are listening to, so it is kept.
    // ★★ V12 VFO B: a watch channel moves inside the window and moves NOTHING shared — no ask, no dial, no buffer flush.
    if (this.abOn && this.abSel === 'B') {
      if (frequency) this.frequency = Math.round(frequency);
      if (mode && mode !== this.mode) { this.setMode(mode); }
      else this.sendWatchAim(false);
      /* ★★★ THE VIEW FOLLOWS THE SELECTED VFO (Stuart, 2026-11-02 — the app's VibeServerWsClient._followB, the same
       *  rule): locked, it follows B; unlocked, it stays put until B would leave it. The server keeps VFO A's channel
       *  in view itself, not a watch channel, so B's edge is ours. The view's centre is held inside the radio's window
       *  (watch lo–hi), so following B asks nothing of the radio and VFO A is never moved by it. */
      this.viewToVfo(this.followVfo || !!opts?.recenter);
      return;
    }
    if (this.askBlocked()) return;       // ★★ ask before tuning — see tuneLocked
    if (this.dabHeld || this.adsbHeld || this.ismHeld || this.aisHeld || this.ndbHeld || this.vorHeld) return;   // ★ see dabHeld — the multiplex (the band) is the tuning
    const prev = this.frequency;
    this.lastLocalTuneAt = performance.now();   // ★ so a config echo is not mistaken for somebody else
    if (frequency) this.frequency = Math.round(frequency);
    {
      const bw = Math.abs(this.bandwidthHigh - this.bandwidthLow) || 3000;
      if (prev && Math.abs(this.frequency - prev) > bw) this.cb.onRetuneJump?.();
    }
    if (mode) this.setMode(mode);
    else this.tunePacer.push(null);   // ★ paced by the server's load — see tunePacer
    // ★★ AN ICOM'S VIEW FOLLOWS THE RADIO BY ITSELF — the scope is centred on its VFO, and a `zoom` sent
    //    here would be a span change (a retarget picks a "landing" span) on the owner's radio. Only a
    //    deliberate zoom moves the span.
    if (this.icomSpans) return;
    if (this.followVfo || opts?.recenter) {
      const n = this.cfg.binCount || 4096;
      let bb: number;
      if (opts?.retarget) {
        // A discrete jump. DON'T slam to the tight per-mode default — that lands a broadcast in a
        // ~20 kHz window that looks blocky/low-res (Stuart 2026-07-24). Instead: keep your current
        // zoom if it's already sensible, and only zoom PART way in from a wide view — to a
        // comfortable "landing" span, never all the way to the tight default. Clamp the preserved
        // zoom to [default, landing] so a jump across bands can't carry an absurdly tight window.
        const cur = (this.view.binBandwidth || this.cfg.binBandwidth) * n;
        const dflt = this.defaultSpanHz(this.mode);
        const landing = Math.min(this.cfg.maxBandwidth || Infinity, Math.max(dflt * 8, 200_000));
        const span = Math.max(dflt, Math.min(cur || landing, landing));
        bb = span / n;
      } else {
        bb = this.view.binBandwidth || this.cfg.binBandwidth;
      }
      if (bb) this.zoom(this.followCentreHz(this.frequency, bb), bb);   // ★★★ b100 see followCentre
    }
  }

  /** ★★★ b100 WHERE A FOLLOWING VIEW PUTS ITS CENTRE (src/services/satTune.ts satFollowCentreHz — Stuart 11-29, JO-97: "the
   *  off centre vfo is fighting the centred vfo setting in satellite mode"). Null = the dial, the ordinary centring. While
   *  SATELLITE has the receiver the page sets it: the LINE (dial + the lock's shift) beside the box. A step's follow used to
   *  centre the DIAL and the satellite anchor pulled the view back beside the box a second later — two moves, in opposite
   *  directions, on every press. Now the follow lands where the anchor wants it, once. */
  followCentre: ((dialHz: number, spanHz: number) => number) | null = null;
  private followCentreHz(dialHz: number, binBandwidth: number): number {
    const c = this.followCentre?.(dialHz, binBandwidth * (this.cfg.binCount || 4096));
    return c != null && Number.isFinite(c) && c > 0 ? c : dialHz;
  }

  setMode(mode: SDRMode) {
    if (this.adsbHeld || this.ismHeld || this.aisHeld || this.ndbHeld || this.vorHeld) return;   // ★ see adsbHeld — the page leaves ADS-B / ISM / AIS / NDB before picking a mode
    if (this.abOn && this.abSel === 'B') {   // ★★ V12 VFO B — its own mode, never the room's
      this.mode = mode;
      const bw = MODE_BANDWIDTHS[mode];
      if (bw) { this.bandwidthLow = bw[0]; this.bandwidthHigh = bw[1]; }
      this.sendWatchAim(true);
      return;
    }
    if (mode !== this.mode && this.askBlocked()) return;   // ★★ ask before tuning; re-picking changes nothing
    // ★ The mode's own tune carries the current frequency, so a frequency still held is already in it.
    this.tunePacer.cancel();
    this.mode = mode;
    this.lastLocalTuneAt = performance.now();   // ★ ours — configs already sent with the OLD mode must not undo it
    // ★ V12 FreeDV: the side the server will demodulate here, until its first report says which
    const bw = mode === 'freedv' ? freedvPassband(freedvSidebandAt(this.frequency, this.fdvSbSel)) : MODE_BANDWIDTHS[mode];
    if (bw) { this.bandwidthLow = bw[0]; this.bandwidthHigh = bw[1]; }
    // The shim IGNORES bandwidth fields on a tune that also changes mode
    // (local_sdr_shim.cpp:1529) — so send mode, then bandwidth separately.
    // ★ modeSet: this tune's mode is a CHOICE (the mode menu, a bookmark) — an Icom server applies a tune's mode only then,
    //   so a step's echo of a stale mode can never switch the radio (2026-11-04, Saber's IC-7300). Other servers ignore it.
    this._send({ type: 'tune', frequency: this.frequency, mode, modeSet: 1 });
    this._send({ type: 'bandwidth', bandwidthLow: this.bandwidthLow, bandwidthHigh: this.bandwidthHigh });
    if (mode === 'freedv') this._send(freedvSubMessage(null));   // ★ V12 FreeDV: the report at once, for the VTS line
    if (mode === 'm17') this._send(m17StatusMessage());          // ★ V12 M17 likewise
    if (mode === 'dvsig') this._send(dvsigStatusMessage());      // ★ V12 DV ID likewise
  }
  /** ★ V12 M17: ask for the current report (a room adopted already in M17). Read-only — never gated. */
  m17Status() { this._send(m17StatusMessage()); }
  /** ★ V12 DV ID: ask for the report (read-only), or pin AUTO / one system (the manual fallback). */
  dvsigStatus() { this._send(dvsigStatusMessage()); }
  dvsigPin(pin: DvPin) { this._send(dvsigPinMessage(pin)); }

  /** ★★ V12 FreeDV: AUTO or one sub-mode by hand ({"type":"freedv_sub","sub":…}); null only asks for the current report.
   *  Nothing is assumed — the page lights what the server's next report says. A CHOICE asks first on a shared dial (the
   *  room hears it); asking for the report changes nothing, so it never does. */
  /** ★ …and `sb`, the sideband: AUTO (FreeDV's convention, USB on every band since FreeDV 3.0) or USB / LSB by hand (Stuart 2026-11-16). */
  freedvSub(sub: FreeDvChoice | null, sb?: FreeDvSideband | null) {
    if ((sub || sb) && this.askBlocked()) return;
    if (sb) this.fdvSbSel = sb;
    this._send(freedvSubMessage(sub, sb));
  }
  /** ★ V12 FreeDV's sideband choice as last chosen or reported — the side drawn before the next report. */
  fdvSbSel: FreeDvSideband = 'auto';

  setBandwidth(low: number, high: number) {
    // ★ The one door every passband goes through (slider, bookmark, shared link), so the WFM floor
    //   is applied once, here — see WFM_MIN_BW_HZ.
    if (this.adsbHeld || this.ismHeld || this.aisHeld || this.ndbHeld || this.vorHeld) return;   // ★ see adsbHeld — the server ignores a passband in ADS-B, ISM, AIS and NDB
    [low, high] = clampPassband(this.mode, low, high);
    if (this.abOn && this.abSel === 'B') {   // ★★ V12 VFO B — its own passband
      this.bandwidthLow = low; this.bandwidthHigh = high;
      this.sendWatchAim(false);
      return;
    }
    // ★★ Ask before tuning — the passband is everybody's on a shared dial. Only a CHANGE asks.
    if ((low !== this.bandwidthLow || high !== this.bandwidthHigh) && this.askBlocked()) return;
    this.bandwidthLow = low;
    this.bandwidthHigh = high;
    this.lastLocalBwAt = performance.now();     // ★ see lastLocalBwAt
    this._send({ type: 'bandwidth', bandwidthLow: low, bandwidthHigh: high });
  }

  /* ★★★ AN ICOM'S ZOOM IS THE RADIO'S SPAN LADDER (plan §2.2). The scope has 475 real points, so a span
   *  between the rungs or narrower than the narrowest would be digital zoom — INVENTED resolution. Set by
   *  main.ts from hwinfo.radio.scope.spans; null on every other radio. Every zoom below is quantised to a
   *  rung and the CENTRE is always the radio's (a pan does nothing: the window follows the VFO, and the
   *  server answers with the config that says where it really is). */
  icomSpans: number[] | null = null;

  /** ★ Send `{"type":"icom_control", …}` — only values the radio listed survive (icomControlMsg); false =
   *  nothing was sendable. Receive-side fields only: there is no transmit message to build. */
  sendIcomControl(radio: IcomRadio | null, f: IcomControlFields): boolean {
    const m = icomControlMsg(radio, f);
    if (!m) return false;
    this._send(m as unknown as Record<string, unknown>);
    return true;
  }

  /** ★★ Send `{"type":"tef_control", …}` — a TEF6686's own controls (bw, ims, eq, deemph, agc, mono, antenna, band). */
  sendTefControl(f: Record<string, unknown>) { this._send({ type: 'tef_control', ...f }); }

  /** Current display span (Hz). */
  spanHz(): number {
    const n = this.cfg.binCount || 4096;
    return (this.view.binBandwidth || this.cfg.binBandwidth) * n;
  }

  viewCenterHz(): number { return this.view.centerHz || this.cfg.centerFreq; }

  /* ★★ V12 2026-11-30 FULLY ZOOMED OUT IS THE WHOLE LOCKED WINDOW (Stuart, the RX888's 0–32.4 MHz: "when fully zoomed out we
   *  shift over to the left to see the entire 0-30MHz" — "one click in then the centred behaviour then takes over"). On an
   *  owner's locked range the widest view was centred on the DIAL (648 kHz), so half the screen was "negative frequencies".
   *  A view whose span covers the whole window is centred on the window's middle; any narrower view is left exactly as asked. */
  private lockedCentreHz = 0;
  setLockedCentre(hz: number) {
    const was = this.lockedCentreHz;
    this.lockedCentreHz = hz > 0 ? hz : 0;
    /* ★★ 12-11 (Stuart, the Air: "still starts like this" — the first view centred on the dial, half of it below 0 Hz): the
     *  view is applied on connect BEFORE hwinfo says the range is locked, so nothing fitted it until the next zoom. When the
     *  lock first becomes known (or moves), fit the view we already have — one zoom, and only if it actually changes. */
    if (this.lockedCentreHz !== was && this.lockedCentreHz > 0) {
      const bb = this.view.binBandwidth || this.cfg.binBandwidth, c = this.viewCenterHz();
      if (bb > 0 && c > 0 && Math.abs(this.fitLocked(c, bb) - c) > 1) this.zoom(c, bb);
    }
  }
  fitLocked(centreHz: number, binBandwidth: number): number {
    const fs = this.captureBandwidth();
    if (!(this.lockedCentreHz > 0) || !(fs > 0)) return centreHz;
    const span = binBandwidth * (this.cfg.binCount || 4096);
    if (span >= fs * 0.98) return Math.round(this.lockedCentreHz);
    /* ★★ 12-11 …AND NO NARROWER VIEW HANGS OFF THE WINDOW'S EDGE (Stuart, the Air on MW: "when tuned to MW it shows the half
     *  black screen"). One click in from the whole window, the view centred on a 648 kHz dial ran from −7.4 MHz: half the
     *  screen below 0 Hz, nothing there to receive. The view keeps the dial centred wherever it can, and slides only as far
     *  as it must to stay inside lockedCentre ± fs/2 — the dial is still on screen, just off centre near the edges. */
    const lo = this.lockedCentreHz - fs / 2 + span / 2, hi = this.lockedCentreHz + fs / 2 - span / 2;
    return lo <= hi ? Math.min(hi, Math.max(lo, centreHz)) : centreHz;
  }

  // ── Capture geometry (mirrors of the shim's own maths) ──────────────────────
  // No protocol field carries these — the client reproduces the server's
  // arithmetic. Ported from UberSDRClient (captureBandwidth/localMargin/
  // rfCenterHz/panSpan), which mirrors the shim's viewDongleMargin/dongleForView.

  /** Real captured bandwidth (Hz) — the shim reports it as config.maxBandwidth. */
  captureBandwidth(): number { return this.cfg.maxBandwidth || 0; }

  /** Margin keeping the VFO inside the usable capture: above the 50 kHz
   *  auto-retune threshold AND clear of the RTL anti-alias rolloff (~10%). */
  private localMargin(fs: number): number { return Math.max(fs * 0.10, 60_000); }

  /** The RF (dongle) centre the shim is parked at: it follows the view but is
   *  clamped so the VFO stays captured, then locks. This is the "second VFO"
   *  marker — where the hardware actually is, vs where you're looking. */
  rfCenterHz(): number {
    const fs = this.captureBandwidth();
    if (!fs) return this.cfg.centerFreq;
    const lim = fs / 2 - this.localMargin(fs);
    const vfo = this.frequency;
    return Math.max(vfo - lim, Math.min(vfo + lim, this.viewCenterHz()));
  }

  /** How far the VIEW centre can roam before it hits the capture edge. */
  panSpan(): { loHz: number; hiHz: number } | null {
    const fs = this.captureBandwidth();
    if (!fs) return null;
    const reach = Math.max(0, fs - this.localMargin(fs) - this.spanHz() / 2);
    const vfo = this.frequency;
    return { loHz: vfo - reach, hiHz: vfo + reach };
  }

  /** Set view centre + span. binBandwidth is clamped to sane zoom limits. */
  zoom(frequency: number, binBandwidth: number) {
    if (this.dabHeld || this.adsbHeld || this.ismHeld || this.aisHeld || this.ndbHeld || this.vorHeld) return;   // ★ see dabHeld — a zoom narrows the IF under the mux
    const n = this.cfg.binCount || 4096;
    if (this.icomSpans) {
      if (this.icomFollowLocked) { this.cb.onIcomFollowLocked?.(); return; }
      // ★ The nearest RUNG (log distance, the server's own rule), centred on the radio. No MIN_SPAN_HZ
      //   floor (the 5 kHz rung is real) and no maxBandwidth cap (that is the current rung on an Icom).
      const i = nearestSpanIndex(this.icomSpans, binBandwidth * n);
      if (i < 0) return;
      const bb = this.icomSpans[i] / n;
      this.view.centerHz = Math.round(this.cfg.centerFreq || this.frequency);
      this.view.binBandwidth = bb;
      this._sendView(this.view.centerHz, bb);
      return;
    }
    const spanCap = this.cfg.maxBandwidth > 0 ? this.cfg.maxBandwidth : 30e6;
    const bb = Math.max(MIN_SPAN_HZ / n, Math.min(binBandwidth, spanCap / n));
    this.view.centerHz = Math.round(this.fitLocked(frequency, bb));
    this.view.binBandwidth = bb;
    this._sendView(this.view.centerHz, bb);
  }

  /** ★★ beta93 a view `spanHz` wide centred on `centreHz` (SATELLITE's opening view — SatPicked.view). The usual clamps. */
  zoomSpan(centreHz: number, spanHz: number) {
    if (!(spanHz > 0)) return;
    this.zoom(centreHz, spanHz / (this.cfg.binCount || 4096));
  }

  /**
   * Zoom by a factor about an ANCHOR frequency (>1 = zoom in). The anchor stays
   * pinned under the same screen position, so wheel-zooming homes in on whatever
   * you pointed at.
   *
   * Zooming about the VIEW CENTRE (the old behaviour) meant that when locked —
   * where the view centre IS the VFO — every zoom felt welded to the RF centre and
   * you couldn't zoom in on anything else.
   *
   * Omit the anchor to zoom about the VFO, which is what the +/- buttons want:
   * the thing you're listening to stays put and the span closes in around it.
   */
  zoomBy(factor: number, anchorHz?: number) {
    if (this.dabHeld || this.adsbHeld || this.ismHeld || this.aisHeld || this.ndbHeld || this.vorHeld) return;   // ★ see dabHeld
    const bb = this.view.binBandwidth || this.cfg.binBandwidth;
    if (!bb) return;
    const n = this.cfg.binCount || 4096;
    // ★★ AN ICOM: one press = one RUNG of the radio's ladder, whatever the factor — a wheel's 1.1× would
    //    otherwise round back to the rung it is on and the zoom would never move.
    if (this.icomSpans) {
      if (factor === 1) return;
      const rung = spanStep(this.icomSpans, bb * n, factor > 1 ? +1 : -1);
      if (rung > 0) this.zoom(this.frequency, rung / n);
      return;
    }

    // Clamp FIRST, so the anchor maths uses the span we'll actually get —
    // otherwise, at the zoom limit, the centre would keep sliding towards the
    // anchor while the span refused to change.
    const spanCap = this.cfg.maxBandwidth > 0 ? this.cfg.maxBandwidth : 30e6;
    const newBb = Math.max(MIN_SPAN_HZ / n, Math.min(bb / factor, spanCap / n));
    const actual = bb / newBb;               // the zoom we're really applying

    const anchor = anchorHz ?? this.frequency ?? this.viewCenterHz();
    const centre = this.viewCenterHz();
    const newCentre = anchor - (anchor - centre) / actual;

    this.zoom(newCentre, newBb);
  }

  /** Enter or leave DAB, optionally naming the multiplex and service.
   *  ★ The server sets the radio to 2.048 MS/s and the block centre itself — the client never
   *    tunes in DAB mode, because there is no VFO in a multiplex. */
  /** ★★★ DAB OWNS THE DIAL AND THE VIEW. An ensemble is one 1.536 MHz block: there is nothing to
   *  tune inside it and nothing to zoom into, and on an RTL the IF filter FOLLOWS the view, so a
   *  zoom cuts the multiplex. Stuart, 2026-09-07: "the zoom still worked instead of being locked
   *  out… the spectrum can be clicked which knocks the multiplex tuning off". The server already
   *  refused `tune`; it was `zoom` (a click or a pan) that parked the dongle to follow the view.
   *  ★ ONE READER: every path that moves the dial or the view — arrows, wheel, keys, drag, tap,
   *    search, bookmark — ends in tune()/zoom()/pan()/resetView(), so the hold lives here and not
   *    at each call site. The multiplex is stepped through dab(), which is the one door left open. */
  dabHeld = false;

  /** ★★★ REPORTS FROM BEFORE OUR EXIT ARE DROPPED (2026-10-05). The server reports DAB twice a second
   *  from its DSP thread, so one already on the wire when our `dab off` lands — or, on a server without
   *  dabModeEnd, one sent AFTER its `dab_off` — arrives out of DAB, and onDab reads a report while out as
   *  "somebody put this receiver on a multiplex" and re-opens the box (Stuart, Pi 2, 23:06: the box
   *  "popped up again … over the MW signal"). Quiet from our off until the server's dab_off (5 s at
   *  most) plus a 1.5 s tail; our own entry ends it. The app's DabExitGuard is the same rule. */
  private dabQuietUntil = 0;
  dab(on: boolean, channel?: number, sid?: number) {
    if (this.askBlocked()) return;     // ★★ ask before tuning — the multiplex is everybody's on a shared dial
    if (on) this.tunePacer.cancel();   // ★ a held tune must not land on top of the multiplex
    this.dabQuietUntil = on ? 0 : Date.now() + 5000;
    this.dabHeld = on;
    this.serverTakesDial();   // ★ the dial that follows is the server's — see serverTakesDial
    const m: Record<string, unknown> = { type: 'dab', on: on ? 1 : 0 };
    if (channel !== undefined) m.channel = channel;
    if (sid !== undefined) m.sid = sid;
    this._send(m);
  }
  /** ★★ V12 own station (docs/v12/DAB-OWN-STATION.md): with the server's `own.on`, a pick changes only THIS listener's audio — not
   *  a shared action, so ask-before-tuning does not hold it (the owner's scan lock still does). */
  dabService(sid: number) { if (this.dabOwnOn ? this.scanLocked : this.askBlocked()) return; this._send({ type: 'dab_service', sid }); }
  /** ★★ V12: start / stop a DAB band scan. The server decides who may (dabBandScanWhyNot) and answers in words. */
  dabScan(on: boolean) { this._send({ type: 'dab_scan', on: on ? 1 : 0 }); }
  /** ★★ V12: ask for the last scan's state (a `dab_scan` back) — read-only, anyone; an older server ignores the type. */
  dabScanGet() { this._send({ type: 'dab_scan_get' }); }

  /** ★★ ADS-B HOLDS THE DIAL AND THE VIEW, as DAB does (see dabHeld): the server ignores tune, mode,
   *  bandwidth, zoom, reset, tunerbw and sampleRate while in it, so they are stopped here — the page
   *  greys the controls (adsbLockControls in main.ts). Set by our own entry and by any `adsb` report. */
  adsbHeld = false;
  /** ★ What each aircraft is (adsb_info), per hex, merged into every report. */
  private adsbInfo = new AdsbInfoStore();
  /** ★★ V12 beta96 the ADS-B table as the delta listener holds it (adsbDelta.ts). */
  private adsbDelta = new AdsbDeltaStore();
  /** ★ A report already on the wire when our `adsb off` lands is a ghost — the DAB rule (dabQuietUntil). */
  private adsbQuietUntil = 0;
  adsb(on: boolean) {
    if (this.askBlocked()) return;     // ★★ ask before tuning — ADS-B takes the whole shared radio
    if (on) this.tunePacer.cancel();
    this.adsbQuietUntil = on ? 0 : Date.now() + 5000;
    this.adsbHeld = on;
    this.serverTakesDial();   // ★ the dial that follows is the server's — see serverTakesDial
    if (on) this.wholeLastAt.adsb = Date.now();   // ★ the silence clock starts at the ask (wholeModeResume.holdLapsed)
    this._send({ type: 'adsb', on: on ? 1 : 0 });
  }

  /** ★★ ISM HOLDS THE DIAL AND THE VIEW as ADS-B does — the arrows step BANDS instead (ism({step})), and an exact
   *  frequency goes through ism({hz}) (the frequency box). Set by our own entry and by any `ism` report. */
  ismHeld = false;
  private ismQuietUntil = 0;
  /** ★★ NDB (V12): the receiver is on the LF beacon band. Tuning, mode and passband stay the listener's (inside the
   *  capture); the view, the rate and the IF filter are the mode's. */
  ndbHeld = false;
  private ndbQuietUntil = 0;
  ndb(on: boolean) {
    if (this.askBlocked()) return;     // ★★ ask before tuning — NDB moves the whole shared radio
    if (on) this.tunePacer.cancel();
    this.ndbQuietUntil = on ? 0 : Date.now() + 5000;
    this.ndbHeld = on;
    this.serverTakesDial();   // ★ the dial that follows is the server's — see serverTakesDial
    if (on) this.wholeLastAt.ndb = Date.now();
    this._send({ type: 'ndb', on: on ? 1 : 0 });
  }
  ndbFind(q: string, limit = 60) { this._send({ type: 'ndb_find', q: String(q).slice(0, 40), limit }); }
  ndbStats() { this._send({ type: 'ndb_stats' }); }
  /** ★★ V12 2026-11-04: the OWNER's decision on a "Suspected …" beacon (owner-only on the server: adminGate). */
  ndbConfirm(act: 'confirm' | 'reject' | 'forget', ident: string, hz: number, airfield: string) {
    this._send({ type: 'ndb_confirm', act, ident: String(ident).slice(0, 6), hz: Math.round(hz), airfield: String(airfield).slice(0, 4) });
  }
  /** Enter / change band / step / exact frequency / leave. ★ The server owns the band: what it reports is the truth. */
  ism(on: boolean, o: { band?: string; step?: number; hz?: number } = {}) {
    if (this.askBlocked()) return;     // ★★ ask before tuning — ISM takes the whole shared radio
    if (on) this.tunePacer.cancel();
    this.ismQuietUntil = on ? 0 : Date.now() + 5000;
    this.ismHeld = on;
    this.serverTakesDial();   // ★ the dial that follows is the server's — see serverTakesDial
    if (on) this.wholeLastAt.ism = Date.now();
    const m: Record<string, unknown> = { type: 'ism', on: on ? 1 : 0 };
    if (on && o.band) m.band = o.band;
    if (on && o.step) m.step = o.step > 0 ? 1 : -1;
    if (on && o.hz && o.hz > 0) m.hz = Math.round(o.hz);
    this._send(m);
  }

  /** ★★ AIS HOLDS THE DIAL AND THE VIEW as ISM does — two fixed channels, nothing to step. */
  aisHeld = false;
  private aisQuietUntil = 0;
  /** ★★★ beta96 `band` 'ais+dsc' = the maritime combination (vibeserver.json aisDsc) — AIS + DSC channel 70 together. */
  ais(on: boolean, band?: string) {
    if (this.askBlocked()) return;     // ★★ ask before tuning — AIS takes the whole shared radio
    if (on) this.tunePacer.cancel();
    this.aisQuietUntil = on ? 0 : Date.now() + 5000;
    this.aisHeld = on;
    this.serverTakesDial();   // ★ the dial that follows is the server's — see serverTakesDial
    if (on) this.wholeLastAt.ais = Date.now();
    this._send(on && band ? { type: 'ais', on: 1, band } : { type: 'ais', on: on ? 1 : 0 });
  }
  /* ★★ V12 AIRCRAFT DATALINK: `band` 'acars' | 'vdl2' (vibeserver.json avdataBands); omitted = where it last was. */
  avHeld = false;
  private avQuietUntil = 0;
  avdata(on: boolean, band?: string) {
    if (this.askBlocked()) return;     // ★★ ask before tuning — it takes the whole shared radio to the airband
    if (on) this.tunePacer.cancel();
    this.avQuietUntil = on ? 0 : Date.now() + 5000;
    this.avHeld = on;
    this.serverTakesDial();   // ★ the dial that follows is the server's — see serverTakesDial
    this._send(on && band ? { type: 'avdata', on: 1, band } : { type: 'avdata', on: on ? 1 : 0 });
  }
  /* ★★ V12 RADIOSONDES: `band` 'lo' | 'mid' | 'hi' | 'all' (vibeserver.json sondesBands); omitted = where it last was. */
  sdHeld = false;
  private sdQuietUntil = 0;
  sondes(on: boolean, band?: string) {
    if (this.askBlocked()) return;     // ★★ ask before tuning — it takes the whole shared radio to 400 MHz
    if (on) this.tunePacer.cancel();
    this.sdQuietUntil = on ? 0 : Date.now() + 5000;
    this.sdHeld = on;
    this.serverTakesDial();   // ★ the dial that follows is the server's — see serverTakesDial
    this._send(on && band ? { type: 'sondes', on: 1, band } : { type: 'sondes', on: on ? 1 : 0 });
  }
  /* ★★ V12 THE VOR / ILS MAP (docs/v12/VOR-MAP.md): the whole radio sweeps 108–118 MHz — NDB's rules. */
  vorHeld = false;
  private vorQuietUntil = 0;
  vormap(on: boolean) {
    if (this.askBlocked()) return;     // ★★ ask before tuning — it takes the whole shared radio across the navaid band
    if (on) this.tunePacer.cancel();
    this.vorQuietUntil = on ? 0 : Date.now() + 5000;
    this.vorHeld = on;
    this.serverTakesDial();   // ★ the dial that follows is the server's — see serverTakesDial
    this._send({ type: 'vormap', on: on ? 1 : 0 });
  }
  /* ★★ V12 SATELLITES: the picker's question (free — it changes nothing) and the Doppler lock (moves the dial on a shared
   *  receiver, so it asks before tuning like a tune does). */
  satList() { this._send({ type: 'sat_list' }); }
  satTrack(norad: number, aos: number, los: number) { this._send({ type: 'sat_list', op: 'track', norad, aos, los }); }
  satLock(on: boolean, norad?: number) {
    if (this.askBlocked()) return;
    this._send(on ? (norad ? { type: 'sat', op: 'lock', norad } : { type: 'sat', op: 'lock' }) : { type: 'sat', op: 'unlock' });
  }
  /* ★★★ SATELLITE MODE (docs/v12/SATELLITE-MODE.md THE CONTRACT): a pick tunes, locks and attaches the decoder in one step
   *  on the server, so it asks before tuning like a tune; the Doppler key and the drop (leaving the mode) do not move the
   *  dial by themselves, but the drop is always sent — a held lock must never outlive the mode. */
  satPick(norad: number, tx: number, doppler: boolean): boolean {
    if (this.askBlocked()) return false;
    this.serverTakesDial();   // ★ the pick tunes on the server — its dial must be adopted
    this._send(satPickMsg(norad, tx, doppler)); return true;
  }
  satDoppler(on: boolean) { this._send(satDopplerMsg(on)); }
  /** ★★ b101 VIBESERVER SIMPLE: this listener's position for the server's satellite engine (its 4-character square's
   *  centre only — satPlace.ts), or null = CLEAR. Moves no dial: not gated by ask-before-tuning here (the server's gate
   *  still applies to `sat`). */
  satPlace(p: { lat: number; lon: number } | null) { const m = satPlaceMsg(p); if (m) this._send(m); }
  satDrop() { this.serverTakesDial(); this._send({ ...SAT_DROP_MSG }); }
  /** ★★★ beta92 OPEN IN VFO B: another downlink of the picked bird on THIS listener's VFO B (it moves nobody's dial — no
   *  ask-before-tuning; the server checks the window, the slots and VFO B's own rules). Off = VFO B's usual off. */
  satVfoB(norad: number, tx: number) { this._send(satVfoBMsg(norad, tx)); }
  satVfoBOff() { this._send({ ...SAT_VFOB_OFF_MSG }); }
  /** One ship's track (the map's card) — a read; the answer arrives as onAisTrail. */
  aisTrail(mmsi: number) { if (mmsi > 0) this._send({ type: 'ais_trail', mmsi }); }

  /* ── ★★★ COMING BACK TO A WHOLE-RADIO MODE (src/services/wholeModeResume.ts — the app's rule, one reader each side). A
   *  phone's browser that backgrounds the tab is suspended like the app, and its socket dies with it; the server gives
   *  the radio back once nobody is here, telling nobody — so the page held the mode (map up, dial locked) for ever. ── */
  /** When the socket now OPEN opened (Date.now()), 0 = none open. Report silence is measured from here. */
  private specOpenAt = 0;
  spectrumOpenSince(): number { return this.ws && this.ws.readyState === WebSocket.OPEN ? this.specOpenAt : 0; }
  /** Date.now() of the last report of each whole-radio mode. */
  private wholeLastAt: Record<WholeKind, number> = { adsb: 0, ndb: 0, ism: 0, ais: 0 };
  wholeReportAt(kind: WholeKind): number { return this.wholeLastAt[kind]; }
  /** ★★ ASK for the mode back — a QUESTION the server answers (granted only if nobody else is on the radio and nobody has
   *  tuned it since). @return false if it could not be asked (no open socket, or the dial is somebody else's). */
  modeResume(kind: WholeKind): boolean {
    if (this.askBlocked()) return false;
    if (!this.ws || this.ws.readyState !== WebSocket.OPEN) return false;
    this._send({ type: 'mode_resume', mode: kind });
    return true;
  }

  /* ★★★ ASK BEFORE TUNING (docs/TUNING-ETIQUETTE.md) — the server said this listener may not move the shared dial yet
   *  (dial.tuneLocked, read by dialChat.parseAsk — the app's reader, one file). THE ONE GATE for every way this page
   *  tunes — drum, keys, spectrum click, entry, bookmarks, search, a pad, the keyboard: tune(), setMode(),
   *  setBandwidth(), dab() and dabService() refuse while it is set, tell the page (onTuneLocked → the chat key and the
   *  banner flash), and ask the server for the room's state so anything drawn early snaps back. Never inferred
   *  here; an old server's silence leaves it false. */
  private tuneLocked = false;
  /** ★★★ 12-09 hwinfo sharedExtras (the blanker is this listener's own) — askHoldsFrame */
  private sharedExtrasNow: boolean | undefined = undefined;
  private askStateAt = 0;
  isTuneLocked(): boolean { return this.tuneLocked; }
  /** ★★ AN ICOM UNDER THE OWNER LOCK ("Listeners follow the radio") for a listener who is not the signed-in
   *  admin: tune, mode, passband and span would only be refused by the server (notice + config), so they are
   *  stopped HERE and the page says why — a control that bounces reads as a broken one. Set by main.ts from
   *  icomMayTune(); false on every other radio. */
  icomFollowLocked = false;
  /** ★★ V12: AN OWNER'S SCAN HOLDS THE RADIO (`dab_scan` / `fm_scan` with lock:true) and this listener is not the
   *  signed-in admin — every tune is stopped here, as the server would refuse it (scanLockRefuses). Set by main.ts. */
  scanLocked = false;
  private askBlocked(): boolean {
    if (this.icomFollowLocked) { this.cb.onIcomFollowLocked?.(); return true; }
    if (this.scanLocked) return true;
    if (!this.tuneLocked) return false;
    this.cb.onTuneLocked?.();
    const now = performance.now();
    if (now - this.askStateAt > 1000) { this.askStateAt = now; this._send({ type: 'state' }); }
    return true;
  }
  private dabAsm = new DabAssembler();
  private dabWideJoin = new DabWideJoin();
  private cfgShared = false;   // the last config's `shared`
  private dabOwnOn = false;   // ★★ V12 own station — the last report's own.on
  private drmScopesOn = false;
  private drmScopesSaidAt = 0;
  /** ★★ V12 (Stuart 12-03): this listener hears an out-of-spec PS station RAW rather than CORRECTED (the default). */
  drmPsRaw = (() => { try { return localStorage.getItem('vibe.drmPsRaw') === '1'; } catch { return false; } })();
  private drmPsSaidAt = 0;
  setDrmPsRaw(raw: boolean) {
    this.drmPsRaw = raw;
    this.drmPsSaidAt = Date.now();
    this._send({ type: 'drm_ps', raw: raw ? 1 : 0 });
  }
  /** ★★ 12-16 play this DRM programme (a short id; −1 = the first, the default). On a shared dial it is the room's. */
  setDrmService(i: number) { this._send({ type: 'drm_svc', i }); }
  private drmIqAt = 0;
  /** ★★ V12 the DRM Signal pane is showing: the server sends its constellation ({"type":"drm_iq"}) only then, and copies no
   *  cells while nobody looks. Sent only on a change; restated by the self-healing check in 'drm' after a reconnect. */
  drmScopes(on: boolean) {
    if (on === this.drmScopesOn) return;
    this.drmScopesOn = on;
    this.drmScopesSaidAt = Date.now();
    this._send({ type: 'drm_scopes', on: on ? 1 : 0 });
  }
  private dabScopesOn = false;
  private dabScopesSaidAt = 0;
  /** ★ The DAB Signal pane is showing (dab=2): the constellation + impulse response come with each report only then.
   *  Sent only on a change; restated by the self-healing check above after a reconnect. */
  dabScopes(on: boolean) {
    if (on === this.dabScopesOn) return;
    this.dabScopesOn = on;
    this.dabScopesSaidAt = Date.now();
    this._send({ type: 'dab_scopes', on: on ? 1 : 0 });
  }
  /** ★ Advanced RDS: ask for the eye diagrams in every 2nd message (~2/s at the ~3.9/s rdsx rate) — they are ~8 of each ~9 kB and
   *  build slowly; the last picture is kept in between (see 'rdsx'). The server only does this for a socket
   *  that asks, so installed apps keep the full stream. Off when the panel closes. */
  // ★★ AND IT READS BETTER: at ~2/s each eye picture stays up long enough to see it open or close — Stuart,
  //    2026-09-19: "slowing down the scopes actually makes the changes more visible". Do not raise it for smoothness.
  rdsxLight(on: boolean) { this._send({ type: 'rdsx', on: on ? 1 : 0, eyeEvery: 2 }); }
  private lastEye = { P: '', S: '', R: '' };
  /** ★ Raw IQ out for THIS session — see the audio panel's row. */
  iqOut(on: boolean, rate = 48000) { this._send({ type: 'iqout', on: on ? 1 : 0, rate }); }
  /** The VibeIQ bridge's tune, relayed through the session (an rtl_tcp SET_FREQUENCY). */
  iqTune(hz: number) { this._send({ type: 'iqtune', hz: Math.round(hz) }); }

  /** ⌖ ZOOM TO VFO: centre on the dial at `spanHz` across the server's bins (main.ts, the floating chip). */
  zoomToVfo(spanHz: number) {
    const n = this.cfg.binCount || 4096;
    this.zoom(this.frequency, Math.max(MIN_SPAN_HZ, spanHz) / n);
  }

  pan(frequency: number) {
    this.zoom(frequency, this.view.binBandwidth || this.cfg.binBandwidth);
  }

  resetView() { if (this.dabHeld || this.adsbHeld || this.ismHeld || this.aisHeld || this.ndbHeld || this.vorHeld) return; this._send({ type: 'reset' }); }

  /** Frame decimation: server emits only every Nth frame. NB this saves BANDWIDTH
   *  ONLY — the server still computes every FFT. Use setFftRate() to save power. */
  setRateDivisor(n: number) { this._send({ type: 'set_rate', divisor: Math.max(1, Math.round(n)) }); }

  /** Live spectrum frame rate on the SERVER. Lowering it makes the serving phone
   *  skip the FFT work outright, so it saves real CPU and radio power — the point
   *  of the idle throttle. Audio is unaffected. */
  setFftRate(fps: number) { this._send({ type: 'fftRate', value: fps }); }

  // Hardware controls — the client drives the remote radio.

  /**
   * Set tuner gain — COALESCED, like the view sender, and for a harder reason.
   *
   * Every gain message becomes a synchronous USB control transfer to the dongle,
   * on the same bus that is carrying the bulk IQ stream. Dragging the slider fired
   * one per step (~10 in 200ms), and each one elbows the sample flow aside — which
   * is audible as breakup while you drag. Rate-limit to one per GAIN_SEND_MS, with
   * the trailing edge always delivered so the gain you release on is the gain the
   * radio actually ends up at.
   */
  setHwGain(tenthDb: number, auto: boolean) {
    this.pendingGain = { tenthDb, auto };
    const wait = this.lastGainAt + GAIN_SEND_MS - performance.now();
    if (wait <= 0) { this._flushGain(); return; }
    if (!this.gainTimer) {
      this.gainTimer = window.setTimeout(() => {
        this.gainTimer = null;
        this._flushGain();
      }, wait);
    }
  }

  private _flushGain() {
    const p = this.pendingGain;
    if (!p) return;
    this.pendingGain = null;
    this.lastGainAt = performance.now();
    this._send(p.auto ? { type: 'gain', auto: true } : { type: 'gain', value: Math.round(p.tenthDb) });
  }
  setHwBiasT(on: boolean)  { this._send({ type: 'biasT', on }); }
  setHwAgc(on: boolean)    { this._send({ type: 'agc', on }); }
  setHwPpm(ppm: number)    { this._send({ type: 'ppm', value: Math.round(ppm) }); }
  /** ★★ V12 auto-PPM, the owner's two buttons (admin-gated on the server, as the ppm is). */
  setAutoPpm(on: boolean)  { this._send({ type: 'autoppm', on }); }
  resetAutoPpm()           { this._send({ type: 'autoppm_reset' }); }
  setHwSampleRate(r: number) { if (this.adsbHeld || this.ismHeld || this.aisHeld || this.ndbHeld || this.vorHeld) return; this._send({ type: 'sampleRate', value: Math.round(r) }); }
  /** ★ The tuner's IF filter in Hz; 0 = librtlsdr's automatic choice. RTL only. */
  /** ★ TEF6686-style automatic demodulator bandwidth. FM broadcast only; server-wide. */
  setAutoBw(on: boolean) { this._send({ type: 'autobw', on }); }
  setAutoBwStyle(v: number) { this._send({ type: 'autobwstyle', v }); }   // ★★★ b103 0 DEFAULT, 1 CLEANER, 2 FIDELITY
  setTunerBandwidth(hz: number) { if (this.adsbHeld || this.ismHeld || this.aisHeld || this.ndbHeld || this.vorHeld) return; this._send({ type: 'tunerbw', value: Math.round(hz) }); }
  setHwDirectSampling(v: 0 | 1 | 2) { this._send({ type: 'directSampling', value: v }); }
  /** ★ The owner's AUTOMATIC crossover — admin-gated server side, because unlike direct sampling
   *  itself this PERSISTS and outlives whoever set it. Turning it off leaves the tuner wherever it
   *  currently is; the OFF/ON buttons then mean what they say. */
  setHwAutoDirectSampling(on: boolean) { this._send({ type: 'autoDirectSampling', value: on ? 1 : 0 }); }

  // Audio DSP — runs server-side in the shim (the client stays a thin renderer).
  /** ★★★ On/off goes out IN WORDS (vibeSquelch.ts): `db` alone with "<= -100 = off" made every threshold
   *  below -100 dBFS an OFF — where an Airspy HF+'s quiet airband channel sits (Stuart, 2026-10-14). */
  setSquelch(db: number) {
    this.sqlDb = db;
    // ★★ V12 VFO B: its own squelch (a quiet calling channel stays silent until it opens), on the watch channel.
    if (this.abOn && this.abSel === 'B') { this.lastLocalWatchAt = performance.now(); this._send({ type: 'watch', id: 1, sql: db, sqlOn: vsSqlOn(db) }); return; }
    this._send(vsSquelchMsg(db));
  }
  /** ★★★ `auto` = Adaptive NR (omitted = leave the server's setting as it is; an older server ignores it). */
  setNr(on: boolean, strength: number, auto?: boolean) {
    if (auto !== undefined) this.nrAutoLast = auto;
    this.lastNr = { on, strength, auto };
    this._send(nrMsg(on && !this.digital, strength, auto, this.nrAt));
    this.onNrSent?.(this.nrWantNow());
  }
  setNotch(on: boolean) { this.lastNotch = on; this._send(notchMsg(on && !this.digital, this.nrAt)); this.onNrSent?.(this.nrWantNow()); }
  /** ★★ b101 the WHISTLE NOTCH (the server's vibedsp/het_notch.h) — what AUTO NOTCH switches in the AM family. */
  setHetNotch(on: boolean) { this._send({ type: 'hetnotch', on }); }
  /** ★★ b101 ELECTRIC NOTCH (the server's vibedsp/mains_notch.h) — this listener's; hz omitted = keep the grid it has. */
  /* ★★★ b103 with `at` (the NR's): on plain audio (a TEF) the page runs it itself while its engine has the values — the
   *  server then runs none. Elsewhere the server ignores `at` and runs it as before. */
  setMainsNotch(on: boolean, hz?: 50 | 60) {
    this.lastMains = on; if (hz) this.mainsHzNow = hz;
    const m: Record<string, unknown> = { type: 'mainsnotch', on: on && !this.digital, at: this.nrAt ?? 'server' };
    if (hz) m.hz = hz;
    this._send(m);
    this.onNrSent?.(this.nrWantNow());
  }
  /** ★★★ b103 the grid the server says this listener's ELECTRIC NOTCH runs on (hwinfo mainsHz) — the page's own engine uses it */
  noteMains(on: boolean, hz: number) {
    const h = hz === 60 ? 60 : 50;
    if (on === this.lastMains && h === this.mainsHzNow) return;
    this.lastMains = on; this.mainsHzNow = h;
    this.onNrSent?.(this.nrWantNow());
  }
  private lastMains: boolean | null = null;
  private mainsHzNow: 50 | 60 = 50;
  /* ★★★ b101 WHERE THIS LISTENER'S NR RUNS (clientNr.ts): 'client' while the page's own engine has the server's per-frame
   *  values, 'server' when not (the server then runs THIS listener's own — never the older apps' master). A
   *  change re-sends the last nr / notch with it, so the server starts or stops this listener's own stream at once. */
  nrAt: 'client' | 'server' | null = 'server';   // ★ b101 never null: the page is always its server's own build — a
  //   message with no `at` is an OLDER APP's, and moves the older apps' shared master NR (Stuart 12-03). 'server' until the
  //   audio says the page's own engine has the values.
  private lastNr: { on: boolean; strength: number; auto?: boolean } | null = null;
  private lastNotch: boolean | null = null;
  private nrAutoLast = false;
  /** The listener's NR choice as sent — the audio player's own engine follows it (AudioPlayer.setClientNr). */
  onNrSent?: (w: ClientNrWant) => void;
  /* ★★★ 12-12 NO NR ON ANY DIGITAL MODE (Stuart: "NR should not be active on any digital mode no DAB DRM FREEDV etc"). DAB,
   *  DRM, FreeDV, M17 and DV arrive as DECODED audio — finished; NR, the auto notch, the electric notch and the hiss shelf
   *  only colour it. While one plays, every one of them is sent OFF — to the server (its per-listener streams) and to this
   *  page's own engine — and the listener's own settings are KEPT (last*), so leaving the mode puts them straight back. */
  private digital = false;
  /** ★ 12-12 a digital mode is playing: NR / notch / mains are held off and not argued about (see noiseRestateFrom). */
  isDigitalAudio(): boolean { return this.digital; }
  setDigitalAudio(on: boolean) {
    if (on === this.digital) return;
    this.digital = on;
    const at = this.nrAt;
    if (this.lastNr) this._send(nrMsg(this.lastNr.on && !on, this.lastNr.strength, this.lastNr.auto, at));
    if (this.lastNotch !== null) this._send(notchMsg(this.lastNotch && !on, at));
    if (this.lastMains !== null) this._send({ type: 'mainsnotch', on: this.lastMains && !on, at: at ?? 'server' });
    this.onNrSent?.(this.nrWantNow());
  }
  nrWantNow(): ClientNrWant {
    if (this.digital) return { nr: false, strength: this.lastNr?.strength ?? 0.5, auto: this.nrAutoLast, notch: false, hiss: false, mains: false, mainsHz: this.mainsHzNow };
    return { nr: !!this.lastNr?.on, strength: this.lastNr?.strength ?? 0.5, auto: this.nrAutoLast, notch: !!this.lastNotch,
             hiss: true, mains: !!this.lastMains, mainsHz: this.mainsHzNow };   // ★★ b101 AGC NEW is the AGC — the hiss shelf always applies (the OLD / NEW row retired 12-05)
  }
  setNrAt(at: 'client' | 'server') {
    if (at === this.nrAt) return;
    this.nrAt = at;
    if (this.lastNr) this._send(nrMsg(this.lastNr.on && !this.digital, this.lastNr.strength, this.lastNr.auto, at));
    if (this.lastNotch !== null) this._send(notchMsg(this.lastNotch && !this.digital, at));
    if (this.lastMains !== null) this._send({ type: 'mainsnotch', on: this.lastMains && !this.digital, at });   // ★★★ b103
  }
  /** tau in seconds: 0 = off, 50e-6 or 75e-6. */
  setDeemph(tau: number) { this._send({ type: 'deemph', tau }); }
  setStereo(on: boolean) { this._send({ type: 'stereo', on }); }
  /** NFM audio — true = Voice (300 Hz-3 kHz), false = Raw (flat, for external decoders). */
  setNfmVoice(on: boolean) { this._send({ type: 'nfmvoice', on }); }
  /** FM weak-signal processing — high-blend + audio high-cut together. One switch because it is
   *  one treatment: A/B-ing half of it would not answer the question a DXer is asking. */
  setWeakProc(on: boolean) { this._send({ type: 'wsp', on }); }
  /** IMS — multipath suppression, TEF6686-style. NOT the same control as the noise treatment. */
  setIms(on: boolean) { this._send({ type: 'ims', on }); }
  /** CEQ — blind channel equaliser. Corrects a REFLECTION; cannot help noise and is gated so it
   *  does not try. */
  setCeq(on: boolean) { this._send({ type: 'ceq', on }); }
  /** Noise blanker — impulse noise. Not the same as NR: impulses are brief and enormous, and the
   *  cure is to remove the moments they occupy, not to filter continuously. */
  setNoiseBlanker(on: boolean) { this._send({ type: 'nb', on }); }
  /** The audio-menu NOISE BLANKER — every mode but broadcast FM. */
  setNoiseBlankerHf(on: boolean) { this._send({ type: 'nbx', on }); }
  /** ★★ b101 Binaural AM (LSB left, USB right) / Binaural I/Q (the two quadrature channels) — this listener's own; never
   *  both (binauralModes.ts). */
  setBinaural(am: boolean, iq: boolean) { this._send(binauralMsg(am, iq)); }

  // ── Coalesced view sender ──────────────────────────────────────────────────

  // ★ performance.now(), not Date.now(), for every INTERVAL in this file: a clock put back five minutes
  //   made each of these "wait" five minutes — a zoom or gain change sent late, a tune echo mistaken
  //   for somebody else's (NickB, 2026-10-12; see signalProcessor.ts monoNow).
  private _viewInFlight(): boolean {
    return performance.now() - this.lastSendAt < VIEW_SETTLE_MS;
  }

  /** Keep only the latest target; send ≤1 per VIEW_SEND_MS, trailing edge always
   *  delivered so the final position of a gesture lands. */
  private _sendView(frequency: number, binBandwidth: number) {
    this.pendingView = { frequency, binBandwidth };
    const wait = this.lastSendAt + VIEW_SEND_MS - performance.now();
    if (wait <= 0) { this._flushView(); return; }
    if (!this.sendTimer) {
      this.sendTimer = window.setTimeout(() => {
        this.sendTimer = null;
        this._flushView();
      }, wait);
    }
  }

  private _flushView() {
    const p = this.pendingView ?? {
      frequency: this.view.centerHz, binBandwidth: this.view.binBandwidth,
    };
    if (!p.frequency || !p.binBandwidth) return;
    this.pendingView = null;
    this.lastSendAt = performance.now();
    /* ★★★ V12 beta25 — SAY THE VFO CENTRE IS FREE (local_sdr_shim.cpp viewFree_). Stuart: "the RF centre is following the
     *  VFO when in free mode and kinda kills the whole free tuning mode". With `free` the server leaves the radio's centre
     *  where it is while the view moves inside the capture; it moves only when the view walks off it, or for the DC spike. */
    this._send({ type: 'zoom', frequency: p.frequency, binBandwidth: p.binBandwidth, ...(this.followVfo ? {} : { free: 1 }) });
  }
}
