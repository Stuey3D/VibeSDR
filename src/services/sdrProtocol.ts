/**
 * ★★★ THE SHARED VOCABULARY OF THE UberSDR-FAMILY PROTOCOL — TYPES AND CONSTANTS ONLY (2026-09-22).
 *
 * Stuart: "I would rather have fully separate VibeServer and UberSDR components like Kiwi and OWRX
 * and FM-DX are separate codebases inside the app." The two clients (UberSDRWsClient in
 * SdrWsClient.ts, VibeServerWsClient.ts) are now separate copies and share NO behaviour. What they
 * share is this: the words the rest of the app uses to talk about a radio — SDRMode, SDRStatus,
 * the callbacks — exactly as Kiwi, OWRX and FM-DX already share SDRBackend.
 * ✗ Nothing that DOES anything belongs in this file. A function here is a shared component again.
 */
import type { DabState } from './dabTypes';
import type { AdsbReport } from './adsbTypes';
import type { IsmReport } from './ism';
import type { AisReport } from './tracks';   // ★ V12 AIS
import type { AskState } from './dialChat';
import type { BinauralCaps } from './binauralModes';   // ★★ b101 Binaural AM / I/Q
import { AM_SYNC_PASSBAND } from './amSync.ts';   // ★ .ts: node tests import this file directly
import { freedvPassband, freedvSidebandAt, type FreeDvSideband } from './freedv.ts';   // ★ V12 FreeDV
import { M17_PASSBAND } from './m17.ts';   // ★ V12 M17
import { DVSIG_PASSBAND } from './dvsig.ts';   // ★ V12 DV ID

/** ★★ V12 hwinfo `afc` — the server's automatic frequency correction (vibe_afc.h, LocalSdrShim::afcJson). */
export interface AfcState {
  available: boolean;
  on: boolean;
  state: 'off' | 'learning' | 'checking' | 'applied' | 'suspended';
  ppm: number; inForce: number; manual: number; cap: number;
  at: number; now: number; reverts: number;
  source: string; line: string; why: string;
  pll?: string;          // ★ beta79: "PLL −45.0 Hz removed" — an RTL's tuning step taken out of the IQ (absent otherwise)
  receivedAt?: number;   // ★ this client's clock when it arrived — "N min ago" counts on from the server's `now`
}

/** The one sentence a refused-as-too-old client shows; SDRScreen matches on it to add the button. */
export const UPDATE_APP_MESSAGE = 'This server needs a newer VibeSDR. Update the app, or open the receiver in your browser for now.';

// ── Types ─────────────────────────────────────────────────────────────────────

// 'wfm' = broadcast FM (stereo); local-hardware (RTL-SDR) only — UberSDR is HF.
export type SDRMode = 'usb' | 'lsb' | 'am' | 'sam' | 'fm' | 'nfm' | 'cwu' | 'cwl' | 'wfm' | 'drm'   // ★ V12 'drm' — sdrTypes.ts
                    | 'sau' | 'sal' | 'ecssu' | 'ecssl' | 'amst' | 'dsb'   // ★ V12 synchronous AM (amSync.ts) — VibeServer only
                    | 'freedv'    // ★ V12 FreeDV digital voice (freedv.ts) — VibeServer only
                    | 'm17'       // ★ V12 M17 digital voice (m17.ts) — VibeServer only
                    | 'dvsig';    // ★ V12 DV ID (dvsig.ts) — VibeServer only

/** ★★★ VibeServer's narrowest WFM passband (total width, Hz) — mirrors RxPipeline::kWfmMinBwHz,
 *  which the server clamps to anyway. A broadcast carrier swings ±75 kHz and the narrowest real
 *  FM-DX filter is ~55 kHz; below 40 kHz the discriminator is making distortion, not audio. */
export const WFM_MIN_BW_HZ = 40_000;

/** ★★★ THE WIDEST PASSBAND (total width, Hz) VibeServer builds per mode — mirrors
 *  RxPipeline::maxBwHz, which the server clamps to anyway. Past the sliders a width's cost is not
 *  linear (USB at 500 kHz measured 55x its default; test-passband-cost.cpp), so the server refuses
 *  it; mirrored here so a bookmark, a shared link or a typed width shows what is actually running. */
export const MODE_MAX_BW_HZ: Record<SDRMode, number> = {
  usb: 12_000, lsb: 12_000, cwu: 12_000, cwl: 12_000,
  am:  48_000, sam: 48_000,
  fm:  64_000, nfm: 64_000,
  wfm: 500_000,
  drm: 10_000,   // ★ V12 DRM: fixed — the server's DRM receiver cuts its own channel; no width control in DRM
  sau: 48_000, sal: 48_000, amst: 48_000, dsb: 48_000, ecssu: 12_000, ecssl: 12_000,   // ★ V12 synchronous AM (AM_SYNC_MAX_BW)
  freedv: 12_000,   // ★ V12 FreeDV rides the SSB demodulator (paramsFor "freedv"), so SSB's ceiling
  m17: 9_000,       // ★ V12 M17: fixed — the server keeps the receiver's own 12.5 kHz channel; no width control in M17
  dvsig: 12_500,    // ★ V12 DV ID likewise
};

/** The passband VibeServer will actually run — WFM's floor (widened about its own centre) and
 *  every mode's ceiling (scaled about the carrier). Same rule as the web client's clampPassband. */
export function clampVibePassband(mode: SDRMode, low: number, high: number): [number, number] {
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

/** Server-side mode bandwidth defaults (websocket.go, verbatim). */
export const MODE_BANDWIDTHS: Record<SDRMode, [number, number]> = {
  ...AM_SYNC_PASSBAND,  // ★ V12 synchronous AM: AM-shaped ±5 kHz, ECSS one-sided (the same table the web reads)
  usb: [50, 2700],     lsb: [-2700, -50],
  am:  [-5000, 5000],  sam: [-5000, 5000],
  cwu: [-200, 200],    cwl: [-200, 200],
  fm:  [-6000, 6000],  nfm: [-5000, 5000],
  wfm: [-100000, 100000],
  drm: [-5000, 5000],   // ★ V12 DRM: the web's MODE_BANDWIDTHS (spectrum.ts) — drawn only; the server takes its own channel
  /* ★ V12 FreeDV: SSB's 2.7 kHz on the USB side. Only the default — the side follows the dial (LSB below 10 MHz) and the
   *  server's report says which it demodulates; the client draws freedvPassband(freedvSidebandAt(dial)) until the report's "sb" (VibeServerClient). */
  freedv: [50, 2700],
  m17: M17_PASSBAND,   // ★ V12 M17: its 9 kHz channel (m17.ts) — drawn only; the server keeps the receiver's 12.5 kHz
  dvsig: DVSIG_PASSBAND,   // ★ V12 DV ID: the 12.5 kHz channel the server keeps
};

/** ★ V12 the passband a mode starts with at `hz` — MODE_BANDWIDTHS, except FreeDV, whose side follows the dial as the
 *  server's does (LSB below 10 MHz), or the listener's USB / LSB override (`fdvSb`). The server's report ("sb") then wins
 *  (VibeServerClient 'freedv'). */
export function modeDefaultPassband(mode: SDRMode, hz: number, fdvSb: FreeDvSideband = 'auto'): [number, number] | undefined {
  return mode === 'freedv' ? freedvPassband(freedvSidebandAt(hz, fdvSb)) : MODE_BANDWIDTHS[mode];
}
/** ★ V12 FreeDV: the drawn passband moved to the side the server's report names — mirrored about the dial, so the width is
 *  kept; a passband straddling the dial (never FreeDV's own) becomes freedvPassband(sb). null = already on that side. */
export function freedvPassbandOnSide(lo: number, hi: number, sb: 'usb' | 'lsb'): [number, number] | null {
  if (hi > lo && (sb === 'lsb' ? hi <= 0 : lo >= 0)) return null;
  return (lo >= 0 || hi <= 0) && hi > lo ? [-hi, -lo] : freedvPassband(sb);
}

export interface SDRStatus {
  frequency: number;    // Hz
  mode: SDRMode;
  bandwidthLow: number;  // Hz, negative = below carrier
  bandwidthHigh: number; // Hz, positive = above carrier
  binCount: number;
  binBandwidth: number;  // Hz per bin
  centerHz: number;      // center of spectrum display (may be PREDICTED during a gesture)
  bwHz: number;          // total spectrum bandwidth
  /** The ACTUAL centre of the bins in THIS frame (from the frame header), never the
   *  predicted display centre. Consumers that INDEX INTO the bins (the watch crop) must use
   *  this — using the predicted centerHz points at the wrong bin and draws the signal offset
   *  from the VFO (the "signal next to the VFO" bug). The full-spectrum display can keep using
   *  centerHz for gesture continuity. */
  trueCenterHz?: number;
  /** ★★ The ACTUAL span of the bins in THIS frame (binBandwidth × bins from the server's own config), never the
   *  predicted display span. Goes with trueCenterHz: while a zoom is in flight bwHz is the PREDICTED view (the axis
   *  moves under the finger at once) but the bins are still at the server's real rung — UberSDR snaps every request
   *  to its ladder (measured 2026-10-29: 244 Hz/bin asked → 200 given, 1953 → 2000, 700 → 500). Anything that places
   *  or indexes the bins (the waterfall's rows, the watch crop, channel levels) must use this pair, or a row is drawn
   *  at a scale it does not have (the zoom-out smears, beta37). Undefined = bwHz is already the bins' own. */
  trueBwHz?: number;
  /** ★★★ WHERE THE SERVER LAST SAID THE DIAL IS — its own `config` (vfo, mode, and the room's passband when it
   *  sent one), written by the client in the SAME step that adopts it, so it always travels in the same
   *  snapshot as `frequency`. LocalAudioPlayer reads it to tell the screen ADOPTING the room's dial from a
   *  person tuning (src/services/audioTuneForward.ts — THE SHARED-DIAL CONTRACT, the Lenovo echo of
   *  2026-10-22). Hz in the same units as `frequency` (the converter maps it with the rest). */
  serverDial?: { frequency: number; mode?: string; bandwidthLow?: number; bandwidthHigh?: number };
}

/** ★ ONE FRAME OF THE ADVANCED RDS ANALYSER, exactly as VibeServer computes it.
 *  ★★ NOTHING HERE IS DERIVED ON THE CLIENT — not the constellation, not the MPX curve, not
 *  the confirmations. The analyser runs beside the decoder on the server, where the baseband
 *  actually is; every client just draws this. That is why the phone can show the same panel
 *  as the browser without a line of DSP, and why a fix to the decoder reaches all of them.
 *  ★ Every gated field appears TWICE: the plain name is CONFIRMED BY REPETITION, the `*Raw`
 *  one is what arrived this instant. The server always sends both and never picks — a viewer
 *  switching to RAW must not change what another listener on the same receiver sees. */
/** ★★ What POST /connection tells us about OUR standing with this receiver — per-IP, read fresh on
 *  every connect. Measured against WESSEX 2026-07-31; see _checkConnection for the traps.
 *   idleSecs        seconds of inactivity before the server drops us. **0 = NO LIMIT** (valid).
 *   maxSessionSecs  hard session cap (WESSEX: 14400 = 4 h). 0 = none advertised.
 *   dailyUsedSecs / dailyLeftSecs   per-IP daily quota. **−1 = unlimited.** */
export interface IdlePolicy {
  idleSecs: number;
  maxSessionSecs: number;
  dailyUsedSecs: number;
  dailyLeftSecs: number;
}

export interface RdsExt {
  pty: number; tp: number; ta: number; ms: number; di: number;
  ptyRaw: number; tpRaw: number; taRaw: number; msRaw: number; diRaw: number;
  ct: number;            // minutes since midnight UTC, -1 = none
  ctoff: number;         // local offset in HALF-hours (India is +11)
  gtot: number;          // total groups decoded — 0 means no block sync at all
  afseen: number;
  rtpTitle: string; rtpArtist: string; longPs: string; ptyn: string;
  lang: number; pinDay: number; pinHour: number; pinMin: number;
  phase: number;         // RDS-to-pilot phase, degrees, folded to [0,90]
  /** ★ The same angle SIGNED, (−90, +90] — RDS relative to 3 × pilot, + = RDS leads (2026-10-10). Absent from older
   *  servers; shown instead of `phase` when present. The verdict (in phase / quadrature) still uses `phase`. */
  phaseSigned?: number;
  /** ★ LEFT / RIGHT peak deviation, kHz — what each channel alone puts on the carrier (2026-10-10). Absent when not
   *  measured or from an older server — see src/services/lrMeter.ts. */
  lDev?: number; rDev?: number;
  phaseDrift: number; phaseCoh: number;
  pilotDev: number; rdsDev: number;   // kHz; rdsDev < 0 = not measurable (rdsDev is AVERAGED)
  /** ★★ MEASURED PEAK RDS deviation, no assumed crest factor — see RdsExt::rdsDevPeakKHz.
   *  `rdsDev` uses a fixed 1.520 crest where Hans's Pira implies 1.770, so it reads ~16 % low;
   *  this is the figure an analyser would agree with. 0 = not measured, so draw a dash. */
  rdsDevPeak: number;
  /** ★ UNCORRECTED `rdsDev` — guard-band subtraction skipped. A calibration control, not a
   *  reading; see RdsDemod::rdsDeviationRawKHz(). 0 on a server older than 5.6.56. */
  rdsDevRaw: number;
  /** ★ Stereo PLL locked. NOT the constellation's lock, which is RDS — see AdvRdsPanel. */
  pilotLock: boolean;
  ber: number;           // block error rate %, -1 = unknown
  grp: number[];         // per-group-type counts, 32 entries (0A,0B,1A...)
  af: number[];          // alternative frequencies, kHz
  eon: { pi: string; ps: string; af: number; ta: number }[];
  oda: { aid: string; grp: number }[];
  xy: number[];          // constellation, interleaved i/q, x100, clipped +/-127
  mpx: number[];         // MPX spectrum, dB, integers in [-128, 0]
  /** The composite eye: eyeW*eyeH intensities, row 0 = top (+peak), one character per cell from
   *  a fixed 64-character alphabet (EYE_ALPHABET in AdvRdsPanel, kEyeAlphabet on the server —
   *  they must match). eyeDev is the kHz deviation full scale represents; the plot autoscales. */
  /** One grid per component — [0] pilot 19 kHz, [1] stereo L-R 38 kHz, [2] RDS 57 kHz,
   *  run-length encoded (see the encoder in local_sdr_shim.cpp). Drawn additively they
   *  reproduce the composite picture with the colour saying what makes each part of it. */
  eyeP: string;
  eyeS: string;
  eyeR: string;
  /** The eye's own per-band deviation estimate, kHz [pilot, stereo, rds] — only the stereo
   *  figure is quoted (pilot and RDS have coherent measurements of their own). */
  eyeAmp: number[];
  eyeW: number;
  eyeH: number;
  eyeDev: number;
  /** Total peak deviation of the whole composite including audio, kHz; 75 is the limit.
   *  ★★★ THREE STATISTICS OF ONE MEASUREMENT, as PIRA's P75 family shows MAX/AVE/MIN. We used to
   *  publish only the 1.5 s average and call it "deviation", which is why Onfliner reported the
   *  meter reading low on jazz/classical/speech (2026-09-25, [[BRIEF-deviation-meter]]): on
   *  processed programme average ≈ peak so it looked right, but at a 10-20 dB crest factor a
   *  75 kHz peak read about 38. Both testers were telling the truth.
   *   • mpxDev  — the TRUE PEAK: instant attack, 0.9 s decay. Fast-moving; drives the BAR FILL,
   *               where movement is information.
   *   • mpxAvg  — the 1.5 s average mpxDev used to carry. Steady context figure. 0 = an older
   *               server that does not send it, and then no avg is quoted at all.
   *   • mpxHold — instant attack, 6 s decay: the excursion memory (PIRA's MAX). This is what the
   *               DIGITS and the verdict read, because a number that yo-yos cannot be read
   *               (Stuart: "it looks like a stopwatch, how do you read that?"), and because the
   *               question a modulation monitor answers is "did it go over". */
  mpxDev: number;
  mpxAvg: number;
  mpxHold: number;
  /** What the deviation bar removed as noise, kHz rms in its measurement band (0 = not measured). */
  mpxNoise: number;
  /** ★★ MPX POWER, ITU-R BS.412 — dB against a ±19 kHz sine, the mean over a rolling 60 s (MPXtool's
   *  "Power"). `mpxPowS` = the seconds that mean covers; absent/0 = none yet (fresh tune) or an older
   *  server. Optional so a client that does not parse it still type-checks. */
  mpxPow?: number;
  mpxPowS?: number;
  // ── The weak-signal readings (VibeServer 3.1) ──────────────────────────────────────────────
  /** Pilot against the transmitted-silence gap at 15-19 kHz, dB. NOT a calibrated SNR — the
   *  measuring filter's own leakage caps it near 34 — but the figure that drives NR, and directly
   *  comparable between stations on one receiver. */
  mpxSnr: number;
  /** Whether there is a usable pilot at all. Both mpxSnr and multipath are ratios against it, so
   *  without one they are arithmetic rather than measurement. */
  snrOk: boolean;
  /** Envelope-AM depth with the measured noise contribution removed: what is left is a REFLECTION.
   *  An FM carrier leaves the transmitter at constant amplitude, so this is damage done by the
   *  path — and it is NOT the same fault as weakness. */
  multipath: number;
  multipathOk: boolean;  // false = too noisy to tell a reflection from the noise
  /** ★★ What the IMS (multipath suppressor) is DOING about it, in Hz of L−R blend. The server has
   *  always sent these two and only the browser read them, so the app's Multipath row measured
   *  the damage and stayed silent on the cure. WRITTEN AND NEVER READ, again. */
  imsBlend?: number;     // Hz it has rolled L−R down to; 0 = not blending
  imsWhy?: number;       // 1 running, 2 CEQ has it, 3 nothing to suppress, 4 NR already blending, 5 not measurable
  hiCutLmr: number;      // where high-blend has rolled the stereo difference off, Hz
  hiCutAud: number;      // where the audio high-cut is sitting, Hz
  nbRate: number;        // fraction of samples the noise blanker is excising
  ceqOn: boolean;        // the equaliser is engaged
  ceqAfter: number;      // multipath depth AFTER it — against `multipath`, which is what arrived
  ceqWhy: number;        // 0 running, 1 off, 2 signal too weak, 3 nothing to correct
  ifGain: number;        // dB the OTHER IF option would gain; the sign flips once narrowed
  ifCand: number;        // the candidate IF width being evaluated, Hz
  ifBw: number;          // the IF width in use now, Hz (0 = wide open)
  /** Every AF glimpsed as [kHz, confirmed]. On a noisy station the unconfirmed ones are usually
   *  phantoms manufactured by block errors, and only the list shows WHICH they are. */
  afAll: [number, number][];
}

/** ★ WHAT THE CONNECTED RADIO ACTUALLY HAS, straight from the server (hwinfo.radio).
 *  ★★ THE CLIENT MUST NOT GUESS. An Airspy HF+ has no tuner gain table, no LNA STATE ladder
 *  and no IF gain reduction — it has an AGC, an 8-step attenuator and a preamp. Drawing a
 *  dongle's gain slider for it is not a cosmetic error: the control does nothing useful and
 *  the ones that would work are absent. Show only what the driver reports. */
export interface RadioCaps {
  driver: 'rtl' | 'sdrplay' | 'airspyhf' | 'icom' | string;
  model: string;
  /** ★ An rtl_tcp stream whose server reported NO gains — relayed IQ (a VibeServer's raw-IQ output,
   *  an UberSDR), not a dongle. There is no tuner at the far end: no gain, no VibeAGC, no dongle
   *  settings. The engine refuses them; the panel does not offer them. */
  noHwGain?: boolean;
  // ── Airspy R2 / Mini (driver === 'airspy') ──
  /** 22 preset positions on either curve; each stage is 0-15. */
  gainPresets?: number;
  stageMax?: number;
  curve?: 'linearity' | 'sensitivity' | string;
  lnaAgc?: boolean;
  mixerAgc?: boolean;
  /** ★ The Airspy's mixer stage. Its LNA and VGA reuse `lna`/`vga` below — the HackRF declares
   *  those already and they mean the same kind of thing (a stage value the radio reports). */
  mixer?: number;
  packing?: boolean;
  hasPacking?: boolean;
  /** ★ 24-1800 MHz with no direct-sampling branch: the control must not be offered. */
  noDirectSampling?: boolean;
  /** ★★★ THE OWNER'S RULE ON THE BAND BEING LISTENED TO (vibe_airspy_limit.h, 2026-09-28): the
   *  band's curve and its top position (LIMIT) or its fixed one (LOCK). null = no rule here and
   *  every control as normal; absent = an older server. The server refuses everything else in a
   *  limited band — this is so the panel does not offer it. */
  aspLimit?: { curve: 'linearity' | 'sensitivity' | string; max: number; locked: boolean } | null;
  // ── Airspy HF+ ──
  attSteps?: number;        // 9 => 0..8
  attStepDb?: number;       // 6 dB per step
  hfLna?: boolean;          // +6 dB preamp
  hfAgc?: boolean;
  agcThreshold?: boolean;   // low/high
  calPpb?: boolean;
  /** ★ Tunable windows, Hz. The HF+ has a REAL HOLE at 31–60 MHz — not a weak spot, absent.
   *  A client that does not know cannot stop someone parking on a dead frequency. */
  ranges?: [number, number][];
  rates?: number[];
  // ── SDRplay RSP ──
  // ── HackRF One ──
  /** ★★★ THE STAGES AS THE RADIO ACTUALLY HAS THEM, not as this client last set them. A HackRF is
   *  shared like every other radio here: another listener may have raised the gain, and a
   *  reconnect finds whatever the previous session left. Mirroring only our own writes would show
   *  0 dB on a radio sitting at 24 — the same class of lie as claiming maximum gain under a cap.
   *  ★ It matters MORE on this radio than any other, because it opens every stage at ZERO by
   *  design: 0 is both the safe default and a real value, so "0" is exactly what a stale mirror
   *  looks like and there is nothing to tell them apart. */
  amp?: number; lna?: number; vga?: number; biast?: number;
  /** ★ HackRF stage ranges, dB, as the server publishes them (absent from an older server). */
  lnaMax?: number; lnaStep?: number; vgaMax?: number; vgaStep?: number;
  hrfAmp?: boolean; hrfLna?: boolean; hrfVga?: boolean; hrfBiasT?: boolean;
  /** ★ The radio has an automatic gain of its OWN in hardware (HackRF: false). On a USRP B2xx: the AD9361's AGC. */
  hwAgc?: boolean;
  // ── ★ V12: Ettus USRP B2xx (driver === 'usrp', EXPERIMENTAL — docs/v12/USRP.md) ──
  /* One gain (the generic `gains` list in hwinfo, read from the radio), its own AGC (`hwAgc` + `agcOn`), and its RX
   * sockets as `antennas` (EMPTY on a radio with one choice). Everything here is read from the radio by the server;
   * the client holds no USRP constants. `usb` is the link the radio reports (2 or 3; 0 unknown). */
  /** ★ 12-19 a USRP's AUTO is VibeAGC (our loop), not the AD9361's own. Absent = an older server: the chip's. */
  vibeAgc?: boolean;
  agcOn?: boolean; usb?: number; serial?: string; experimental?: boolean; noTunerBw?: boolean; hasBiasT?: boolean;
  /* ★ V12 the USRP's OWNER options (set in the server's Setup page, never by a listener): each present only where the
   *  radio reported it. The app shows the reference read-only; the rest is the Setup page's. */
  clockSources?: string[]; timeSources?: string[]; clock?: string; time?: string; refLocked?: boolean;
  gpsdo?: boolean; gpsLocked?: boolean; dcOffset?: boolean; dcOffsetOn?: boolean; iqBalance?: boolean; iqBalanceOn?: boolean;
  rxBwRange?: number[]; rxBwChoices?: number[]; rxBwAuto?: boolean; rxBwHz?: number; optionsNote?: string;
  // ── SDRplay RSP ──
  lnaStates?: number;
  ifGrMin?: number; ifGrMax?: number;
  agcSetPoint?: boolean;
  rfNotch?: boolean; dabNotch?: boolean; biasT?: boolean;
  /* ★★★ THE RSP SWEEP, 2026-09-24 (GitHub #29). CAPABILITY AND STATE TRAVEL TOGETHER, every time:
   *  publishing "this radio has three aerials" without "it is on B" is the bias-T fault this file
   *  already carries a note about — a control whose state cannot be read is not a control.
   *  ★ `antennas` is the radio's OWN list of port names, and the UI draws from it and nothing
   *    else — so a single-socket RSP1 publishes an empty list and no selector appears at all. */
  antennas?: string[]; antenna?: string; antennaLocked?: boolean;
  /** ★ V12 the owner's names for these ports, keyed by port — read with utils/antennaPortNames.ts portLabel. */
  antennaNames?: Record<string, string>;
  /** ★ b101 what each port covers + preference + auto (vibe_antenna_ports.h) — read with utils/antennaPortNames.ts coverageFrom. */
  antennaPorts?: unknown;
  /** ★ b101 "switchable" | "band-fixed" | "single" and, band-fixed, the inputs the hardware picks by frequency. */
  antennaMode?: string;
  bandInputs?: unknown;
  /** ★ When the aerials come from an external switch (2026-10-09): broker connected, read-back state, last error. */
  antennaSwitch?: { connected: boolean; state: 'ok' | 'unknown' | 'several'; error?: string };
  hdr?: boolean;     hdrOn?: boolean;        // RSPdx: high dynamic range below 2 MHz
  amNotch?: boolean; amNotchOn?: boolean;    // RSPduo: AM broadcast notch on the Hi-Z port
  extRef?: boolean;  extRefOn?: boolean;     // RSP2 / Duo: 24 MHz reference output
  /** ★ VibeAGC (SDRplay): the owner's choice (0 auto · 1 VibeAGC · 2 the SDRplay's own) and what AUTO resolves to with
   *  this server's driver — the radio menu's AGC row (2026-10-30). Absent from an older server: no row is drawn. */
  vagcMode?: number; vagcAuto?: boolean;
  /** ★ Bias-T state, beside the `biasT` capability (RSP: from the radio's own setting since 2026-10-22). */
  biasTOn?: boolean;
  // ── ★★★ ICOM TRANSCEIVER (driver === 'icom', RECEIVE ONLY — docs/ICOM-SUPPORT-PLAN.md) ──
  /* Not an IQ radio: a 475-point scope, the radio's own audio and CI-V. The full typed shape is IcomRadio in
   * icomRadio.ts — parse with parseIcomRadio(caps) rather than reading these loose; they are listed here so
   * the wire contract is visible where every other radio's is. `ranges` above is shared.
   * ★ The generic hwinfo fields outside `radio` (gains, agc, ds*, biasT, adcPeak …) MEAN NOTHING on an Icom.
   * ★★ Branch on driver 'icom' BEFORE any default ("else means dongle"), and hide every IQ control
   *    (ICOM_HIDDEN_CONTROLS) — never leave one visible and inert (AGENTS.md). */
  civ?: string; link?: string; transport?: string; linesHeldLow?: boolean; baud?: number;
  noIq?: boolean; sharedOnly?: boolean; canTransmit?: boolean;
  modes?: string[]; modeNow?: string; filters?: number[]; filNow?: number;
  filterWidths?: Record<string, number[]>;
  /** ⚠ on an Icom `att` is the dB LIST ([0,20]) and `agc` the speed list — not the HF+'s meanings. */
  att?: number[]; attNow?: number; preamp?: number[]; preampNow?: number; agc?: string[]; agcNow?: string;
  rfGain?: number[]; rfGainNow?: number;
  nb?: boolean; nbNow?: boolean; nr?: boolean; nrNow?: boolean; anf?: boolean; anfNow?: boolean;
  scope?: { points: number; spans: number[]; span: number; modes: string[]; mode: string; speeds: string[]; fps: number };
  tx?: boolean; linkUp?: boolean; ownerLock?: boolean; rfOpen?: boolean;
  audio?: string; audioProblem?: string;
  preflight?: { passed: boolean; verified: boolean; summary: string;
                items: { name: string; value: string; ok: boolean; gate: boolean; where: string }[] };
  refusedFrames?: number;
}

export type { DabState } from './dabTypes';

/** ★ Raw IQ out, as the server reports it. `public` = through the tunnel: a pairing code for
 *  the VibeIQ bridge instead of a LAN address. */
export interface IqOutState {
  on: boolean; rate?: number; host?: string; port?: number; code?: string; token?: string; public?: boolean; why?: string;
}

export interface SDRCallbacks {
  onSpectrum:   (bins: Float32Array, status: SDRStatus) => void;
  onStatus:     (status: SDRStatus) => void;
  onError:      (msg: string) => void;
  onConnect:    () => void;
  onDisconnect: () => void;
  /** Link quality: 0=down, 1=poor(red), 2=fluctuating(yellow), 3=good(green).
   *  Derived from frame inter-arrival jitter, stalls, ping RTT, reconnects. */
  onLink?:      (q: 0 | 1 | 2 | 3) => void;
  /** Adaptive link state: how far the controller has throttled (1 = full) and whether it is still
   *  working the link out. Lets the UI show a throttled-but-fine link honestly instead of red. */
  onLinkRate?:  (adaptiveRung: number, settling: boolean, fps: number, kbps: number) => void;
  /** True from the moment a recovery starts (socket torn down) until the first
   *  frame arrives on the fresh one. The watch cannot infer this — from the wrist
   *  a recovery-in-progress and a dead phone look identical — so the phone, which
   *  knows, says so. Drives the watch's "reconnecting" pill instead of a black
   *  overlay thrown over a recovery that is working. */
  onReconnecting?: (busy: boolean) => void;
  onDbg?:       (msg: string) => void;
  /** ★★★ THE SHARED DIAL, and the canned chat that goes with it. On an unlocked receiver with
   *  room for several listeners the server enforces NOTHING about who tunes — Stuart, 2026-08-20:
   *  "the dial must be like FM-DX where anybody can tune it, otherwise I would need to be on the
   *  server 24/7 to allow access to it." So the chat is not decoration beside the mechanism; it
   *  IS the mechanism by which two strangers sort the dial out between themselves.
   *  ★ `mode` is 'exclusive' on an ordinary receiver, and nothing chat-shaped should be shown. */
  onDial?:      (d: { mode: string; tuner: number; mine: boolean; you: number;
                      listeners: number; away?: number; decoding: boolean } & AskState) => void;
  /** ★★ ASK BEFORE TUNING: something tried to tune while the server says this listener may not — the screen
   *  flashes the chat key and the shared-tuner banner (docs/TUNING-ETIQUETTE.md). Nothing was sent. */
  onTuneLocked?: () => void;
  /** Spectator mode said no — the owner tunes this one. An explanation, not an error. */
  onDialRefused?: () => void;
  /** ★★★ THE CLIENT IS PUTTING THE DIAL BACK WHERE THIS PERSON LEFT IT — a deliberate restore of
   *  their own last tune, not the screen settling. It exists because the audio socket SEALS itself
   *  on a dial that might be shared, and that seal cannot tell a restore from the socket merely
   *  restating its opening position: both carry the same numbers. So the restore was dropped, the
   *  readout showed the remembered frequency and the radio stayed where it was opened — cured only
   *  by nudging the dial, which is the one thing that differs from `startTune`.
   *  ★ Measured on the XCover, 2026-09-24: `zoom -> 909000` twice and no tune at all, with the
   *    dongle still on the 100 MHz it was opened at (Stuart's video; Onfliner's "sound at 100.0").
   *  ★ The screen answers it by counting it as a user tune, which is what it is: a person asked
   *    for this frequency, just not in this session. */
  onRestoredTune?: (hz: number, mode?: string) => void;
  /** ★★ 12-12 THE SERVER'S OWN WORD on whether this radio is one dial everybody hears — `config.shared`, said on the
   *  first config and on every change. The screen guessed it before connecting (listenerPlace.sharedBeforeConnect);
   *  this corrects the guess, so a listener's NR / notch / NB are re-stated wherever they are the listener's. */
  onSharedDial?: (shared: boolean) => void;
  /** ★ Somebody ELSE moved the shared dial, with the frequency they moved it to. Distinct from
   *  onStatus, which cannot say WHO caused the change — and "why did it move" needs an answer on
   *  screen or the receiver looks broken. */
  onDialMoved?: (hz: number, mode?: string) => void;
  /** Somebody said one of the canned phrases. IDS TRAVEL, NOT TEXT: `from` is an ordinal ("User
   *  3"), and an id this build cannot draw must be DROPPED rather than shown raw. */
  onSaid?:      (from: number, id: string, msg?: Record<string, unknown>) => void;
  /** ★★★ THE SESSION IS NOW REGISTERED WITH THE SERVER (POST /connection returned allowed).
   *  UberSDR drops an audio WebSocket whose session it has never seen — it completes the
   *  handshake and closes in the same breath, which the phone reports as an abort and the user
   *  hears as silence on a perfect waterfall. The native audio engine opens its OWN socket from a
   *  separate component, so nothing made it wait for this; over a LAN it always lost the race and
   *  over a slow tunnel it usually won (issue #20). Fire it, and let the audio start here. */
  onSessionRegistered?: () => void;
  /** VibeServer: the serving device's supported tuner gains (tenths of dB), so a
   *  remote client can populate its gain slider (it can't query the HW natively). */
  /** The broadcast-FM treatments as the RADIO reports them — sticky and shared, so this is the
   *  only authority on what they are actually set to. */
  /** ★★ `autobw` is OPTIONAL and forwarded as undefined when the server did not state it — "no
   *  opinion" is not "off". The web client learned that the hard way: `!!msg.autobw` turned a
   *  missing field into a false one and pinned its AUTO BW button off for ever. */
  onFmDsp?:     (s: { /** ★★★ 12-12 undefined = the server did not say (listenerDsp WspOffSwitch) */ wsp?: boolean; ims: boolean; ceq: boolean; nb: boolean;
                      autobw?: boolean; nbx?: boolean;
                      /** ★★ V12 the modes this server's AUTO (bandwidth) can act on, for THIS listener (bwAuto.ts).
                       *  [] from an older server — no AUTO key is drawn. */
                      autoBwModes?: string[];
                      /** ★★★ b103 AUTO BANDWIDTH STYLE for THIS listener: 0 DEFAULT · 1 CLEANER · 2 FIDELITY (hwinfo autobwStyle).
                       *  undefined = this server (or this listener's pipeline) has no such choice — no row is drawn. */
                      autobwStyle?: number;
                      /** ★ NFM Voice (true) vs Raw; undefined from a server without the filter. */
                      nfmVoice?: boolean;
                      /** ★★ b101 THIS listener's WHISTLE NOTCH (the AM family's AUTO NOTCH); undefined from a server without it. */
                      hetNotch?: boolean;
                      /** ★★ b101 THIS listener's ELECTRIC NOTCH (mains hum / buzz) and the grid it runs on — their pick, else the
                       *  server's region (mainsHzPicked); undefined from a server without it (no row is drawn). */
                      mainsNotch?: boolean; mainsHz?: 50 | 60; mainsHzPicked?: boolean;
                      /** ★★ b102 present only on a SHARED DIAL without this listener's own pipeline: the owner's shared-dial
                       *  extras (true = the channel blanker is this listener's — the NB twin). noiseRestate.ts listenerOwns */
                      sharedExtras?: boolean }) => void;
  /** ★★ b101 BINAURAL AM / I/Q — hwinfo's `binaural` (services/binauralModes.ts), THIS listener's. Called only when the
   *  server sends the key: one that never does (older VibeServer, any other backend) draws neither row. */
  onBinauralCaps?: (caps: BinauralCaps) => void;
  /** ★★ V12 EXPORT FOR ANALYSIS — the server's word on the clean minute ({type:'cleanrec', on, why | error, codec, nb, tap}). */
  onCleanRec?: (m: Record<string, unknown>) => void;
  /** ★★★ b101 THIS listener's NR (VFO A) and auto notch as the SERVER runs them — hwinfo `nr` / `nrStrength` / `nrAuto` /
   *  `notch` (the web's onDspState). `nrAuto` undefined = a server without Adaptive NR (no button is drawn). */
  onNrState?: (s: { nr: boolean; nrStrength?: number; nrAuto?: boolean; notch?: boolean }) => void;
  /** ★★★ FM de-emphasis (SECONDS: 0, 50e-6, 75e-6) and stereo as the SERVER is running them. Each is
   *  undefined when the server did not state it — an older server, where the control keeps its default. */
  onHwAudio?:   (s: { deemph?: number; stereo?: boolean }) => void;
  /** ★★★ DAB, and it is a VIBESERVER-ONLY callback. `s` is the whole measured state of the
   *  multiplex (see DabState — every field is MEASURED, nothing inferred); null means DAB has
   *  ended, and `err` carries the server's refusal when it could not start. */
  onDab?:       (s: DabState | null, err?: string) => void;
  /** ★★ V12 DAB BAND SCAN, VIBESERVER-ONLY: the scan's state as the server publishes it (`dab_scan`, parsed by
   *  dabBandScan.ts), and hwinfo `dabScan` — may THIS listener scan (a single-user radio, or the admin)? */
  onDabScan?:   (s: import('./dabBandScan').DabScanState) => void;
  /** ★★ V12: the owner's FM scan (`fm_scan`) — its lock locks this listener out while it runs. */
  onFmScan?:    (s: import('./dabBandScan').FmScanState) => void;
  onDabScanOk?: (ok: boolean) => void;
  /** ★★★ b101 the RTL DAB AGC's readout ({"type":"dabagc"} every 2 s, only where it runs — src/utils/dabAgc.ts). */
  onDabAgc?: (r: import('../utils/dabAgc').DabAgcReadout) => void;
  /** ★★ b101 the RX888's live AGC figures (rx888stat once a second; hwinfo radio.rx888 too) — utils/rx888Status.ts. */
  onRx888Stat?: (rx: Record<string, unknown>) => void;
  /** ★★★ V12 THE DX LOG, VIBESERVER-ONLY: hwinfo `dxLog` — does this server keep a DX log THIS listener may see? */
  onDxLogOk?: (ok: boolean) => void;
  /** ★★★ b104 the PAGE key's choices from hwinfo (`paging` + `pagingModes`), [] = no key for this listener (no hint either). */
  onPagingModes?: (modes: unknown) => void;
  /** ★★★ b101 hwinfo `ownerOnly`: the controls on this radio the server refuses unless signed in as admin
   *  (src/utils/ownerOnly.ts). null = the server did not say (an older one) — the panel keeps its old rules. */
  onOwnerOnly?: (keys: string[] | null) => void;
  /** ★ V12 ADS-B, VIBESERVER-ONLY like onDab: a report about once a second while the receiver is in
   *  the mode (its arrival MEANS it is on — open the box); null = it ended; `err` = the refusal. */
  onAdsb?:      (r: AdsbReport | null, err?: string) => void;
  /** ★ V12 ISM, VIBESERVER-ONLY: a report about once a second while the receiver is in ISM (its arrival MEANS ISM is on,
   *  on the band it names); null = it ended (`ism_off`); `err` = the refusal (`ism_error`). */
  onIsm?:       (r: IsmReport | null, err?: string) => void;
  /** ★★ b98-2 the server LANDED this listener on a map mode (utils/landedMap.ts) — the raw message, checked there */
  onLanded?:    (msg: unknown) => void;
  /** ★ V12 NDB, VIBESERVER-ONLY: a report about once a second while the receiver is in NDB (its arrival MEANS NDB is on);
   *  null = it ended (`ndb_off`); `err` = the refusal (`ndb_error`). Find NDB and the stats answer the asker only. */
  onNdb?:       (r: import('./ndb').NdbReport | null, err?: string) => void;
  onNdbFound?:  (f: ReturnType<typeof import('./ndb').parseNdbFound>) => void;
  onNdbStats?:  (s: import('./ndb').NdbStats) => void;
  /** ★ V12 DRM, VIBESERVER-ONLY: this listener's DRM receiver's report (about once per 1.2 s super frame) while their mode
   *  is DRM (vibe_drm_listener.h; src/services/drm.ts checks it). */
  onDrm?:       (s: import('./drm').DrmState) => void;
  /** ★★ V12 the DRM constellation ({"type":"drm_iq"}), only while the Signal pane asked for it (drmScopes). */
  onDrmIq?:     (q: import('./drm').DrmIq) => void;
  /** ★ V12 FreeDV, VIBESERVER-ONLY: the listener's (or the room's) FreeDV receiver's report, sent when it changes while
   *  the mode is FreeDV (vibe_freedv.h; parsed by freedv.ts parseFreeDv). The screen drops one after leaving the mode. */
  onFreeDv?:    (s: import('./freedv').FreeDvState) => void;
  /** ★ V12 M17, VIBESERVER-ONLY: the listener's (or the room's) M17 receiver's report, sent when it changes while the mode
   *  is M17 (vibe_m17.h; parsed by m17.ts parseM17). The screen drops one after leaving the mode. */
  onM17?:       (s: import('./m17').M17State) => void;
  /** ★ V12 DV ID, VIBESERVER-ONLY: the receiver's report (vibe_dvsig.h; parsed by dvsig.ts parseDvsig) — the copy this
   *  socket may have (identities only on an amateur band, or to the opted-in owner). */
  onDvsig?:     (s: import('./dvsig').DvState) => void;
  /** ★ V12 CTCSS / DCS TONE ID, VIBESERVER-ONLY: the NFM channel's sub-audible tone or DCS code as the server reads it
   *  ("CTCSS 88.5 Hz", "DCS 023N (= 047I)"), sent when it changes; '' = none locked. Shown as the VTS line's quiet
   *  suffix (SDRScreen toneLabel). */
  onToneId?:    (label: string) => void;
  /** ★ V12 synchronous AM, VIBESERVER-ONLY: carrier lock + offset, the AUTO BW edges applied, AM stereo's pilot (amSync.ts). */
  onAmSync?:    (s: import('./amSync').AmSyncState) => void;
  /** ★★ V12 VIBESERVER-ONLY: what AUTO has done to this listener's passband (bwAuto.ts) — on a change, ~once a second. */
  onBwAuto?:    (s: import('./bwAuto').BwAutoState) => void;
  /** ★ V12 AIS, VIBESERVER-ONLY: a report about once a second while the receiver is in AIS (its arrival MEANS AIS is on);
   *  null = it ended (`ais_off`); `err` = the refusal (`ais_error`). */
  onAis?:       (r: AisReport | null, err?: string) => void;
  /** ★ V12 AIRCRAFT DATALINK (ACARS / VDL2), VIBESERVER-ONLY: a report about once a second while the receiver is in the
   *  mode (its arrival MEANS it is on); null = it ended (`avdata_off`); `err` = the refusal (`avdata_error`). */
  onAvdata?:    (r: import('./aviation').AvReport | null, err?: string) => void;
  /** ★ V12 RADIOSONDES (RS41), VIBESERVER-ONLY: a report about once a second while the receiver is in the SONDES mode;
   *  null = it ended (`sondes_off`); `err` = the refusal (`sondes_error`). */
  onSondes?:    (r: import('./sondes').SondeReport | null, err?: string) => void;
  /** ★ V12 the VOR / ILS map: a report (on), null (vormap_off), or null with why (refused). */
  onVormap?:    (r: import('./vorMap').VorMapReport | null, err?: string) => void;
  /** ★★ V12 SATELLITES, VIBESERVER-ONLY (docs/v12/SATELLITE-ENGINE.md): the picker's list, a Doppler lock's readout
   *  (twice a second while locked; OFF with `why` at the end or on a refusal), one pass's sky track. */
  onSatList?:   (l: import('./satellites').SatList) => void;
  onSat?:       (r: import('./satellites').SatReadout) => void;
  onSatTrack?:  (t: import('./satellites').SatTrack) => void;
  /** ★★★ SATELLITE MODE: the server's answer to a pick (it tuned, locked and attached `decoder`). */
  onSatPicked?: (p: import('./satellites').SatPicked) => void;
  /** ★★ b101 VibeServer Simple: the answer to this listener's position (placed / cleared / refused + the new capability) */
  onSatPlace?: (r: import('./satPlace').SatPlaceReply) => void;
  /** ★★★ SHARED DECODERS (2026-11-24): what the room's decoder host runs on a shared dial — on change and on arrival. */
  onDecShared?: (l: import('./sharedDecoders').SharedDecoder[]) => void;
  /** ★★★ beta92 OPEN IN VFO B: the server's answer (on), a refusal, or B leaving the satellite (on false) */
  onSatVfoB?: (b: import('./satellites').SatVfoB) => void;
  /** ★★ V12, VIBESERVER-ONLY: the answer to modeResume (wholeModeResume.ts) — may this listener have the whole-radio mode
   *  the server left while they were away back? `why` = the refusal, in words. */
  onModeResume?: (kind: 'adsb' | 'ndb' | 'ism' | 'ais', ok: boolean, why?: string) => void;
  /** ★ V12 AIS: one ship's track, asked for by aisTrail (the map's card) — [lat, lon] oldest first. */
  onAisTrail?:  (mmsi: number, pts: [number, number][]) => void;
  /** ★ Raw IQ out: the server's answer to iqOut() — where the stream is, or why not. */
  onIqOut?:     (m: IqOutState) => void;
  /** ★★ V12 VFO A/B, VIBESERVER-ONLY: hwinfo's `watch` — how many VFO Bs this server offers (0 = none: no toggle). */
  onWatchOffered?: (n: number) => void;
  /** ★★ V12 VFO A/B: the A/B state changed — on/off, which VFO is tuned, the other VFO, the server's watch state. */
  onWatch?:     (info: import('./vfoAB').VfoABInfo) => void;
  onHwGains?:   (gains: number[]) => void;
  /** ★★★ WHERE THE GAIN ACTUALLY IS on the serving radio, in its own units; -1 = auto/AGC. The
   *  slider FOLLOWS this. A client cannot query a remote dongle, so before the server sent it the
   *  app showed its own idea of the gain and, on connecting, pushed it — overriding the owner's
   *  resting gain and re-gaining a shared receiver under everyone already listening. */
  onHwGainNow?: (tenthDb: number) => void;
  /** ★ Direct sampling as the RADIO has it: the owner's AUTO switch and crossover, and what is live
   *  now (0 off / 2 Q-branch). Without it the control could only offer Off/On and disagreed with a
   *  radio set to Auto (2026-09-22). */
  onHwDirectSampling?: (autoDs: boolean, belowHz: number, live: number) => void;
  /** ★★★ WHERE THE RATE ACTUALLY IS on the serving radio, in Hz — `gainNow` one field over, and
   *  the same lesson. A client cannot query a remote dongle, so with nothing to adopt the picker
   *  could only show what this phone happened to remember, and a client that shows a rate the
   *  radio is not using is worse than one with no picker at all: nothing tells you to look.
   *  ★★ ADOPTED, NEVER PUSHED BACK. Arriving at somebody's receiver is not a reason to change it,
   *     and on a shared one it re-spans the radio under everybody already listening. Stuart,
   *     2026-09-10: "the app should obey the server on initial connection not force itself upon
   *     the server and change settings blindly." */
  onHwRateNow?: (hz: number) => void;
  /**
   * ★★★ VIBEAGC, AND WHICH WAY IT JUST MOVED. The server runs its own gain loop for RTL-SDR and
   *     announces every move (`hwinfo.agc` for the state, a separate `ovl` message for the event).
   *     Neither reached this client at all, so on the phone an automatic gain was invisible: the
   *     radio changed under the listener with nothing on screen to say why.
   *  ★ `dir` is +1 when the gain went UP and −1 when it came down, so the readout can say which
   *    rather than only where it landed.
   */
  onHwAgc?: (on: boolean) => void;
  onOverload?: (o: { gainTenthDb: number; dir: number; agc: boolean }) => void;
  /** VibeServer: the sample rates (spectrum spans) THIS server offers, so the
   *  client's rate picker aligns with the server rather than a generic list. */
  onHwRates?:   (rates: number[]) => void;
  /** >0 = the serving host PINNED the capture rate; the client hides its picker. */
  onHwLockedRate?: (rate: number) => void;
  /** ★ The owner has FORCED the AGC on: a listener may not set a gain at all. The web client has
   *  always read this; the app never did, which is why its panel offered a gain the server refuses. */
  onHwAgcLocked?: (locked: boolean) => void;
  /** ★★ V12 DAB ONLY: the owner's locked range is DAB only — EXIT DAB greyed with the reason (false for the admin). */
  onHwDabOnly?: (on: boolean) => void;
  /** ★★ V12 THE ONLY MODE: the one whole-radio mode a listener may not leave ("adsb", …; "" none, "" for the admin). */
  onHwOnlyMode?: (mode: string) => void;
  /** ★★★ beta96 hwinfo `singleMode` ("" = General; "sat" = SATELLITES — this listener watches unless signed in) */
  onHwSingleMode?: (mode: string) => void;
  /** ★★★ beta96 single mode: satellites — the watch view's facts, and the linear-transponder hybrid (null = over) */
  onSatSingle?: (s: import('./satSingle').SatSingle) => void;
  onSatHybrid?: (h: import('./satSingle').SatHybridInfo | null) => void;
  /** ★★★ The owner has FIXED the gain on the band being listened to — every gain message is
   *  refused, so the panel must show no gain controls at all rather than ones that spring back.
   *  Distinct from onHwGainCap, which is a working control with a lower ceiling. Per band: it
   *  arrives and departs with the ceiling as the listener tunes. */
  onHwGainLocked?: (locked: boolean) => void;
  /** The least IF gain reduction the owner allows on this band, in dB; -1 = none. RSP only. */
  onHwIfGrFloor?: (db: number) => void;
  /** ★★★ THE OWNER'S GAIN CEILING FOR THE FREQUENCY WE ARE ON, in TENTHS of a dB, or -1 for none.
   *  ★★★ THE SERVER ENFORCES IT AND THE CLIENT MUST SHOW IT. A panel that offers gain the server
   *  will silently clamp is a panel that LIES — the listener drags to maximum, the readout says
   *  40 dB and the radio is at 20. Stuart has seen exactly that. This is the same contract
   *  lockedRate and agcLocked already have: the server enforces, the client must not offer.
   *  ★ Frequency-dependent (per-band rules), so it can CHANGE ON A RETUNE — treat it as live
   *  state, not as a property of the radio. */
  onHwGainCap?: (capTenthDb: number) => void;
  /** Modes and decoders the owner has switched off (lower case ids). */
  onHwBlockedModes?: (list: string[]) => void;
  /** ★ The tuner's IF filter: the width in Hz (0 = wide open) and whether it is FOLLOWING THE
   *  ZOOM. The web client has had this picker since the filter existed; the app never had one. */
  onHwTunerBw?: (hz: number, auto: boolean) => void;
  /** ★★★ WHAT THE SERVER SAYS ABOUT ITS IF FILTER BEYOND THE WIDTH — the manual widths it can set
   *  (`tunerBws`, Hz; null from a server too old to publish them), the owner's ceiling for this band
   *  (`ifCap`, Hz, -1 = none) and whether that ceiling is FIXED for listeners (`ifLocked`). Stuart,
   *  2026-09-28: "The app should have NO HARDCODED SETTINGS it should detect its settings from the
   *  server." The web client has read ifCap since it existed; the app never did. */
  onHwIfPolicy?: (p: { widths: number[] | null; cap: number; locked: boolean }) => void;
  /** ★★★ THE DONGLE'S STATE THAT hwinfo CARRIES AND NOTHING HERE READ — the RTL2832's own digital
   *  AGC (`digitalAgc`, what the panel's "RTL2832 digital AGC" switch COMMANDS — not VibeAGC, which
   *  is `agc`), the dongle's bias-T (`biasT`) and the frequency correction (`ppm`). Each is
   *  undefined when the server did not state it, which must never be read as "off". */
  onHwDongleState?: (s: { digitalAgc?: boolean; biasT?: boolean; ppm?: number }) => void;
  /** ★★ V12 the server's automatic frequency correction (hwinfo `afc`); null = an older server. */
  onAfc?: (a: AfcState | null) => void;
  /** Advanced RDS analyser frame (~5 Hz), only while setAdvRds(true). */
  onRdsExt?:    (x: RdsExt) => void;
  /** What the serving radio is and what it can do (hwinfo.radio). */
  onRadioCaps?: (caps: RadioCaps) => void;
  /** ★ An Icom's `{"type":"icom"}` status line (S-meter, TX, link, mode, FIL, span) — see icomRadio.ts. */
  onIcomStatus?: (st: import('./icomRadio').IcomStatus) => void;
  /** ★ RSP live state, ~10/s while an SDRplay is serving. `sysGain` is the API's own computed
   *  TOTAL system gain and `overload` is the radio's own ADC-clipping event — neither is inferred
   *  from the spectrum the way a dongle's would have to be. `settling` covers the moment after a
   *  gain change when the reading is not yet meaningful. */
  onRspStat?: (s: { sysGain: number; lna: number; ifgr: number;
                    overload: boolean; settling: boolean;
                    /** Which notches are ON right now. */
                    rfNotch: boolean; dabNotch: boolean;
                    /** ★ WHO OWNS THEM. `autoNotch` = the server is choosing them from the tuned
                     *  frequency and will refuse a listener's; `userNotch` = listeners are allowed
                     *  to. A control the server will refuse must not be drawn as live. */
                    autoNotch: boolean; userNotch: boolean;
                    /** ★ The RF AGC (our LNA loop) and the IF AGC's target level, dBFS. */
                    rfAgc: boolean; agcSet: number;
                    /** ★ Our own measurement of the ADC, not the API's — live even when the
                     *  API's event path has frozen. */
                    adcPeak: number; adcClip: number;
                    /** ★ LNA states available AT THIS FREQUENCY (per band, not per model).
                     *  0 = not reported; fall back to the capability. */
                    lnaN: number;
                    /** ★ The chip is (re)initialising — readings are not yet meaningful. */
                    agcInit: boolean; agcReinit: boolean;
                    /** ★ The SDRplay gain API has frozen: every figure above is stale and a reset
                     *  is available. See the gain-API chip. */
                    gainStuck: boolean;
                    /** ★★★ THE AGC READOUT (VibeAGC for SDRplay, 2026-10-30) — absent from older servers. See the
                     *  rspstat send site in local_sdr_shim.cpp and src/services/rspAgcReadout.ts for the meanings. */
                    vagc?: number; vst?: number; vrs?: number; vtgt?: number;
                    vwpm?: number; vmiss?: number; vblind?: number; vrail?: number }) => void;
  /** ★ Admin lock state. `set` = this server HAS a password; `ok` = we are through it.
   *  `refused` fires when a protected control was rejected — the honest moment to say why. */
  /** ★★ 12-14 `relocked` = the server's IDLE re-lock (idleMin minutes untouched) — not a refusal, not a wrong password. */
  onAdminState?: (st: { set: boolean; ok: boolean; refused?: boolean; superseded?: boolean; relocked?: boolean; idleMin?: number }) => void;
  /** ★★ THE SERVER DELIBERATELY TURNING US AWAY. Each of these is TERMINAL: the
   *  reconnect that serves a dropped link would here hammer a receiver that is
   *  busy saying "not you, not now", while showing our own user nothing but
   *  "reconnecting". The web client has always treated them as final; the phone
   *  ignored both messages entirely, so a listener whose time ran out just
   *  dropped and started retrying (2026-07-28).
   *  `cooldownSec` is the server's own number — when they may come back. */
  onSessionEnded?: (cooldownSec: number, freshSec?: number, borrow?: boolean) => void;
  /** ★ B10: this listener is on BORROWED time — their turn was already used, and the radio is theirs
   *  until somebody else wants it (hwinfo `borrowed`). The clock must read like a soft limit's. */
  onBorrowed?: () => void;
  /** Refused because we returned inside our cooldown. */
  onCooldown?: (secs: number) => void;
  /** ★★ PARITY GAP CLOSED 2026-07-28. The web client and Jr have handled all three of these
   *  since they were built; the phone handled NONE of them, so an evicted or refused listener
   *  saw a silent dead link and a retry loop. Checked message by message against
   *  web/client/src/spectrum.ts — the failure mode of a per-client protocol is SILENCE. */
  /** Someone else holds the receiver. Terminal — do not retry into a busy server. */
  /** Refused: somebody else has the radio. The server says where you stand — position in its
   *  queue, how long it is, and when the slot frees (freeIn < 0 = no session limit). */
  onBusy?: (q?: { queuePos?: number; queueLen?: number; freeIn?: number; queueFull?: boolean }) => void;
  /** ★ LIGHTNING. The server decides — it is gated on the band this listener's VFO sits in and
   *  on whether the activity amounts to a storm — so a non-zero rate is the whole decision. */
  onLightning?: (ratePerMin: number, agoSecs: number) => void;
  /** ★★ V12 SIGNAL TAGS (vibe_varatag.h): the server's `sigtags` message, raw — knownSignals.ts parseSigTags checks it.
   *  The VARA HF tag only: identified from its shape, never decoded. A VibeServer only. */
  onSigTags?: (msg: unknown) => void;
  /** ★★ 12-12 THE DAB GAIN'S STAGE (vibe_dab_agc_impl.inc dabGainStageSend — on change only): the server's `dabgain` message,
   *  raw — utils/dabGainStage.ts parseDabGain checks it; the DAB meter's line says "Setting the gain…". A VibeServer only. */
  onDabGain?: (msg: unknown) => void;
  /** ★★ beta91 SATELLITE LABELS (vibe_sat_engine.h skyLabels): the server's `sat_labels` message, raw — knownSignals.ts
   *  parseSatLabels checks it. The birds in range in this radio's capture, Doppler-shifted. A VibeServer only. */
  onSatLabels?: (msg: unknown) => void;
  /** ★★★ b101 THE HF VOICE SKIMMER's list (services/voiceSkim.ts parseVoices) and the scanner's channel check (parseScanAct),
   *  raw `data`. A VibeServer from b101 only. */
  onVoices?: (data: unknown) => void;
  onScanAct?: (data: unknown) => void;
  /** ★ The RADIO's centre and the owner's locked centre (0 = not locked), off hwinfo. The one
   *  figure the walls and the RF-centre marker must be drawn from — the view centre is not it. */
  onRfCentre?: (rfHz: number, lockedHz: number) => void;
  /** ★★ V12 beta25: where the radio's DC spike is (Hz; 0 = this radio has no spike to show — an HF+, a SpyServer, an Icom,
   *  a relayed rtl_tcp stream, a whole-radio mode). From hwinfo's `dcHz` and the `dc` message the server sends whenever the
   *  centre moves (a DC nudge, a recentre); `rfHz` with it is the radio's centre at that moment. */
  onDcSpike?: (dcHz: number, rfHz: number) => void;
  /** ★★★ ONE RADIO PER ADDRESS — you are already listening on another radio of THIS server.
   *  Deliberate policy, added after one visitor held both single-user radios of the demo at once by
   *  opening a tab on each (Stuart, 2026-08-21). ★★ It is NOT a queue and must never be presented
   *  as one: there is no slot to wait for, because the slot is yours — closing the other radio
   *  frees this one instantly, which is the one thing the message has to say.
   *  ★ `radio` names the one being held, so the app can say WHICH. */
  onElsewhere?: (radio: string) => void;
  /** The owner took their radio back with the admin password. Terminal, and not a fault. */
  onEvicted?: () => void;
  /** The owner pressed DISCONNECT on this listener, or blocked its address. Terminal — the server
   *  turns the session away (for a cool-off, or for good), so retrying is only noise.
   *  `secs` = time LEFT before a kicked session may rejoin (0 for a block). */
  onKicked?: (banned: boolean, secs: number) => void;
  /** Still connected — the server's own countdown, at T-120s and T-30s. NOT a refusal.
   *  ★ This is the AUTHORITATIVE remaining time; our local clock is only an interpolation
   *  between these, so re-base on it rather than trusting our own arithmetic. */
  onSessionWarning?: (secs: number) => void;
  /** ★★★ THE RECEIVER'S CLOCK — signed minutes from UTC, and what it calls its zone.
   *  The status row showed UTC and the PHONE's local time, and the second of those is the one thing
   *  every phone already displays on its own status bar. What it could not say is the time AT THE
   *  AERIAL, which is what explains the band you are hearing.
   *  ★ Stuart, 2026-09-21, having placed a Paraná receiver on US East Coast time and been two hours
   *    out: "this is precicely why having the server time and UTC is important". */
  /*  ★★★ tz = the server's IANA zone name (2026-11-12; '' from an older server). The phone works the offset out from
   *  ITS OWN rules where it knows the name — Kiko's pre-2019 box sent -120 "BRST" in November (serverZone.ts). */
  onServerClock?: (offsetMin: number, abbr: string, tz?: string) => void;
  /** ★ The owner's notice to listeners ("antenna maintenance in progress"), pushed when it is
   *  posted or cleared. '' = nothing to show. */
  onNotice?: (text: string) => void;
  /** ★ The server REFUSED something we asked for, in its own words. Distinct from the owner's
   *  standing notice and must not displace it — see the 'notice' case. */
  onRefused?: (why: string) => void;
  /** ★ The receiver's own terms, read from POST /connection at connect (see _checkConnection).
   *  idleSecs 0 = NO idle limit (a valid value, not a missing one); daily* −1 = unlimited. */
  onIdlePolicy?: (p: IdlePolicy) => void;
}
