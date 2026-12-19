import React, { useEffect, useRef, useState } from 'react';
import { portLabel, portNamesFrom, coverageFrom, useAerialList, aerialRows, aerialStatus } from '../utils/antennaPortNames';
import {
  Modal, View, Text, TextInput, TouchableOpacity, TouchableWithoutFeedback, ScrollView,
  KeyboardAvoidingView, Platform, Animated,
  Switch, StyleSheet, Pressable,
} from 'react-native';
import { DecoderTitle, DecoderKey, DecoderSurface, DECODER_FONT } from './DecoderShell';
import { decoderTokensFor } from '../constants/decoderTokens';
import { useFaceplate } from '../contexts/FaceplateContext';
import { solidOver } from '../constants/faceplate';
import { useSafeAreaInsets } from 'react-native-safe-area-context';
import { usePopupTheme, useGlassTheme, usePopupFrame, engraveText, PopupPlate, PopupHandle, useSheetDrag, PopupWindow, scrollLane, sheetCap,
         type PopupTokens } from './PopupShell';
import { meaningText } from '../constants/decoderTokens';
import { useRepeatingKeys, NAV_REPEAT_KEYS, useKeyboardMode, useNavFocus } from './PanelNav';
import IcomSetupCard from './IcomSetupCard';
import LocalBenchmarkCard, { type LocalBenchProps } from './LocalBenchmarkCard';
import GainSlider, { gainSliderInk } from './GainSlider';
import { rateText, pinnedRateText, rspAdcBits } from '../utils/rateLabels';
import Slider from '@react-native-community/slider';
import type { RadioCaps } from '../services/UberSDRClient';
import type { AfcState } from '../services/VibeServerWsClient';
import { VAGC_KEYS, vagcAutoNote, vagcChoiceText, vagcIfOwner, vagcTargetText } from '../services/rspAgcReadout';
import {
  type IcomRadio, type IcomControlFields, icomMayTune, icomMayRf, icomFollowNote, icomModeLabel,
  icomFilterWidths, fmtWidth, fmtSpan, fmtAtt, fmtPreamp, rfGainPct, icomBanner,
} from '../services/icomRadio';
import { useRenderBank } from '../utils/renderBank';
import { ownerLocked, antennaOwnerLocked, ownerOnlyTip, type OwnerKey } from '../utils/ownerOnly';   // ★★★ b101
import {
  CONVERTER_PRESETS, type ConverterProfile, V4_WARNING,
  fromPreset, isIdentity, outputRange, presetById,
} from '../services/converter';

// VibeSDR V4 — RTL-SDR hardware controls submenu (Android, local hardware only).
// Gain (also mirrored in the demodulators popup), PPM, sample rate, bias-T,
// RTL2832 digital AGC, and direct sampling. Direct sampling is not needed on the
// Blog V4 (it covers HF directly) — kept for V3/other dongles.

/** Which way the manual converter goes. Typed here rather than inline so Seg infers the union
 *  instead of widening to string. */
const CONV_DIRS: ('up' | 'down')[] = ['up', 'down'];

/* ★★ The frame, the title and the close key are DecoderShell's (brief §10.1): this sheet is one of
 *  the boxes over the waterfall and now shares their chrome and their pinned font. The body's segment
 *  controls are settings, not read-outs: since 2026-10-12 they take the CONTROLS colour, and the body's
 *  labels and read-outs the TEXT colour (makeLhpStyles).
 * ★★ ALWAYS THE GLASS TOKENS (DecoderSurface transparency="on"), whatever TRANSPARENCY EFFECTS says: the
 *  sheet is an opaque dark settings sheet, never the brushed plate, so silver OFF's engraved
 *  DARK title would vanish on it. It follows the chassis and controls colour live (border, title,
 *  and the close key, a dome key like every decoder key). */
const FONT = DECODER_FONT;
/* ★ Only the dark surfaces stay fixed here; every text, key and switch colour comes from the user's colours
 *  (makeLhpStyles / K in the panel, 2026-10-12). */
const C = {
  bg:     'rgba(6,4,2,0.99)',
  btnBg:  'rgba(20,18,14,0.85)',
};

// 3.2 MSPS is gone: the RTL2832U accepts the rate but cannot sustain it — the USB transfers fall
// behind, so it drops samples and runs hot doing it. Offering it only invited people to pick the
// biggest number and then blame the receiver for the gaps.
// ★★★ AND 2.56 IS GONE FOR THE SAME REASON. This list stopped at 2560000 and the comment called it
//     "the real ceiling" — but the chip merely ACCEPTS it, which is the identical mistake one rung
//     down, and being the biggest number is exactly why it gets picked. Found on the Pi's V4L,
//     which was capturing at 2.56 with its owner's page set to 2.4 (Stuart, 2026-09-10: "a device
//     that is limited to 2.4"). The server refuses it now too — it clamps to the radio's own
//     ceiling — so leaving it here would be offering a control whose top entry springs back.
// ★ This is only the FALLBACK, used when neither the server nor the radio states its rates. A
//   VibeServer sends its own list and that always wins; see the Seg below.
const SAMPLE_RATES = [250000, 1024000, 1536000, 1800000, 2048000, 2400000];
/** ★★★ THE IF WIDTHS COME FROM THE SERVER (`tunerBws` in hwinfo — the rungs applyAutoIf itself
 *  rounds to), never from here. Stuart, 2026-09-28: "The app should have NO HARDCODED SETTINGS it
 *  should detect its settings from the server." This list had drifted from the web client's and
 *  from the server's ladder: it offered 1.5 MHz (not a rung — it lands on 1.4 and looks ignored)
 *  and lacked 2.8 / 2.0 / 1.4, the widths Auto actually moves through, so the panel could not even
 *  show what Auto had picked.
 *  ★ This copy of the ladder is the LOCAL-HARDWARE FALLBACK ONLY (a bundled engine that predates
 *    `tunerBws`); against a remote server that does not publish a list, only Auto and Wide are
 *    offered and the width in force is shown as a readout. Keep it equal to kIfRungs. */
const IF_RUNGS_LOCAL = [2_800_000, 2_000_000, 1_400_000, 1_000_000, 700_000, 500_000, 350_000];
const fmtIfWidth = (hz: number) =>
  hz >= 1_000_000 ? `${(hz / 1e6).toFixed(1)} MHz` : `${Math.round(hz / 1000)} kHz`;

/* ★★ OFF / ON, NOT OFF / I / Q (Stuart, 2026-09-20: "I cannot think of a time I branch is needed"). On an RTL
 *  the whole of HF arrives on the Q branch; the I branch is a curiosity whose only effect here is a deaf
 *  receiver, so offering it offers a way to break your own reception. ON is 2 — what every real use means —
 *  and the server still accepts 0/1/2, so nothing older breaks. */
/* ★ -1 = AUTO: the engine switches the tuner out below the crossover and back in above it. */
/** ★★★ THE RADIOS THAT DO NOT NEED DIRECT SAMPLING — matched on what the dongle says over USB
 *  ("RTLSDRBlog Blog V4", "RTLSDRBlog Blog V4L"), because that is the hardware's own word for
 *  itself; a serial or a config label is somebody's typing. Both have an up-converter built in, so
 *  HF arrives through the tuner and switching the tuner out only makes them deaf. A V3 and the
 *  Nooelec boards do not match and get the ordinary advice.
 *  ★ The web client applies the same test in applyRadioCaps() — change both together. */
const DS_UNNEEDED_RE = /\bblog\s*v4l?\b/i;

const DS_MODES: { label: string; value: number }[] = [
  { label: 'Off', value: 0 }, { label: 'On', value: 2 }, { label: 'Auto', value: -1 },
];

export interface LocalHardwarePanelProps {
  visible: boolean;
  /** ★★★ beta97 the controls alone, drawn in place (the map TUNE card's ⌄) — no sheet, no backdrop, no own keys */
  inline?: boolean;
  /** ★★ V12 WHAT THIS PHONE CAN RUN — the device benchmark, read for someone using the phone as their own radio
   *  (LocalBenchmarkCard). Given ONLY for a radio plugged into this Android phone (SDRScreen decides); absent = not drawn. */
  bench?: LocalBenchProps;
  onClose: () => void;
  gains: number[];
  gainTenthDb: number;
  autoGain: boolean;
  onAuto: (auto: boolean) => void;
  onGain: (tenthDb: number) => void;
  /** ★ undefined = a remote server that has not stated it: shown as unknown, never as our guess. */
  ppm?: number;
  onPpm: (ppm: number) => void;
  /** ★★ V12 the server's AUTOMATIC FREQUENCY CORRECTION (hwinfo `afc`, vibe_afc.h) — its line for everyone, Reset and
   *  Turn off for the owner. undefined/null = an older server or the phone's own radio: nothing drawn. */
  afc?: AfcState | null;
  onAfcReset?: () => void;
  onAfcOn?: (on: boolean) => void;
  /** ★★ The panel is showing a REMOTE server's radio: every option list and value comes from the
   *  server, and where an older one does not publish something the panel shows a readout of what
   *  is in force instead of offering a list of its own (Stuart, 2026-09-28). False for the phone's
   *  own dongle, whose settings are the app's. */
  fromServer?: boolean;
  sampleRate: number;
  onSampleRate: (rate: number) => void;
  isTcp?: boolean;           // RTL-TCP allows low rates (UberSDR sends ~192k); USB doesn't
  /** VibeServer: the exact sample rates this server offers (sent over the wire),
   *  so the picker aligns with the server rather than a generic RTL-TCP/USB list. */
  serverRates?: number[] | null;
  /** >0 = the server PINNED the capture rate; the picker is replaced by a note. */
  lockedRate?: number | null;
  /** ★★ 12-15 >0 = the owner LOCKED THE RANGE (hwinfo lockedCentre): the centre and the rate together are the window, and
   *  the server refuses every rate change on it — the admin's too (setSampleRate) — so the rate is a readout for everyone. */
  lockedCentreHz?: number;
  /** ★ DAB owns the rate AND the IF filter while it runs (2.048 MS/s, 2.048 MHz) — the server
   *  ignores both messages in the mode. The pickers stayed live and did nothing (Stuart,
   *  2026-09-09); in DAB each is a note saying who holds it, as the web pins them. */
  dabOn?: boolean;
  /** ★ V12 ADS-B holds the rate (it NEVER changes it — it runs at the rate it found) and the IF filter (the capture
   *  width) while it runs; the server ignores both messages, so each is a note saying who holds it, as for DAB. */
  adsbOn?: boolean;
  /** SpyServer: the server owns the radio, so most RTL-specific controls do not
   *  apply. Gain does (it is in the protocol); sample rate, PPM, bias-T, digital
   *  AGC and direct sampling do not — some have no wire representation at all,
   *  and the rest belong to whoever runs the server.
   *  ★ De-emphasis and stereo used to be the exception here — ours, not the radio's, so they
   *  stayed on a SpyServer. They now live in the AUDIO sheet, which is where being "ours"
   *  always pointed. */
  isSpy?: boolean;
  /** ★★ b101 the RX888's AGC STATUS line (utils/rx888Status.ts — "VibeAGC · ATT −0.0 dB · VGA 23.1 dB · level … · over-ranges
   *  0/s …"), amber past the over-range budget; null = not an RX888, or nothing reported yet. */
  rx888Status?: { text: string; amber: boolean } | null;
  /** ★★ 12-14 the RX888 loop's own gain while VibeAGC runs (VGA − ATT, tenths of dB — the web's rx888LiveGain); -1 / absent
   *  = not known or manual. The GAIN slider follows it, read-only, reading "23.1 dB · AGC". */
  rx888AgcTenthDb?: number;
  /** ★★ b101 GAIN HISTORY: open the SERVER ADMIN page at the RX888's charts (the owner, with a ticket) — undefined = no row */
  onRx888History?: () => void;
  /** ★★★ THE CONVERTER IN FRONT OF THIS RADIO — absent (and the section undrawn) wherever it
   *  cannot apply. The PARENT decides that: local USB, rtl_tcp and SpyServer get one; a
   *  VibeServer does not, because its owner sets a converter on the radio's own setup page and
   *  the server then publishes true RF to every client. See converter.ts. */
  converter?:   ConverterProfile;
  onConverter?: (c: ConverterProfile) => void;
  /** ★ undefined = not stated by a remote server (see ppm). */
  biasTee?: boolean;
  onBiasTee: (on: boolean) => void;
  /** ★ The RTL2832's own DIGITAL AGC — what {type:'agc'} commands. NOT VibeAGC, which is the gain
   *  slider's AUTO (`autoGain`). undefined = not stated by a remote server. */
  agc?: boolean;
  onAgc: (on: boolean) => void;
  /** ★ Direct sampling live on the hardware now (0/2), from hwinfo — under AUTO it moves by itself. */
  dsLive?: number;
  directSampling: number;
  onDirectSampling: (mode: number) => void;
  /** ★ Owner's AUTO direct-sampling switch and its crossover (Hz), from the radio's hwinfo. */
  autoDs?: boolean;
  dsBelowHz?: number;
  onAutoDs?: (on: boolean) => void;
  /** ★★ WHAT THE CONNECTED RADIO ACTUALLY IS, from the server. Null = unknown, in which case
   *  we fall back to the dongle layout, which is what every VibeServer was before there were
   *  other radios. ★ Never INFER the driver from what else is present: an Airspy HF+ was drawn
   *  as a dongle for exactly that reason, and the controls it does have were nowhere. */
  radio?: RadioCaps | null;
  /** ★★ ADMIN LOCK. The server ENFORCES this already — bias-T, PPM, direct sampling and
   *  calibration are all refused without it. What was missing was any sign of it here: the
   *  controls drew as normal and the user found out only when one silently did nothing
   *  (Stuart, 2026-07-27). A protection nobody can see is not obviously protecting anything. */
  /** ★ The owner has FORCED the AGC on — a listener may not set a gain at all. From hwinfo. */
  agcLocked?: boolean;
  /** ★★★ ASK BEFORE TUNING — the server has not let this listener into a shared tuner yet (dial.tuneLocked), so
   *  every control here is dimmed and a touch calls onAskLockedTouch. docs/TUNING-ETIQUETTE.md. */
  askLocked?: boolean;
  onAskLockedTouch?: () => void;
  /** ★★★ AN ICOM (driver "icom", receive only): the radio as hwinfo + its status line describe it. When set,
   *  this panel draws the RADIO's controls and none of the IQ ones (docs/ICOM-SUPPORT-PLAN.md §2.4). */
  icom?: IcomRadio | null;
  /** Sends `icom_control` (VibeServerWsClient.icomControl — only values the radio listed survive). */
  onIcomControl?: (f: IcomControlFields) => void;
  /** ★ Where the owner's Icom setup lives (IcomSetupCard, drawn under the controls for a SIGNED-IN admin only):
   *  the front door's base, this radio's base, and the admin credential the app already holds. */
  icomSetup?: { doorBase: string; connectBase: string; authQ: string; onOpenSetupPage?: () => void };
  /** ★★★ The owner has FIXED the gain on this band: the ceiling IS the setting, and the server
   *  refuses every gain message from anybody. Unlike agcLocked this applies to EVERY driver —
   *  including the HackRF, where there is no AGC to reason about and the lock still closes both
   *  stages. Per band, so it comes and goes as the listener tunes. */
  gainLocked?: boolean;
  /** ★★ THE TUNER'S IF FILTER — the only selectivity ahead of the mixer, and the app never had a
   *  picker for it while the web client always has. `hasTunerBw` is false on a server that never
   *  mentioned it, and then nothing is drawn: an absent field is not "wide open", it is a receiver
   *  we have not been told about. -1 = auto (follows the zoom), 0 = wide, else Hz. */
  hasTunerBw?: boolean;
  tunerBw?: number;
  tunerBwAuto?: boolean;
  onTunerBw?: (hz: number) => void;
  /** ★ The manual widths the SERVER can set (hwinfo `tunerBws`), null from an older server. */
  ifWidths?: number[] | null;
  /** ★ The owner's IF ceiling for this band, Hz, -1 = none (hwinfo `ifCap`). */
  ifCap?: number;
  /** ★ The owner has FIXED the width on this band for listeners (hwinfo `ifLocked`). */
  ifLocked?: boolean;
  /** ★★★ The filter is not this listener's to set: a SHARED DIAL, or a locked range with several
   *  VFOs — the web client's syncIfMenu rule, which the server now enforces too. The admin is
   *  exempt; the parent has already folded that in. */
  ifOwnerOnly?: boolean;
  adminSet?: boolean;
  adminOk?: boolean;
  /** ★★★ b101 hwinfo `ownerOnly` — the controls on this radio the server refuses unless signed in as admin
   *  (src/utils/ownerOnly.ts). null/absent = an older server: the panel keeps the rules it had. */
  ownerOnly?: string[] | null;
  /** Password entered by the user. Resolving it to a nonce+HMAC is the screen's job. */
  onAdminUnlock?: (password: string) => void;
  /** Set when the server refused something, so the panel can say why rather than sit there. */
  adminRefused?: boolean;
  /** ★ WHY it failed. A rejected password is a typo; a challenge we could not fetch is a network
   *  problem — and telling somebody their password is wrong when the receiver is unreachable sends
   *  them off to change a password that was fine. */
  adminFailReason?: null | 'wrong' | 'unreachable';
  /** Airspy HF+ live state + setters (only used when radio.driver === 'airspyhf'). */
  ahfAgc?: boolean;      onAhfAgc?: (on: boolean) => void;
  ahfAgcHigh?: boolean;  onAhfAgcThreshold?: (high: boolean) => void;
  ahfAtt?: number;       onAhfAtt?: (steps: number) => void;
  ahfLna?: boolean;      onAhfLna?: (on: boolean) => void;
  /** ★★ SDRplay RSP live state + setters (only when radio.driver === 'sdrplay'). Mirrors the web
   *  client's rspCtls, which is the reference implementation — the two should look the same, and
   *  an RSP arriving on the phone with a DONGLE's single gain slider is the "else means dongle"
   *  trap in its user-visible form: the panel said "RSP1B Controls" and then offered RF GAIN.
   *  ★ The RSP's gain is TWO things — an LNA STATE (RF, where overload happens) and an IF gain
   *  REDUCTION — and conflating them into one slider is what made a dongle-shaped control useless
   *  here. On an RSP it is the front end that overloads, and RF overload is what destroys RDS. */
  rspSysGain?: number;   // API's own total system gain, dB (0 = unknown)
  rspOverload?: boolean; // the radio's OWN ADC-clipping event, not inferred from the spectrum
  rspSettling?: boolean; // just after a gain change: the reading is not meaningful yet
  rspLna?: number;       onRspLna?: (state: number) => void;
  rspIfGr?: number;      onRspIfGr?: (db: number) => void;
  rspIfAgc?: boolean;    onRspIfAgc?: (on: boolean) => void;
  rspAgcSet?: number;    onRspAgcSet?: (dbfs: number) => void;
  /** ★ The RF AGC — our own LNA loop, steering from where the radio's IF AGC settles. Sits NEXT
   *  TO the IF one because an owner reading "IF AGC: AUTO" reasonably assumes that is all of it. */
  rspRfAgc?: boolean;    onRspRfAgc?: (on: boolean) => void;
  /** ★★ WHO OWNS THE NOTCHES. `rspAutoNotch` = the server chooses them from the tuned frequency
   *  and will REFUSE a listener's; `rspUserNotch` = listeners may set them. Without these the
   *  panel drew live switches the server would refuse — the dead control Stuart reported. */
  rspAutoNotch?: boolean; rspUserNotch?: boolean;
  /** ★★ LNA states available AT THIS FREQUENCY. Per BAND, not per model — an RSP1A has seven on
   *  medium wave and ten higher up — so sizing from `radio.lnaStates` maps the top of the range
   *  onto states the radio clamps away. 0 = not reported yet; fall back to the capability. */
  rspLnaN?: number;
  /** ★ The SDRplay gain API has frozen: every figure here is stale, and a reset is offered. */
  rspGainStuck?: boolean; onRspAgcRestart?: () => void;
  /** ★★★ THE AGC READOUT (2026-10-30, src/services/rspAgcReadout.ts): one line saying what the gain loop is doing —
   *  VibeAGC's state and why, the ADC peak against its target, gain writes in the last minute; or which AGC runs
   *  instead. `rspAgcWarn` = it has stuck (latched), `rspAgcWhy` the reason in words. */
  rspAgcLine?: string; rspAgcWarn?: boolean; rspAgcWhy?: string;
  /** ★★★ WHICH AGC (2026-10-30): VibeAGC running now (rspstat `vagc`), its real target (`vtgt`), and the owner's switch —
   *  rsp_control `vagcmode`. The CHOICE is read from `radio.vagcMode` / `radio.vagcAuto` (hwinfo). Same words as the web
   *  client's AGC row (src/services/rspAgcReadout.ts). */
  rspVagcRunning?: boolean; rspVagcTgt?: number; onRspVagcMode?: (mode: number) => void;
  rspRfNotch?: boolean;  onRspRfNotch?: (on: boolean) => void;
  /* ★ The RSP sweep (GitHub #29, 2026-09-24). The VALUES are read from `radio` — the caps the
   *  radio itself publishes — rather than mirrored into props here, so the panel always shows the
   *  hardware rather than what we last sent it. Only the handlers live here. */
  onRspAntenna?: (port: string) => void;
  /** ★ b101 the radio's frequency (Hz, the hardware's) — the aerial list's "preferred here" / "outside its range". */
  antennaFreqHz?: number;
  onRspHdr?:     (on: boolean) => void;
  onRspAmNotch?: (on: boolean) => void;
  onRspExtRef?:  (on: boolean) => void;
  rspDabNotch?: boolean; onRspDabNotch?: (on: boolean) => void;
  /** ★ 12-13 the notches' AUTO key (rsp_control `autonotch`, owner-only): hands both back to the server after a manual
   *  flip switched AUTO off. State is `rspAutoNotch` (rspstat). Stuart: "there needs to be an auto button next to the notches". */
  onRspAutoNotch?: (on: boolean) => void;
  rspBiasT?: boolean;    onRspBiasT?: (on: boolean) => void;
  /** ★★★ HackRF One live state + setters (only when radio.driver === 'hackrf'). EXPERIMENTAL —
   *  nobody on the VibeSDR side owns one, and the panel says so on screen for the same reason the
   *  web client's does: a user meeting a control that has never been tested deserves to be told.
   *  ★★★ THREE STAGES AND NO AGC. libhackrf exposes no automatic mode, so there is deliberately
   *  no auto switch here — an AGC toggle that did nothing is the fault AGENTS.md names outright,
   *  and it is why this radio cannot reuse the dongle's GainSlider (which offers exactly that).
   *  ★★★ amp and bias-T are OWNER-ONLY. The server refuses them too (adminGate), so `locked`
   *  here makes the lock visible rather than being the only thing standing in the way. */
  /** ★★★ THE OWNER'S GAIN CEILING for the frequency in use, TENTHS of a dB, -1 = none.
   *  ★★★ THE SERVER ENFORCES IT ANYWAY — see the hackrf_control and gain handlers, which clamp
   *  whatever arrives, so a hand-rolled client cannot get past it. This is here so the PANEL does
   *  not lie: without it a listener drags to maximum, the readout says 40 dB and the radio is at
   *  20. Stuart: "cant have a client saying they are max gain when the server is limiting them
   *  which I have seen before." Same contract as lockedRate and agcLocked.
   *  ★ It is frequency-dependent, so it can change on a RETUNE — it is live state, not a
   *  property of the radio, which is why it is not in RadioCaps. */
  gainCapTenthDb?: number;
  /** ★★ The LEAST IF gain reduction the owner allows on this band, in dB — the same units as the
   *  slider below, so there is no conversion to get backwards (TGCFabian, 2026-08-28: it should read
   *  as gain reduction "as per the control in the client"). -1 = none. Clamped rather than refused
   *  server-side, so without this the slider visibly springs back and reads as broken. */
  ifGrFloorDb?: number;
  /** ★★★ Airspy R2 / Mini live state + setters (only when radio.driver === 'airspy'). Its gain is
   *  TWO PRESET CURVES of 22 positions — the slider above drives the chosen one — plus three manual
   *  stages and the radio's own per-stage AGCs. See airspy_source.h. */
  aspCurve?: 'linearity' | 'sensitivity' | string;  onAspCurve?: (sensitivity: boolean) => void;
  /** ★ 0 sensitive, 1 linear, 2 free — SDR++'s three gain modes. */
  aspGainMode?: number;  onAspGainMode?: (mode: number) => void;
  aspLna?: number;       onAspLna?: (v: number) => void;
  aspMixer?: number;     onAspMixer?: (v: number) => void;
  aspVga?: number;       onAspVga?: (v: number) => void;
  aspLnaAgc?: boolean;   onAspLnaAgc?: (on: boolean) => void;
  aspMixerAgc?: boolean; onAspMixerAgc?: (on: boolean) => void;
  aspBiasT?: boolean;    onAspBiasT?: (on: boolean) => void;
  aspPacking?: boolean;  onAspPacking?: (on: boolean) => void;
  hrfAmp?: boolean;      onHrfAmp?: (on: boolean) => void;
  hrfLna?: number;       onHrfLna?: (db: number) => void;
  hrfVga?: number;       onHrfVga?: (db: number) => void;
  hrfBiasT?: boolean;    onHrfBiasT?: (on: boolean) => void;
}

function Seg<T>({ options, value, onChange, fmt, sub, slot, disabled }: {
  options: T[]; value: T; onChange: (v: T) => void; fmt: (v: T) => string;
  /** ★ An option the SERVER will refuse (e.g. wider than the owner's IF ceiling) — drawn, dimmed
   *  and inert, with the reason in a note beside the row, rather than dropped: a choice that
   *  vanishes reads as a missing feature, one that springs back reads as a broken one. */
  disabled?: (v: T) => boolean;
  /** ★ An optional SECOND LINE under the title — used by the converter row to name the products
   *  that use each LO. Undefined for every other Seg in this panel, which stays exactly as it was:
   *  a row of one-word options does not want a subtitle slot it never fills. */
  sub?: (v: T) => string | undefined;
  /** Claims a place in the panel's focus order — see the note in LocalHardwarePanel. */
  slot?: (run: () => void) => boolean;
}) {
  const focusC = useNavFocus();   // ★ focus ring: white on green controls (Stuart, 2026-10-12)
  // ★★★ THE FOCUS RING IS NOT A SELECTION. It was drawn whenever a slot held keyboard focus —
  //   including when nobody had touched a keyboard — so opening this panel put a green ring on the
  //   FIRST control (AGC threshold "Low") while the actually-selected option was highlighted too.
  //   Two green things, and it reads as both being on. (Stuart, 2026-07-30, on the Mac.)
  //   The app already tracks this: PanelNav.useKeyboardMode() is true only after a real key, and
  //   SDRScreen calls noteTouchInteraction() on every touch to end it. This panel simply never
  //   asked. Gate the ring on it and the ambiguity disappears without changing the focus order.
  const kb = useKeyboardMode();
  const styles = lhpStyles(useGlassTheme());
  return (
    <View style={styles.segRow}>
      {options.map((o, i) => {
        const active = o === value;
        const off = !!disabled?.(o);
        const on = off ? false : slot?.(() => onChange(o));
        return (
          <TouchableOpacity key={i} disabled={off}
            style={[styles.seg, active && styles.segActive, off && { opacity: 0.35 },
                    on && kb && { borderColor: focusC.ring, borderWidth: 2 }]}
            onPress={() => onChange(o)}>
            <Text style={[styles.segTxt, active && styles.segTxtActive]}>{fmt(o)}</Text>
            {!!sub?.(o) && (
              <Text style={[styles.segSub, active && styles.segSubActive]}>{sub(o)}</Text>
            )}
          </TouchableOpacity>
        );
      })}
    </View>
  );
}

/** ★★ V12 auto-PPM's line: the server's words, with "N min ago" kept current from the server's own clock. */
function afcLine(a: AfcState): string {
  if (a.state !== 'applied' && a.state !== 'checking') return a.line;
  const ago = Math.max(0, a.now - a.at + (Date.now() - (a.receivedAt ?? Date.now())) / 1000);
  const when = ago < 90 ? 'just now' : ago < 5400 ? `${Math.floor(ago / 60)} min ago` : ago < 172800 ? `${Math.floor(ago / 3600)} h ago` : `${Math.floor(ago / 86400)} days ago`;
  return `Auto-corrected ${a.ppm >= 0 ? '+' : ''}${a.ppm.toFixed(1)} ppm${a.source ? ` from ${a.source}` : ''}, ${when}${a.pll ? ` · ${a.pll}` : ''}`;
}

export default function LocalHardwarePanel(p: LocalHardwarePanelProps) {
  const focusC = useNavFocus();   // ★ focus ring: white on green controls (Stuart, 2026-10-12)
  const insets = useSafeAreaInsets();
  const fp = useFaceplate();
  const frameBorder = decoderTokensFor(fp.settings.chassis, fp.controls.rgb, 'on').border;
  // ★ Transparency OFF: the sheet's 0.99 made 1.0 exactly (solidOver — the same colour over black).
  const sheetBg = fp.opaque ? SHEET_BG_SOLID : C.bg;
  // ★★ §10.3 on silver / black: the sheet is the brushed plate with an engraved title, and the body —
  //   today's dark controls, unchanged — sits in ONE recessed window, so nothing light lands on the
  //   plate. (The body's own keys and switches keep their look inside the window for now.)
  const pt = usePopupTheme();
  const sheetDrag = useSheetDrag(p.onClose);   // ★ the grab handle drags the sheet closed (PopupShell)
  /* ★★ THE BODY IN THE USER'S COLOURS (Stuart, 2026-10-12: "yes colours apply everywhere including directory if
   *   possible"). The body always sits on dark (the glass sheet, or the recessed window on silver / black), so it
   *   takes the GLASS skin's tokens on every chassis: labels and read-outs in the TEXT colour, the segment keys,
   *   switches, sliders and UNLOCK in the CONTROLS colour, a refusal / overload in `bad` (white bold on red text). */
  const gt = useGlassTheme();
  const styles = lhpStyles(gt);
  const K = { gold: gt.gold.thumb, abtn: gt.gold.selBorder, fill: gt.gold.fill };
  const metalFrame = usePopupFrame(16, true);
  // ★ Same rule as Seg's ring: only show keyboard focus when a keyboard is actually driving.
  const kbNav = useKeyboardMode();
  const [adminPw, setAdminPw] = useState('');
  /* ★★★ A REFUSAL HAS TO BE FELT, NOT JUST PRINTED. A wrong password left the box looking exactly
   *   as it did before — same colour, same contents cleared — so the only difference was a line of
   *   small text below a keyboard that may well be covering it. Stuart, 2026-09-02: "There is no
   *   warning if a password is entered incorrectly either."
   * ★ Shake, red border and a "!" together: the movement catches the eye even while looking at the
   *   keyboard, the colour survives after the movement stops, and the mark is what remains for
   *   somebody who was not watching at the moment it happened. One of the three alone is missable.
   * ★ Driven off a COUNTER rather than the boolean, so a second wrong attempt shakes again — with
   *   `adminRefused` already true the flag does not change and an effect keyed on it would sit
   *   still, which reads as the app ignoring the second try. */
  const shakeX = useRef(new Animated.Value(0)).current;
  const refusalSeen = useRef(0);
  useEffect(() => {
    if (!p.adminRefused || p.adminOk) return;
    refusalSeen.current += 1;
    shakeX.setValue(0);
    Animated.sequence([
      Animated.timing(shakeX, { toValue: 8,  duration: 45, useNativeDriver: true }),
      Animated.timing(shakeX, { toValue: -8, duration: 45, useNativeDriver: true }),
      Animated.timing(shakeX, { toValue: 6,  duration: 45, useNativeDriver: true }),
      Animated.timing(shakeX, { toValue: -6, duration: 45, useNativeDriver: true }),
      Animated.timing(shakeX, { toValue: 0,  duration: 45, useNativeDriver: true }),
    ]).start();
  }, [p.adminRefused, p.adminFailReason, p.adminOk, shakeX]);
  // ★ Decide from what the RADIO SAID, never from what else happens to be set.
  const isAhf = p.radio?.driver === 'airspyhf';
  const isRsp = p.radio?.driver === 'sdrplay';
  const isHrf = p.radio?.driver === 'hackrf';
  const isAsp = p.radio?.driver === 'airspy';       // ★ R2 / Mini — NOT the HF+ (isAhf)
  const aspMax = Math.max(1, p.radio?.stageMax ?? 15);
  /* ★ The radio's own mode where it reports one; otherwise inferred from the curve it is on, so a
   *  server that predates the three-way control still lands on the right pair of words. */
  const aspMode = typeof p.aspGainMode === 'number'
                ? p.aspGainMode
                : (p.aspCurve === 'sensitivity' ? 0 : 1);
  /* ★★★ THE OWNER'S BAND RULE (Stuart, 2026-09-28): "tie it to one of the gain curves and limit
   *   that and then block any manual gain". In a limited band this radio's whole gain UI is that
   *   curve's slider, capped at the owner's position — or, locked, one line saying where it is. The
   *   mode switch, Free, the stages and the stage AGCs are not drawn: the server refuses all of them
   *   there, and a control whose every use is refused is the fault AGENTS.md names. null = no rule
   *   on this band, and every control below is exactly as it always was. */
  const aspLim = isAsp ? (p.radio?.aspLimit ?? null) : null;
  const aspLimCurve = aspLim?.curve === 'sensitivity' ? 'Sensitivity' : 'Linearity';
  /* ★★★ THE CEILING, IN WHOLE dB, or -1 for none. The wire carries tenths (the dongle's spelling,
   *   which every radio's limit reuses); the HackRF's stages are whole dB, so it is floored —
   *   NEVER rounded, because rounding up would offer a decibel the server then refuses. */
  const capT = p.gainCapTenthDb ?? -1;
  /* ★ The owner's figure IS this slider's floor — both are a reduction in dB. Held inside what the
   *  radio reports it can do, so a stale or silly figure cannot push the control off its own scale. */
  /* ★★★ THE TOP LNA STATE AT THIS FREQUENCY, not the model's maximum.
   *  The count is per BAND: an RSP1A offers seven states on medium wave and ten higher up, per the
   *  API's own per-band tables. Sizing from `radio.lnaStates` (a per-MODEL capability) put the top
   *  third of the range onto states the radio silently clamps away, which gives the stepper a dead
   *  zone indistinguishable from a rail. Only the server knows which band the radio is in, so only
   *  the server may say — it sends `lnaN` on every rspstat.
   *  ★ Fall back to the capability when it has not arrived yet, so nothing regresses on an older
   *    server or in the first moments after connecting. */
  const lnaTop = Math.max(0, ((p.rspLnaN && p.rspLnaN > 0) ? p.rspLnaN : (p.radio?.lnaStates ?? 10)) - 1);
  const ifGrFloor = (p.ifGrFloorDb ?? -1) >= 0
    ? Math.max(p.radio?.ifGrMin ?? 20, Math.min(p.radio?.ifGrMax ?? 59, p.ifGrFloorDb ?? 20))
    : (p.radio?.ifGrMin ?? 20);
  const capDb = capT >= 0 ? Math.floor(capT / 10) : -1;
  /* ★★★ THE CAP IS ON THE TOTAL, SO THE TWO STAGES SHARE ONE BUDGET — each one's ceiling is the
   *   cap MINUS what the other is using. Both sit AFTER the mixer (the only pre-mixer stage is the
   *   amp, which is owner-only), so LNA + VGA together is what drives the 8-bit converter;
   *   capping them separately would permit twice what the owner wrote. Mirrors applyHrfGainCap()
   *   in the web client and the clamp in the server's hackrf_control handler — all three must
   *   agree or the panel misdescribes the radio. */
  const hrfLnaNow = p.hrfLna ?? 0, hrfVgaNow = p.hrfVga ?? 0;
  /* ★ The stages' ranges as the RADIO publishes them (radioCapsJson); the constants are libhackrf's
   *  own and only stand in for a server too old to say. */
  const hrfLnaTop = p.radio?.lnaMax ?? 40, hrfVgaTop = p.radio?.vgaMax ?? 62;
  const hrfLnaStep = p.radio?.lnaStep ?? 8, hrfVgaStep = p.radio?.vgaStep ?? 2;
  const hrfLnaMax = capDb < 0 ? hrfLnaTop : Math.min(hrfLnaTop, Math.max(0, capDb - hrfVgaNow));
  const hrfVgaMax = capDb < 0 ? hrfVgaTop : Math.min(hrfVgaTop, Math.max(0, capDb - hrfLnaNow));
  /* ★★★ AND THE DONGLE'S SLIDER TOO — this was wrong before the HackRF existed. The gain LIST
   *   came straight from the radio with the owner's ceiling never applied, so the slider ran to
   *   the hardware's maximum while the server clamped every value above the limit. Drop the
   *   entries the server would refuse rather than let the readout claim them. ★ Keep at least
   *   one, so a very low cap leaves a working control rather than an empty slider. */
  const cappedGains = capT >= 0 && p.gains.length
    ? (p.gains.filter((g) => g <= capT).length ? p.gains.filter((g) => g <= capT)
                                               : [p.gains[0]])
    : p.gains;
  // ★ Locked = the server has a password and this session has not cleared it.
  const locked = !!p.adminSet && !p.adminOk;
  /* ★★★ WHAT THIS LISTENER CAN ACTUALLY CHANGE — and the panel now shows ONLY that.
   *  ★★★ IT USED TO SHOW EVERYTHING AND MEAN NOTHING. Bias-T, PPM, the digital AGC and direct
   *      sampling were drawn for every listener on a protected receiver, so the switches moved,
   *      the panel showed bias-T ON, and the server ignored every one of them. Stuart: "a user
   *      could turn on the Bias-T in their app although it is not going to the server but it
   *      still shows as being on ... they say locked out by admin but still look like they do
   *      stuff." A control that reports a state the radio is not in is worse than a missing one:
   *      the user believes it, and on bias-T they may believe they are powering an aerial.
   *  ★★ THIS IS THE HOUSE RULE, not a new idea — AGENTS.md: never offer a control whose every use
   *     is a no-op, and the same reasoning already hides the gain slider while the AGC owns it
   *     ("a disabled slider still reads as an offer"). Hidden, not greyed. */
  const canProtected = !locked;                      // bias-T, PPM, digital AGC, direct sampling
  /* ★★★ "AGC LOCKED" CANNOT LOCK AN AGC THAT DOES NOT EXIST. agcLocked is a flat server-wide flag
   *   with no notion of driver, and this gate wraps the WHOLE gain branch — so on a HackRF it hid
   *   all three manual stages and printed "the gain is managed by this receiver: its owner has
   *   fixed the automatic gain control on" to the owner of a radio that has no automatic gain of
   *   any kind. Every word of that sentence is false there.
   * ★★ The web client is unaffected only by accident of structure: agcLocked touches #gainAuto and
   *   #gain, and a HackRF uses neither — it has its own hrfLna/hrfVga and no AUTO button at all.
   *   This brings the panel to the same place deliberately.
   * ★ NOT extended to the HF+ or the RSP, which DO have an AGC: the server closes their manual
   *   path when locked (see ahf_control — "a lock in name only" otherwise), so hiding is right
   *   there. ★★ AND WHEN VibeAGC FOR THE HACKRF ARRIVES, this must come back: at that point the
   *   lock means something and should close LNA and VGA too, exactly as the HF+ does. Stuart,
   *   2026-08-27: "there is no hackrf agc yet." */
  /* ★★★ AND THE GAIN LOCK CLOSES IT ON EVERY RADIO, HackRF included. The HackRF exception above is
   *   about an AGC it does not have; this is about a figure the owner has fixed, which is a claim
   *   about the RADIO and true of all three. The server refuses the message, so an offered control
   *   would spring back — the same house rule, reached from the other direction. */
  /* ★★★ AN UNLOCKED ADMIN IS THE OWNER, AND THE OWNER'S OWN LOCK MUST NOT SHUT THEM OUT.
   *   Every gate below describes what a LISTENER may do — agcLocked, gainLocked and lockedRate are
   *   the owner's policy FOR VISITORS. They were applied to everybody, so after proving the admin
   *   password the panel still showed no gain, no rate and no AGC: the owner had locked themselves
   *   out of their own receiver. Stuart, 2026-09-02, on his own Xcover: "none of the gain controls
   *   or controls at all load up when i enter the admin password."
   * ★★ AND THE PANEL PROMISES OTHERWISE IN ITS OWN WORDS, three lines above the box he typed into:
   *   "Every hardware control on this receiver is set by its owner. There is nothing here for a
   *   listener to change — ENTER THE PASSWORD TO TAKE IT OVER." Taking it over is exactly what
   *   adminOk means, and nothing acted on it.
   * ★ The server agrees: adminOkFor() lets an admin socket past the same locks, so these controls
   *   are not offers that would spring back — the messages are accepted. This is the client
   *   catching up with a permission the server already grants. */
  const isAdmin      = !!p.adminOk;
  /* ★★★ MAY THIS LISTENER TOUCH THE NOTCHES AT ALL? Automatic notching means the SERVER chooses
   *  them from the tuned frequency, and it refuses a listener's request outright ("the notches are
   *  on automatic — …"). A switch the server will refuse must not be drawn as live: that is the
   *  dead control Stuart reported, and it is the same rule as "never offer a control whose every
   *  use is a no-op" (AGENTS.md).
   *  ★ An ADMIN may still set them — the refusal is aimed at listeners — so admin wins here, as it
   *    does for every other gate in this panel. */
  const notchesOurs = isAdmin || (!p.rspAutoNotch && p.rspUserNotch !== false);
  /* ★★ V12 (Stuart, 2026-11-17): ON AN SDRplay A FIXED BAND GAIN IS THE RF GAIN ONLY — "a user could set a locked RF gain
   *  and then allow the IF to either be AGC or manual" (with "All bands" it fixes the RF everywhere). The server refuses
   *  only the LNA there and holds the RF loops still, so the panel stays, minus the RF rows (rspRfFixed). */
  // ★ A locked band WITH an IF figure fixes the IF too (the server refuses it), so there the panel hides as before.
  const rspIfFixed   = isRsp && !!p.gainLocked && (p.ifGrFloorDb ?? -1) >= 0;
  const canGain      = isAdmin || ((!p.gainLocked || (isRsp && !rspIfFixed)) && (!p.agcLocked || p.radio?.driver === 'hackrf'));
  const rspRfFixed   = isRsp && !isAdmin && !!p.gainLocked;
  /* ★★ 12-15 a LOCKED RANGE fixes the rate for everybody (Stuart on the Air's RX888, not signed in: the three rate keys
   *  "dont appear to do anything", under a banner saying there was nothing for a listener to change) */
  const rangeRate    = (p.lockedCentreHz ?? 0) > 0;
  const canRate      = !rangeRate && (isAdmin || !(p.lockedRate && p.lockedRate > 0));
  /* ★ Nothing left but the password box. Then the panel does not pretend to be a control panel:
   *  it says what it is and puts the cursor where the only useful action is. */
  /* ★★★ b101 THE SERVER'S OWN LIST OF OWNER-ONLY CONTROLS (Stuart 12-03: on the RX888 a listener who was not signed in
   *  saw the AGC lit and could toggle it — the server ignored it). Each control asks for its own key; the signed-in admin
   *  is never locked. An older server (no list) keeps this panel's old rule for each (`locked`, or nothing). Such a
   *  control is GREYED, not hidden — an admin could use it, so the listener sees it is there and why it will not move
   *  ("Owner only: sign in as ADMIN"). */
  const ownSet       = p.ownerOnly ? new Set(p.ownerOnly) : null;
  const ownerLk      = (k: OwnerKey, legacy: boolean) => ownerLocked(ownSet, k, isAdmin, legacy);
  const frontLocked  = ownerLk('frontEnd', false);     // the locked range's front end (the server's sharedGate)
  const biasLocked   = ownerLk('biasT', locked);
  const ampLocked    = ownerLk('amp', locked);
  const ppmLocked    = ownerLk('ppm', locked);
  const dsLocked     = ownerLk('directSampling', locked);
  const autoDsLocked = ownerLk('autoDirectSampling', locked);
  const vagcLocked   = ownerLk('vagcMode', locked);
  const digAgcLocked = ownerLk('frontEnd', locked);   // ★ {type:'agc'} is sharedGate on the server, not adminGate
  const rateOwner    = ownerLk('sampleRate', false) || rangeRate;  // ★ the owner's rate pin, a shared dial, or a locked range
  const antLocked    = antennaOwnerLocked(ownSet, isAdmin, !!p.radio?.antennaLocked);
  const agcSetLocked = ownerLk('agcSet', false);       // ★★ b101 the owner's AGC-target lock (sdrplay)
  /** ★★ b101 a server that sends ownerOnly is b101 or later — its RSP VibeAGC aims at the AGC TARGET slider (a83e25abf). */
  const vagcAimsAtSlider = !!ownSet;
  /** ★★ b101 the owner's rate CEILING for listeners (hwinfo lockedRate), on a server that treats it as one (ownerOnly sent). */
  const rateCeil = ownSet && (p.lockedRate ?? 0) > 0 ? (p.lockedRate as number) : 0;
  const ownerTip     = ownerOnlyTip(!!p.adminSet);
  const nothingForUser = !canProtected && (!canGain || frontLocked) && (!canRate || rateOwner);
  const isRtl = !p.radio || p.radio.driver === 'rtl';

  // ★ One flat focus order over everything on the panel, claimed during render in JSX order —
  // the same pattern as the server picker, so the order is whatever is actually on screen.
  // Arrows move, Enter or Space activates, and Esc is handled by SDRScreen along with every
  // other overlay.
  //
  // ★ ANDROID ONLY, so this cannot be exercised on an iPhone: local USB hardware is an Android
  // feature. Wired for completeness rather than because it could be tested here.
  // ★ STAGE vs COMMITTED (V12 489 — src/utils/renderBank.ts): claim into `slots` while rendering; the key handler reads
  //   `slotsDone`, which only a committed render replaces.
  const slotBank = useRenderBank<() => void>();
  const slots = slotBank.stage, slotsDone = slotBank.committed;
  const [idx, setIdx] = useState(0);
  useEffect(() => { if (p.visible) setIdx(0); }, [p.visible]);

  const kb = useRef({ idx });
  kb.current = { idx };
  useRepeatingKeys(p.visible, (k: string) => {
    const n = slotsDone.current.length;
    if (!n) return;
    const i = kb.current.idx;
    if (k === 'ArrowUp' || k === 'ArrowLeft')    { setIdx(Math.max(0, i - 1)); return true; }
    if (k === 'ArrowDown' || k === 'ArrowRight') { setIdx(Math.min(n - 1, i + 1)); return true; }
    if (k === 'Enter') { slotsDone.current[i]?.(); return true; }
    // Back is passed on: SDRScreen closes the panel.
  }, NAV_REPEAT_KEYS);

  /* ★★ THE MANUAL FIELDS ARE HELD AS TEXT, not parsed on every keystroke. A half-typed "1" is
   *   not 1 MHz, and committing it would retune the radio on the way to 125. Committed on blur /
   *   submit, and on the up/down toggle, which is also where the sign is applied.
   * ★ Re-seeded whenever the stored profile changes underneath (choosing a preset, reopening the
   *   panel), so the boxes always show what is actually set. */
  const conv0 = p.converter;
  const mhzTxt = (hz: number) => hz ? String(+(hz / 1e6).toFixed(6)) : '';
  const [loTxt,   setLoTxt]   = React.useState(() => mhzTxt(Math.abs(conv0?.offsetHz ?? 0)));
  const [inLoTxt, setInLoTxt] = React.useState(() => mhzTxt(conv0?.inputLoHz ?? 0));
  const [inHiTxt, setInHiTxt] = React.useState(() => mhzTxt(conv0?.inputHiHz ?? 0));
  const convSig = conv0 ? `${conv0.id}|${conv0.offsetHz}|${conv0.inputLoHz}|${conv0.inputHiHz}` : '';
  const lastSig = React.useRef(convSig);
  React.useEffect(() => {
    if (lastSig.current === convSig) return;
    lastSig.current = convSig;
    setLoTxt(mhzTxt(Math.abs(conv0?.offsetHz ?? 0)));
    setInLoTxt(mhzTxt(conv0?.inputLoHz ?? 0));
    setInHiTxt(mhzTxt(conv0?.inputHiHz ?? 0));
  }, [convSig]);

  /** Fold the three typed boxes into the stored profile. `dir` overrides the current direction
   *  (the up/down control commits through here so one function owns the sign). */
  const commitConv = (dir?: 'up' | 'down') => {
    const c = p.converter; if (!c || !p.onConverter) return;
    const mhz = (t: string) => { const v = parseFloat(t); return isFinite(v) ? Math.abs(v) : 0; };
    const down = dir ? dir === 'down' : c.offsetHz > 0;
    const lo = Math.round(mhz(inLoTxt) * 1e6);
    const hi = Math.round(mhz(inHiTxt) * 1e6);
    p.onConverter({
      ...c, id: 'custom', label: 'Manual',
      offsetHz: (down ? 1 : -1) * Math.round(mhz(loTxt) * 1e6),
      // ★ hi <= lo means "declares nothing", which displayRange takes at its word and only
      //   shifts. So clearing the boxes is a real answer, not an error to reject.
      inputLoHz: hi > lo ? lo : 0,
      inputHiHz: hi > lo ? hi : 0,
    });
  };

  const slot = (run: () => void) => {
    const i = slots.current.length;
    // ★★ V12 + ASK BEFORE TUNING (11.0.10 merge): the touch shield over the locked panel does not stop a pad or key —
    //    Enter runs the slot directly. Every slot is inside the locked block, so while locked Enter nudges (chat key and
    //    banner flash) exactly as a touch does, instead of moving a control the client would then drop silently.
    slots.current.push(p.askLocked ? () => p.onAskLockedTouch?.() : run);
    return idx === i;
  };
  /** ★★★ b101 a pad / key slot on an owner-locked control: it still takes its place in the order (the ring shows where
   *  the highlight is), and Enter does nothing — the same as a touch on the greyed control. */
  const noSlot = (_run: () => void) => slot(() => {});
  const slotIf = (lk: boolean) => (lk ? noSlot : slot);
  const gslot = slotIf(frontLocked);
  /* ★★★ beta97 THE BODY ALONE, INLINE (Stuart, build 587: "gain controls bring up the main menu instead") — the map TUNE card's
   *  ⌄ draws these same controls in place, never this sheet over the map. `visible` stays false there, so the panel's own
   *  keys stay off (the card is the pad's scope). */
  const body = (
    <>
          {/* ★ The lock notice goes FIRST, before any control — it explains the whole panel,
              and finding it underneath the thing it applies to would be no use. */}
          {p.adminSet && (
            <View style={[styles.adminCard, p.adminOk && styles.adminCardOk]}>
              <Text style={styles.adminTitle}>
                {p.adminOk ? 'UNLOCKED' : 'PROTECTED BY THE OWNER'}
              </Text>
              <Text style={styles.note}>
                {p.adminOk
                  ? 'Full settings are unlocked for this session.'
                  /* ★★ SAY WHAT IS LEFT, TRUTHFULLY. The old line always promised "Gain, sample
                     rate and tuning stay open" — which is a lie on a receiver whose owner has
                     also fixed the AGC and pinned the rate, and that is exactly the receiver
                     where a listener finds nothing to do and no explanation. */
                  : p.icom
                    /* ★ An Icom's split is the server's own (decision 6): tuning follows the owner lock, the RF
                       settings are admin-only unless opened. Say exactly which applies here. */
                    ? (icomMayTune(p.icom, false)
                        ? (icomMayRf(p.icom, false) ? 'The owner lets listeners tune this radio and change its RF settings.'
                                                    : 'You can tune this radio. Its RF settings (ATT, preamp, AGC, RF gain, NB, NR, ANF) are the owner\u2019s.')
                        : 'Listeners follow this radio \u2014 the owner tunes it. Enter the password to take it over.')
                  : nothingForUser
                    ? 'Every hardware control on this receiver is set by its owner. There is '
                      + 'nothing here for a listener to change — enter the password to take it over.'
                    : 'Bias-T, frequency correction and direct sampling are locked on this receiver.'
                      + (canGain ? (canRate ? ' Gain, sample rate and tuning stay open.'
                                            : ' Gain and tuning stay open.')
                                 : (canRate ? ' Sample rate and tuning stay open.'
                                            : ' Tuning stays open.'))}
              </Text>
              {!p.adminOk && (
                <Animated.View style={[styles.adminRow, { transform: [{ translateX: shakeX }] }]}>
                  <TextInput
                    value={adminPw} onChangeText={setAdminPw}
                    placeholder="Admin password" placeholderTextColor={gt.ink.textFaint}
                    secureTextEntry autoCapitalize="none" autoCorrect={false}
                    /* ★ When the password is the ONLY thing on the panel, put the cursor in it.
                       Stuart: "it should immediately ask for the admin password". Never focus it
                       otherwise — a keyboard covering a panel somebody opened to move the gain is
                       an obstacle, not a shortcut. */
                    autoFocus={nothingForUser}
                    onSubmitEditing={() => { p.onAdminUnlock?.(adminPw); setAdminPw(''); }}
                    returnKeyType="go"
                    style={[styles.adminInput,
                            p.adminRefused && !p.adminOk && styles.adminInputBad]} />
                  <TouchableOpacity style={styles.adminBtn}
                    onPress={() => { p.onAdminUnlock?.(adminPw); setAdminPw(''); }}>
                    <Text style={styles.adminBtnTxt}>UNLOCK</Text>
                  </TouchableOpacity>
                </Animated.View>
              )}
              {p.adminRefused && !p.adminOk && (
                <Text style={[styles.note, styles.noteBad]}>
                  {p.adminFailReason === 'unreachable'
                    ? '\u26A0  Could not reach the receiver to check that password. Try again.'
                    : p.adminFailReason === 'wrong'
                      ? '\u26A0  That password was not accepted. Check it and try again.'
                      : 'That control is locked. Enter the owner\u2019s password to use it.'}
                </Text>
              )}
            </View>
          )}
          {/* ★★★ ASK BEFORE TUNING (docs/TUNING-ETIQUETTE.md, Stuart 2026-10-21: "lock gain too"). On a shared tuner
              every control in this panel changes what EVERYBODY hears, so while the server says this listener has not
              been let in, the panel is dimmed and a touch nudges (the chat key and the banner flash) instead of
              acting. The password card above stays live — an admin is never locked. The server refuses these too. */}
          {p.askLocked && (
            <View style={styles.adminCard}>
              <Text style={styles.adminTitle}>ASK BEFORE TUNING</Text>
              <Text style={styles.note}>
                Other people are listening to this shared tuner, and these settings change what they hear. They stay
                dimmed until you have asked in the chat — a yes, or no answer within 15 seconds, lets you in.
              </Text>
            </View>
          )}
          <View style={p.askLocked ? { opacity: 0.35 } : undefined}>
          {/* nav-skip: a touch-only shield, not a control — pad Enter on a locked slot nudges instead (see slot()). */}
          {p.askLocked && (
            <Pressable style={[StyleSheet.absoluteFill, { zIndex: 9 }]} onPressIn={p.onAskLockedTouch}
              accessibilityRole="button" accessibilityLabel="Receiver settings locked"
              accessibilityHint="Ask in the chat before changing them — other people are listening" />
          )}
          {/* ★★★ AN ICOM DRAWS ITS OWN CONTROLS AND NOTHING ELSE. Everything below this branch is an IQ radio's
              (gain table, VibeAGC, IF ladder, rate, bias-T, ppm, direct sampling, the RSP/HF+/Airspy/HackRF stages)
              — none of it exists on a transceiver that hands us demodulated audio, and an inert copy would teach
              the owner the FEATURE is broken (AGENTS.md). "Else means dongle": this test comes FIRST. */}
          {p.icom ? (
            <IcomSection icom={p.icom} admin={!!p.adminOk} onControl={p.onIcomControl} slot={slot}
                         styles={styles} K={K}
                         setup={p.adminOk && p.icomSetup
                           ? <IcomSetupCard icom={p.icom} styles={styles} K={K} {...p.icomSetup} /> : null} />
          ) : (<>
          {/* ★★ GAIN IS NOT ONE CONTROL ACROSS RADIOS. A dongle has a tuner gain TABLE; an
              HF+ has an AGC, an attenuator in 6 dB steps and a preamp, and no table at all —
              so the slider was drawing an empty/meaningless scale while the controls that do
              work were missing entirely. */}
          {/* ★★ AND THE GAIN GOES WITH THEM when the owner has FORCED the AGC on. The server
                 refuses a gain from a listener then — the same "every use is a no-op" test — so
                 the slider is hidden rather than left to move and snap back. The line below says
                 why, because a missing gain control with no explanation reads as a fault. */}
          {/* ★★ AND SAY WHICH OF THE TWO IT IS. A fixed gain and a locked AGC are different facts
                 about the radio — one is a figure the owner chose, the other is a loop they trust
                 — and telling a listener "the automatic gain control is on" about a receiver whose
                 gain is simply pinned is the same class of wrong sentence as printing it on a
                 HackRF, which is the note this branch already carries. */}
          {!canGain && (
            <Text style={[styles.note, { marginTop: 12 }]}>
              {p.gainLocked
                ? 'The gain is fixed on this band: its owner has set it and it is the same for '
                  + 'everybody listening. Tune elsewhere and the controls come back if they are '
                  + 'free there.'
                : 'The gain is managed by this receiver: its owner has fixed the automatic gain '
                  + 'control on, so it is the same for everybody listening.'}
              {/* ★ And WHICH automatic gain, on an SDRplay — the owner's AGC choice, read-only (2026-10-30). */}
              {p.radio?.driver === 'sdrplay' && typeof p.radio?.vagcMode === 'number'
                ? `\nAGC: ${vagcChoiceText(p.radio.vagcMode, !!p.radio.vagcAuto)}.` : ''}
            </Text>
          )}
          {/* ★★★ AND THIS IS HOW THE GAIN GETS SET IN THE FIRST PLACE. Stuart: "all controls should
              be present for admin users as that is how the initial gain is set for non AGC
              servers." So the admin's access here is not a courtesy override on a locked
              receiver — on a server with no AGC it is the ONLY way the owner picks the figure
              every listener then gets. A lock that shut the owner out shut out the only person
              who could set the thing being locked.
              ★ The note says who else is affected and stops there. An earlier draft called this
                "your override, not a change to the receiver's settings" — which would be a claim
                about persistence I have not verified, and is plainly wrong if this is where the
                resting gain comes from. */}
          {isAdmin && (p.gainLocked || p.agcLocked) && (
            <Text style={[styles.note, { marginTop: 12 }]}>
              Unlocked as the owner — these controls are yours to set. Everybody else listening
              sees the figure you leave here, and cannot change it.
            </Text>
          )}
          {/* ★★★ b101 ON A LOCKED RANGE THE FRONT END IS THE OWNER'S (the server's sharedGate): greyed, never hidden, with
              the reason — every gain, AGC and per-radio control below. The RX888's VibeAGC switch was live here. */}
          {canGain && frontLocked && (
            <Text style={[styles.note, { marginTop: 12 }]}>
              {ownerTip}. On this shared receiver the gain and the AGC are set by its owner for everybody listening.
            </Text>
          )}
          <View pointerEvents={frontLocked ? 'none' : 'auto'} style={frontLocked ? { opacity: 0.45 } : undefined}
                accessibilityState={frontLocked ? { disabled: true } : undefined}>
          {canGain && (isAhf ? (
            <>
              <Text style={styles.section}>GAIN — {p.radio?.model || 'Airspy HF+'}</Text>
              <View style={styles.toggleRow}>
                <Text style={styles.toggleLabel}>Automatic gain (AGC)</Text>
                <Switch value={!!p.ahfAgc} onValueChange={(v) => p.onAhfAgc?.(v)}
                  trackColor={{ true: K.abtn, false: '#444' }} thumbColor={p.ahfAgc ? K.gold : '#ccc'} />
              </View>
              <Text style={styles.note}>
                The radio's own AGC, and the right answer for most listening. Turn it off to set
                the attenuator by hand.
              </Text>

              {p.radio?.agcThreshold && (
                <>
                  <Text style={styles.section}>AGC THRESHOLD</Text>
                  <Seg slot={gslot} options={[false, true]} value={!!p.ahfAgcHigh}
                       onChange={(v) => p.onAhfAgcThreshold?.(v)}
                       fmt={(v) => (v ? 'High' : 'Low')} />
                  <Text style={styles.note}>
                    Tells the AGC to tolerate 3 dB more signal before it steps the attenuator, so
                    High is the MORE sensitive setting — Airspy recommend it for marginal signals
                    next to very strong blockers. ★ Measured to have no audible effect above
                    60 MHz — the API accepts it and the radio ignores it there.
                  </Text>
                </>
              )}

              {/* ATTENUATOR — a SLIDER, like every other gain control in the app. It is a
                  continuous quantity you sweep while watching the noise floor, not something
                  you step to a known number, and steppers make that a chore.
                  ★ Ignored by the hardware while the AGC is on, so say so rather than let
                  someone drag a control that is being overridden. */}
              <Text style={styles.section}>ATTENUATOR</Text>
              <View style={styles.sliderRow}>
                <Text style={styles.sliderEnd}>0</Text>
                <Slider
                  style={{ flex: 1, height: 40 }}
                  minimumValue={0}
                  maximumValue={(p.radio?.attSteps ?? 9) - 1}
                  step={1}
                  value={p.ahfAtt ?? 0}
                  onValueChange={(v) => p.onAhfAtt?.(Math.round(v))}
                  minimumTrackTintColor={K.fill}
                  maximumTrackTintColor="#444"
                  thumbTintColor={K.gold}
                />
                <Text style={styles.sliderEnd}>
                  {((p.radio?.attSteps ?? 9) - 1) * (p.radio?.attStepDb ?? 6)}
                </Text>
              </View>
              {/* ★ Never quote a dB figure the radio is not applying. While the AGC is on it owns
                  the front end and libairspyhf offers no getter to read back what it chose, so the
                  last manual value would sit here looking like it was in effect. */}
              <Text style={styles.stepVal}>
                {p.ahfAgc ? 'set by AGC' : `${(p.ahfAtt ?? 0) * (p.radio?.attStepDb ?? 6)} dB`}
              </Text>
              <Text style={styles.note}>
                {p.ahfAgc
                  ? 'The AGC is on, so the radio is setting this itself — turn AGC off to use it.'
                  : `0–${((p.radio?.attSteps ?? 9) - 1) * (p.radio?.attStepDb ?? 6)} dB in ${p.radio?.attStepDb ?? 6} dB steps. On an HF+ the useful range is attenuation, not gain.`}
              </Text>

              {/* ★★★ "+6 dB preamp" WAS THE WRONG STORY. Airspy's own documentation: the preamp
                  option "might be misleading, and should probably be renamed postamp. It has the
                  same effect on the noise figure and the linearity as a preamp, but acts on the
                  BACK-END (ADC + Digital/DSP post processing)... turn the preamp option off to get
                  an extra 12 dB of dynamic range by scrapping the quantization noise margin."
                  ★ So it is not free gain, it is a dynamic-range trade — and OFF is the better
                  default on any real antenna. Stuart measured the same thing independently: on VHF
                  the preamp HALVED the RDS constellation. Naming a control after what it does to
                  YOUR signal beats naming it after the number in the datasheet. */}
              {p.radio?.hfLna && (
                <>
                  <View style={styles.toggleRow}>
                    <Text style={styles.toggleLabel}>Preamp</Text>
                    <Switch value={!!p.ahfLna} onValueChange={(v) => p.onAhfLna?.(v)}
                      trackColor={{ true: K.abtn, false: '#444' }} thumbColor={p.ahfLna ? K.gold : '#ccc'} />
                  </View>
                  <Text style={styles.note}>
                    Airspy call this one misleading: it acts on the ADC and DSP back end, not the
                    antenna. Leaving it OFF buys about 12 dB of dynamic range. Turn it on only on a
                    quiet band chasing something weak.
                  </Text>
                </>
              )}
            </>
          ) : isRsp ? (
            <>
              {/* ★★★ AN RSP'S GAIN IS TWO CONTROLS, NOT ONE. LNA STATE sets the RF front end —
                  where overload actually happens — and IF GAIN REDUCTION sets what follows it.
                  A dongle's single gain slider cannot express that, which is why this panel
                  said "RSP1B Controls" and then offered a control the radio does not have.
                  Ported from the web client's rspCtls, which is the reference: the two clients
                  should offer the same radio the same things. */}
              <Text style={styles.section}>GAIN — {p.radio?.model || 'SDRplay RSP'}</Text>
              {/* ★★★ THE FIGURES BELOW HAVE STOPPED BEING READINGS. The server sets `gainStuck`
                  when its own gain writes stop landing, which freezes every API-sourced number
                  here at whatever it last said. Offered as a TAP, never done automatically: the
                  freeze is often inaudible (it froze on Stuart's RSP1A and left the signal
                  perfectly clean), and the reset breaks everyone's audio for a moment.
                  ★ Mirrors the web client's chip — same words, same rule, so an owner who has
                    seen one recognises the other. */}
              {p.rspGainStuck && (
                <TouchableOpacity style={styles.adminBtn} onPress={() => p.onRspAgcRestart?.()}>
                  <Text style={styles.adminBtnTxt}>
                    SDRPLAY GAIN API FAILURE — TAP TO RESET (MAY CAUSE AN AUDIO DROP)
                  </Text>
                </TouchableOpacity>
              )}
              {/* ★★ WHAT THE RADIO IS DOING, not what the sliders were last set to. The API
                  computes total system gain itself, and under AGC the IF reduction is the AGC's
                  to move — so a slider reading would be a lie while this is the truth. */}
              <View style={styles.toggleRow}>
                <Text style={styles.toggleLabel}>System gain</Text>
                <Text style={[styles.stepVal, p.rspOverload ? styles.valBad : null]}>
                  {/* ★★★ ZERO — AND NEGATIVE — IS A READING, NOT A MISSING READING. This tested
                      `> 0` and drew a dash otherwise. On an RSP at medium wave the LNA states are
                      ATTENUATORS, so a total system gain of 0.4 dB, or well below zero, is the
                      honest truth about the front end. Measured on Stuart's RSP1A at 648 kHz,
                      2026-09-13: −13.6 dB, which this panel would have shown as "—" while the web
                      client printed the number. The web client fixed exactly this; the app kept it.
                      ★ −999 is the server's "cannot read it" sentinel — the ONLY value that is a
                        dash. See systemGainDb() in sdrplay_source.cpp. */}
                  {p.rspOverload ? 'OVERLOAD'
                    : p.rspSettling ? 'settling…'
                    : (p.rspSysGain ?? -999) > -998 ? `${(p.rspSysGain ?? 0).toFixed(1)} dB` : '—'}
                </Text>
              </View>
              {/* ★★★ WHAT THE AGC IS DOING, AND WHETHER IT HAS STUCK (2026-10-30). Stuart: "do we get to see a
                  readout of what the AGC is doing for both the RF and IF so I can see if it is working or got
                  stuck". VibeAGC's state and why, the ADC peak against its target and gain writes in the last
                  minute — or which AGC is running instead. Amber with the reason when it has stuck; latched, so it
                  never flickers on a healthy radio (src/services/rspAgcReadout.ts). The same RF/IF figures ride
                  the main screen's status line. */}
              {!!p.rspAgcLine && (
                <Text style={[styles.agcLine, p.rspAgcWarn ? styles.agcLineWarn : null]}>
                  {p.rspAgcLine}{p.rspAgcWarn && p.rspAgcWhy ? `\n${p.rspAgcWhy}` : ''}
                </Text>
              )}
              {/* ★★★ WHICH AGC RUNS THIS RADIO — the owner's choice, live (2026-10-30). Stuart, on his unlocked RSP1A
                  with VibeAGC running: "i assume this isnt vibeagc" / "no option for it here either" — it was only on
                  the setup page. AUTO = VibeAGC with the OpenRSP driver, the SDRplay's own with the official API; the
                  note says which. Owner-only, the bias-T gate (canProtected; the server's adminGate refuses anyone
                  else) — a listener sees the choice in words. Drawn only when the server reports radio.vagcMode. */}
              {typeof p.radio?.vagcMode === 'number' && (p.onRspVagcMode ? (
                <>
                  <Text style={styles.section}>AGC{vagcLocked ? ` — ${ownerTip}` : ''}</Text>
                  {/* ★★★ b101 greyed for a listener (was the choice in words only) — the owner's, the server's adminGate */}
                  <Seg slot={slotIf(frontLocked || vagcLocked)} options={VAGC_KEYS.map((k) => k.mode)} value={p.radio.vagcMode}
                       disabled={() => vagcLocked}
                       onChange={(m) => { if (!vagcLocked) p.onRspVagcMode?.(m); }}
                       fmt={(m) => VAGC_KEYS.find((k) => k.mode === m)?.label ?? String(m)} />
                  <Text style={styles.note}>
                    {vagcAutoNote(p.radio.vagcMode, !!p.radio.vagcAuto)
                      ? `AUTO ${vagcAutoNote(p.radio.vagcMode, !!p.radio.vagcAuto)}. ` : ''}
                    VibeAGC is VibeSDR's own gain control for both stages; SDRPLAY is the radio's own IF AGC, with
                    RF AGC stepping the LNA. Switches live, for everybody listening.
                  </Text>
                </>
              ) : (
                <View style={styles.toggleRow}>
                  <Text style={styles.toggleLabel}>AGC</Text>
                  <Text style={styles.stepVal}>{vagcChoiceText(p.radio.vagcMode, !!p.radio.vagcAuto)}</Text>
                </View>
              ))}
              {/* ★ The radio raises OVERLOAD itself when its ADC clips — no inference from the
                  spectrum, unlike a dongle. It is also the thing that destroys RDS, so it is
                  worth shouting about rather than burying. */}
              <Text style={styles.note}>
                RF overload is what kills RDS on this radio. If OVERLOAD shows, drop the LNA
                state (more reduction) before touching anything else.
              </Text>

              {rspRfFixed ? (
                <>
                  <Text style={styles.section}>RF GAIN (LNA STATE)</Text>
                  <Text style={styles.note}>
                    Fixed by the owner on this band, at {(p.rspLna ?? 0)} / {Math.max(0, lnaTop)}: the same for everybody
                    listening. The IF below is yours, on AGC or by hand.
                  </Text>
                </>
              ) : (<>
              <Text style={styles.section}>RF GAIN (LNA STATE)</Text>
              <View style={styles.stepperRow}>
                <TouchableOpacity style={styles.stepBtn}
                  onPress={() => p.onRspLna?.(Math.max(0, (p.rspLna ?? 0) - 1))}>
                  <Text style={styles.stepBtnTxt}>−</Text></TouchableOpacity>
                <Text style={styles.stepVal}>
                  {(p.rspLna ?? 0)} / {Math.max(0, lnaTop)}
                </Text>
                <TouchableOpacity style={styles.stepBtn}
                  onPress={() => p.onRspLna?.(Math.min(lnaTop, (p.rspLna ?? 0) + 1))}>
                  <Text style={styles.stepBtnTxt}>+</Text></TouchableOpacity>
              </View>
              <Text style={styles.note}>0 = most RF gain. Higher states attenuate the front end.</Text>
              </>)}

              <View style={styles.toggleRow}>
                {/* ★ "IF AGC · VibeAGC" — which loop holds the IF while it is automatic (2026-10-30). */}
                <Text style={styles.toggleLabel}>
                  IF AGC{p.rspIfAgc !== false && (p.rspVagcRunning !== undefined || typeof p.radio?.vagcMode === 'number')
                    ? ` · ${vagcIfOwner(!!p.rspVagcRunning)}` : ''}
                </Text>
                <Switch value={p.rspIfAgc !== false} onValueChange={(v) => p.onRspIfAgc?.(v)}
                  trackColor={{ true: K.abtn, false: '#444' }} thumbColor={p.rspIfAgc !== false ? K.gold : '#ccc'} />
              </View>

              {/* ★★★ AND THE RF AGC, WHICH THIS PANEL HAD NO IDEA EXISTED. It is our own loop: it
                  watches where the radio's IF AGC settles and steps the LNA to keep it in its
                  comfortable range.
                  ★ It belongs NEXT TO the IF one, exactly as in the web client, because an owner
                    reading "IF AGC: AUTO" reasonably assumes that is the whole of the automatic
                    gain — and then cannot explain why the RF gain is moving too. */}
              {p.onRspRfAgc && !rspRfFixed && (
                <>
                  <View style={styles.toggleRow}>
                    <Text style={styles.toggleLabel}>
                      RF AGC{p.rspIfAgc !== false && p.rspRfAgc !== false && p.rspVagcRunning ? ' · VibeAGC' : ''}
                    </Text>
                    <Switch value={p.rspRfAgc !== false} onValueChange={(v) => p.onRspRfAgc?.(v)}
                      trackColor={{ true: K.abtn, false: '#444' }} thumbColor={p.rspRfAgc !== false ? K.gold : '#ccc'} />
                  </View>
                  {/* ★ Both arrangements, because which one runs depends on the driver: VibeAGC (on by
                      default with OpenRSP) owns the LNA AND the IF; otherwise this steps the LNA from where
                      the radio's own IF AGC settles. The line under SYSTEM GAIN says which is running. */}
                  <Text style={styles.note}>
                    Lets the AGC move the LNA too. With VibeAGC it is one loop for both stages; otherwise
                    it steps the LNA from where the radio's own IF AGC settles. The line under System gain
                    says which is running.
                  </Text>
                </>
              )}

              {/* ★★★ THE AGC TARGET — declared in this panel's props since it was written and
                  RENDERED NOWHERE. `rspAgcSet`/`onRspAgcSet` were used zero times in the body:
                  written and never read, so the control existed in the contract and not on screen.
                  ★ It is a TARGET, not a limit: −60 aims for a quiet output and so applies LESS
                    gain, −20 aims loud and applies more. Easy to get backwards — it has been.
                  ★ The server MOVES it on its own (DAB drops it to −40 for OFDM headroom), so the
                    value shown is the live one from rspstat, never a remembered slider position. */}
              {/* ★★★ UNDER VibeAGC: ITS OWN TARGET, READ-ONLY (2026-10-30). The slider is the SDRplay AGC's set point,
                  which drives a loop VibeAGC keeps switched off; VibeAGC's targets are per band, tuned on air, and have
                  no setter — so the row says what it holds and who sets it, rather than offering a dead slider. */}
              {/* ★★ b101 (a83e25abf / b287ba59b, Stuart 12-01: "logged in as admin I can't control the target to lower the
                  gain") VibeAGC NOW AIMS AT THIS SLIDER (−30 dBFS unset), so on a server that does (one that sends
                  ownerOnly — b101 on) it is live under VibeAGC too, and greyed with the reason only when the owner locks it
                  (ownerOnly agcSet). An older server's VibeAGC has no setter: the read-only row as before. */}
              {p.rspIfAgc !== false && p.rspVagcRunning && !vagcAimsAtSlider && (
                <View style={styles.toggleRow}>
                  <Text style={styles.toggleLabel}>AGC target</Text>
                  <Text style={styles.stepVal}>{vagcTargetText(p.rspVagcTgt)}</Text>
                </View>
              )}
              {p.onRspAgcSet && p.rspIfAgc !== false && (!p.rspVagcRunning || vagcAimsAtSlider) && (
                <>
                  <Text style={styles.section}>AGC TARGET{p.rspVagcRunning ? ' · VIBEAGC' : ''}</Text>
                  <View style={[styles.stepperRow, agcSetLocked && { opacity: 0.45 }]} pointerEvents={agcSetLocked ? 'none' : 'auto'}
                        accessibilityState={agcSetLocked ? { disabled: true } : undefined}>
                    <Slider style={{ flex: 1 }}
                            minimumValue={-72} maximumValue={-10} step={1} disabled={agcSetLocked}
                            value={Math.max(-72, Math.min(-10, p.rspAgcSet ?? -30))}
                            onSlidingComplete={(v: number) => p.onRspAgcSet?.(Math.round(v))}
                            minimumTrackTintColor={K.fill} maximumTrackTintColor="#555" thumbTintColor={K.gold} />
                    <Text style={styles.stepVal}>{p.rspAgcSet ?? -30} dBfs</Text>
                  </View>
                  <Text style={styles.note}>
                    {p.rspVagcRunning
                      ? `What VibeAGC aims the signal level at${typeof p.rspVagcTgt === 'number' ? ` (holding ${vagcTargetText(p.rspVagcTgt, true)} now)` : ''}. Lower = quieter output and less gain.`
                      : 'What the IF AGC aims the signal level at. Lower = quieter output and less gain.'}
                    {agcSetLocked ? ` ${ownerTip}.` : ''}
                  </Text>
                </>
              )}

              {/* ★ Hidden, not greyed, while the AGC owns it — a disabled slider still reads as
                  an offer, and the same rule removed the HF+'s rate picker. */}
              {p.rspIfAgc === false && (
                <>
                  <Text style={styles.section}>IF GAIN REDUCTION</Text>
                  <View style={styles.stepperRow}>
                    <Slider style={{ flex: 1 }}
                            minimumValue={ifGrFloor} maximumValue={p.radio?.ifGrMax ?? 59}
                            step={1} value={Math.max(ifGrFloor, p.rspIfGr ?? 40)}
                            onSlidingComplete={(v: number) => p.onRspIfGr?.(Math.round(v))}
                            minimumTrackTintColor={K.fill} maximumTrackTintColor="#555" thumbTintColor={K.gold} />
                    <Text style={styles.stepVal}>{p.rspIfGr ?? 40} dB</Text>
                  </View>
                  <Text style={styles.note}>
                    More reduction = less gain.
                    {(p.ifGrFloorDb ?? -1) >= 0
                      ? ` The owner requires at least ${ifGrFloor} dB of reduction on this band.` : ''}
                  </Text>
                </>
              )}

              {(p.radio?.rfNotch || p.radio?.dabNotch || p.radio?.biasT) && (
                <>
                  <Text style={styles.section}>
                    FILTERS{!notchesOurs ? ' · AUTO' : ''}
                  </Text>
                  {/* ★★★ WHO OWNS THESE, AND SAY SO. With automatic notching on, the SERVER picks
                      the notches from the tuned frequency and REFUSES a listener's request — "the
                      notches are on automatic — …". This panel used to draw them as live switches
                      anyway: you flipped one, the radio ignored it, the switch sprang back, and
                      nothing explained why. Stuart, 2026-09-13: "the controls just appear dead."
                      ★ Disabled and dimmed rather than HIDDEN, following the web client: "a
                        listener who cannot find bias-T concludes the app lacks it; one who sees it
                        greyed with a reason understands the operator made a choice." The state is
                        still worth showing — what the notches ARE doing is useful even when they
                        are not yours to move.
                      ★ Still live for an admin: the refusal is aimed at listeners. */}
                  {!notchesOurs && (
                    <Text style={styles.note}>
                      Automatic — this receiver chooses its notches from the tuned frequency. You
                      can see what they are set to, but only the operator can change them.
                    </Text>
                  )}
                  {/* ★ 12-13 AUTO, first in the row like the web menu's key: the way back after a manual flip
                      (which switches AUTO off). Owner-only on the server, so greyed for a listener. */}
                  {isRsp && (p.radio?.rfNotch || p.radio?.dabNotch) && p.onRspAutoNotch && (() => {
                    const autoLk = ownerLk('autoNotch', !isAdmin);
                    // ★ a pad or key reaches it too (the 24 MHz reference row's pattern): Enter flips it, the row carries the ring
                    const on = slotIf(frontLocked || autoLk)(() => p.onRspAutoNotch?.(!p.rspAutoNotch));
                    return (
                      <View style={[styles.toggleRow, autoLk ? { opacity: 0.45 } : null, on && kbNav && { borderColor: focusC.ring, borderWidth: 2, borderRadius: 8 }]}>
                        <Text style={styles.toggleLabel}>Automatic notches</Text>
                        {/* nav-registered: the row above is this switch's slot (Enter toggles), ring on the row */}
                        <Switch value={!!p.rspAutoNotch} disabled={autoLk}
                          onValueChange={(v) => p.onRspAutoNotch?.(v)}
                          trackColor={{ true: K.abtn, false: '#444' }} thumbColor={p.rspAutoNotch ? K.gold : '#ccc'} />
                      </View>
                    );
                  })()}
                  {p.radio?.rfNotch && (
                    <View style={[styles.toggleRow, notchesOurs ? null : { opacity: 0.45 }]}>
                      {/* ★★ RF, not FM: the RSP's broadcast notch covers MW AND FM (the call has
                          always been setRfNotch). Labelling it FM told anyone with MW breakthrough
                          there was nothing here for them. */}
                      <Text style={styles.toggleLabel}>RF notch (MW/FM)</Text>
                      <Switch value={!!p.rspRfNotch} disabled={!notchesOurs}
                        onValueChange={(v) => p.onRspRfNotch?.(v)}
                        trackColor={{ true: K.abtn, false: '#444' }} thumbColor={p.rspRfNotch ? K.gold : '#ccc'} />
                    </View>
                  )}
                  {p.radio?.dabNotch && (
                    <View style={[styles.toggleRow, notchesOurs ? null : { opacity: 0.45 }]}>
                      <Text style={styles.toggleLabel}>DAB notch</Text>
                      <Switch value={!!p.rspDabNotch} disabled={!notchesOurs}
                        onValueChange={(v) => p.onRspDabNotch?.(v)}
                        trackColor={{ true: K.abtn, false: '#444' }} thumbColor={p.rspDabNotch ? K.gold : '#ccc'} />
                    </View>
                  )}
                  <Text style={styles.note}>
                    A notch is wanted ON elsewhere in the spectrum, where a strong local
                    transmitter is what overloads the front end — and OFF when that band is what
                    you came to hear.
                  </Text>
                  {/* ★ The Duo's AM broadcast notch — a third filter, on the Hi-Z port. */}
                  {p.radio?.amNotch && (
                    <View style={[styles.toggleRow, notchesOurs ? null : { opacity: 0.45 }]}>
                      <Text style={styles.toggleLabel}>AM notch (Hi-Z)</Text>
                      <Switch value={!!p.radio?.amNotchOn} disabled={!notchesOurs}
                        onValueChange={(v) => p.onRspAmNotch?.(v)}
                        trackColor={{ true: K.abtn, false: '#444' }} thumbColor={p.radio?.amNotchOn ? K.gold : '#ccc'} />
                    </View>
                  )}
                </>
              )}
              {/* ★★★ THE AERIAL. GitHub #29 — an RSPdx-R2 owner: "Didn't find the antenna switch
                  either in the admin panel, either in the receiver panel. Even when logged in."
                  ★★ DRAWN FROM THE RADIO'S OWN LIST and nothing else, so a single-socket RSP1
                     shows nothing here at all. The names are the ones printed on the case.
                  ★ Locked = the owner has fixed the aerial; shown, greyed, with the reason, rather
                    than hidden — a listener who cannot see it cannot know why the HF port is not
                    an option. */}
              {!!p.radio?.antennas?.length && (
                <>
                  <Text style={styles.section}>ANTENNA</Text>
                  {/* ★ Greyed and inert rather than given a `disabled` prop: Seg has none, and
                      adding one to a component five other panels share — to fix a control nobody
                      here can test — is a change with a wider blast radius than the feature. The
                      notch rows above grey out the same way. */}
                  <View pointerEvents={antLocked ? 'none' : 'auto'}
                        style={antLocked ? { opacity: 0.45 } : null}>
                    {/* ★★ b101 named or covered → one aerial per line, as the menu and the web client draw it. */}
                    {useAerialList(portNamesFrom(p.radio.antennaNames), p.radio.antennas) ? (
                      <View style={{ gap: 6 }}>
                        {aerialRows(p.radio.antennas, portNamesFrom(p.radio.antennaNames), coverageFrom(p.radio.antennaPorts),
                                    p.antennaFreqHz ?? 0, p.radio.antenna ?? p.radio.antennas[0]).map((r) => {
                          const status = aerialStatus(r);
                          const on = gslot(() => p.onRspAntenna?.(r.port));
                          return (
                            <TouchableOpacity key={r.port} onPress={() => p.onRspAntenna?.(r.port)}
                              accessibilityRole="button" accessibilityState={{ selected: r.inUse }}
                              accessibilityLabel={`${portLabel(r.port, portNamesFrom(p.radio?.antennaNames))}${r.range ? `, ${r.range}` : ''}${status ? `, ${status}` : ''}`}
                              style={[styles.seg, r.inUse && styles.segActive, r.outside && { opacity: r.inUse ? 0.8 : 0.5 },
                                      on && kbNav && { borderColor: focusC.ring, borderWidth: 2 },
                                      { flexDirection: 'row', alignItems: 'center', gap: 10, alignSelf: 'stretch', paddingVertical: 8 }]}>
                              <View style={{ flex: 1, minWidth: 0 }}>
                                <Text style={[styles.segTxt, r.inUse && styles.segTxtActive]}>{r.name || r.port}</Text>
                                {(!!r.range || !!status) && (
                                  <Text style={[styles.segSub, r.inUse && styles.segSubActive, { textAlign: 'left', fontSize: 10 }]}>
                                    {[r.range, status].filter(Boolean).join(' · ')}
                                  </Text>
                                )}
                              </View>
                              {!!r.name && <Text style={[styles.segTxt, r.inUse && styles.segTxtActive, { opacity: 0.8 }]}>{r.port}</Text>}
                            </TouchableOpacity>
                          );
                        })}
                      </View>
                    ) : (
                    <Seg slot={gslot}
                      options={p.radio.antennas}
                      value={p.radio.antenna ?? p.radio.antennas[0]}
                      onChange={(v) => p.onRspAntenna?.(String(v))}
                      fmt={(v) => portLabel(String(v), portNamesFrom(p.radio?.antennaNames))} />
                    )}
                  </View>
                  <Text style={styles.note}>
                    {antLocked
                      ? `${ownerTip}. You can still see which aerial is in use.`
                      : 'Which socket the radio listens on. Everyone hears the change.'}
                    {coverageFrom(p.radio.antennaPorts)?.auto ? ' The server switches aerial by itself as you tune.' : ''}
                  </Text>
                </>
              )}
              {/* ★ HDR is the RSPdx family's high-dynamic-range path below 2 MHz — a plain toggle;
                  the hardware does the rest. It is where a strong medium-wave signal overloads an
                  ordinary front end, so it earns its place beside the notches. */}
              {p.radio?.hdr && (() => {
                // ★ b101-triage a pad or key reaches it too: Enter flips it, the row carries the ring (the AD9361 AGC row's pattern)
                const on = slot(() => p.onRspHdr?.(!p.radio?.hdrOn));
                return (
                <View style={[styles.toggleRow, on && kbNav && { borderColor: focusC.ring, borderWidth: 2, borderRadius: 8 }]}>
                  <Text style={styles.toggleLabel}>HDR (below 2 MHz)</Text>
                  {/* nav-registered: the row above is this switch's slot (Enter toggles), ring on the row */}
                  <Switch value={!!p.radio?.hdrOn}
                    onValueChange={(v) => p.onRspHdr?.(v)}
                    trackColor={{ true: K.abtn, false: '#444' }} thumbColor={p.radio?.hdrOn ? K.gold : '#ccc'} />
                </View>
                );
              })()}
              {/* ★ 24 MHz reference out (RSP2 / Duo) — the one control a Duo's two tuners share. */}
              {p.radio?.extRef && (() => {
                // ★ b101-triage a pad or key reaches it too: Enter flips it, the row carries the ring (the AD9361 AGC row's pattern)
                const on = slot(() => p.onRspExtRef?.(!p.radio?.extRefOn));
                return (
                <View style={[styles.toggleRow, on && kbNav && { borderColor: focusC.ring, borderWidth: 2, borderRadius: 8 }]}>
                  <Text style={styles.toggleLabel}>24 MHz reference out</Text>
                  {/* nav-registered: the row above is this switch's slot (Enter toggles), ring on the row */}
                  <Switch value={!!p.radio?.extRefOn}
                    onValueChange={(v) => p.onRspExtRef?.(v)}
                    trackColor={{ true: K.abtn, false: '#444' }} thumbColor={p.radio?.extRefOn ? K.gold : '#ccc'} />
                </View>
                );
              })()}
              {/* ★★★ BIAS-T AND PPM ON AN RSP (2026-10-22, the RSP setup audit). The server always took both
                  (rsp_control `biast`, admin-gated; `{type:"ppm"}` → SdrplaySource::setPpm), and this panel
                  only ever drew them for a dongle — so an RSP owner could not power an active aerial or
                  correct the clock from the app at all. Same gate as the dongle's rows (canProtected: owner /
                  unlocked), and bias-T only on a model that HAS one (radio.biasT — never on an RSP1). The
                  state is the RADIO's (radio.biasTOn), never this phone's guess. */}
              {p.radio?.biasT && (() => {
                // ★ A pad or key reaches it too: Enter flips it, the row carries the ring (the Seg pattern).
                // ★★★ b101 greyed for a listener (was hidden): the owner's (adminGate), with the reason on the row
                const on = slotIf(frontLocked || biasLocked)(() => p.onRspBiasT?.(!p.radio?.biasTOn));
                return (
                <View style={[styles.toggleRow, on && kbNav && { borderColor: focusC.ring, borderWidth: 2, borderRadius: 8 }]}>
                  <Text style={styles.toggleLabel}>Bias-T (antenna power)</Text>
                  {biasLocked && <Text style={styles.note}>{ownerTip}</Text>}
                  {/* nav-registered: the row above is this switch's slot (Enter toggles), ring on the row */}
                  {p.radio?.biasTOn === undefined
                    ? <Text style={styles.note}>not reported</Text>
                    : <Switch value={!!p.radio?.biasTOn} disabled={biasLocked}
                        onValueChange={(v) => p.onRspBiasT?.(v)}
                        trackColor={{ true: K.abtn, false: '#444' }} thumbColor={p.radio?.biasTOn ? K.gold : '#ccc'} />}
                </View>
                );
              })()}
              {p.ppm !== undefined && (
                <>
                  <Text style={styles.section}>FREQUENCY CORRECTION (PPM){ppmLocked ? ` — ${ownerTip}` : ''}</Text>
                  {/* nav-registered: both steppers take a slot() in their style, as the dongle's ppm row does */}
                  {/* ★★★ b101 greyed for a listener (was hidden): the owner's (adminGate "ppm") */}
                  <View style={[styles.stepperRow, ppmLocked && { opacity: 0.45 }]} pointerEvents={ppmLocked ? 'none' : 'auto'}>
                    <TouchableOpacity disabled={ppmLocked} style={[styles.stepBtn, slotIf(frontLocked || ppmLocked)(() => p.onPpm((p.ppm ?? 0) - 1)) && kbNav && { borderColor: focusC.ring, borderWidth: 2 }]} onPress={() => p.onPpm((p.ppm ?? 0) - 1)}><Text style={styles.stepBtnTxt}>−</Text></TouchableOpacity>
                    {/* nav-registered: slot() in the style below */}
                    <Text style={styles.stepVal}>{p.ppm > 0 ? `+${p.ppm}` : p.ppm} ppm</Text>
                    <TouchableOpacity disabled={ppmLocked} style={[styles.stepBtn, slotIf(frontLocked || ppmLocked)(() => p.onPpm((p.ppm ?? 0) + 1)) && kbNav && { borderColor: focusC.ring, borderWidth: 2 }]} onPress={() => p.onPpm((p.ppm ?? 0) + 1)}><Text style={styles.stepBtnTxt}>+</Text></TouchableOpacity>
                  </View>
                </>
              )}
            </>
          ) : isAsp ? (
            <>
              {/* ★★★ AIRSPY R2 / MINI. The single slider above already drives the chosen PRESET
                  CURVE (0-21) — Airspy's own recommended way to run this radio — so everything
                  here is the manual path for people who want it, plus the two AGCs.
                  ★ No VibeAGC: it is RTL-only for now (Stuart, 2026-09-22 — a HackRF and an Airspy
                    version come when there is hardware to develop them against).
                  ★ No direct sampling: 24-1800 MHz, there is no HF branch to switch to. */}
              {/* ★★★ THREE MODES, THE WAY SDR++ PRESENTS THEM — asked for by the first person to
                  run this driver on real hardware: "I would add 3 gain modes, as in sdr++ -
                  sensitive, linear, and free. In the case of sensitive and linear, there should be
                  one slider" (Onfliner, 2026-09-22).
                  ★★ It is not only tidier, it removes an ambiguity we had built in: with a curve
                     switch AND three always-visible stages, moving a stage silently left preset
                     mode and nothing on screen said so. A mode you CHOOSE cannot be left by
                     accident — and the same three words in the same order as the client his users
                     already know. */}
              {/* ★★★ THE PRESET SLIDER — the "one slider" the three modes were asked for WITH, and
                  it was never drawn. The note below says "the slider above sets all three stages
                  together", and for this branch there was no slider above: GainSlider is rendered
                  in the RTL arm only, so an Airspy in Sensitive or Linear had a mode and no way to
                  move along its curve. "the linear/sensitive slider is missing" (Onfliner,
                  2026-09-24), reporting the same gap from the other side.
                  ★★ Only in the PRESET modes. In Free the three stages below ARE the control, and
                     a fourth slider driving all of them at once would fight them — which is the
                     ambiguity the three-way mode was introduced to remove. */}
              {aspLim ? (
                <>
                  <Text style={styles.section}>GAIN — {aspLimCurve.toLowerCase()} curve</Text>
                  {aspLim.locked ? (
                    <Text style={styles.note}>
                      Gain: {aspLimCurve} {aspLim.max} — locked by the owner on this band.
                    </Text>
                  ) : (
                    <>
                      <View style={styles.sliderRow}>
                        <Text style={styles.sliderEnd}>0</Text>
                        <Slider style={{ flex: 1, height: 40 }} minimumValue={0} step={1}
                          maximumValue={Math.max(1, aspLim.max)} disabled={aspLim.max < 1}
                          value={Math.min(aspLim.max, Math.max(0, Math.round((p.gainTenthDb ?? 0) / 10)))}
                          onSlidingComplete={(v) => p.onGain(Math.min(aspLim.max, Math.round(v)) * 10)}
                          minimumTrackTintColor={K.fill} maximumTrackTintColor="#444" thumbTintColor={K.gold} />
                        <Text style={styles.sliderEnd}>{aspLim.max}</Text>
                      </View>
                      <Text style={styles.note}>
                        Gain: {aspLimCurve}, up to {aspLim.max} of 21 — limited by the owner on this
                        band. Free mode and the manual stages are off here.
                      </Text>
                    </>
                  )}
                </>
              ) : (<>
              <Text style={styles.section}>GAIN MODE</Text>
              <Seg slot={gslot} options={[0, 1, 2]}
                   value={aspMode}
                   onChange={(v) => p.onAspGainMode?.(Number(v))}
                   fmt={(v) => (v === 0 ? 'Sensitive' : v === 1 ? 'Linear' : 'Free')} />
              <Text style={styles.note}>
                {aspMode === 2
                  ? 'Free sets the three stages yourself, with the radio\'s own AGC available on the '
                    + 'LNA and the mixer.'
                  : 'The slider below sets all three stages together. Linear keeps strong neighbours '
                    + 'from spoiling what you are on; Sensitive digs for the weakest signal. Linear is '
                    + 'the safer default on a busy band.'}
              </Text>
              {aspMode !== 2 && (
                <>
                  <Text style={styles.section}>
                    GAIN — {aspMode === 0 ? 'sensitivity' : 'linearity'} curve
                  </Text>
                  {/* ★★★ A PLAIN 0-21 SLIDER, NOT THE DONGLE'S GainSlider — WHICH DREW NOTHING HERE.
                      GainSlider is driven by a TABLE of discrete gains (`gains`), and when that
                      table is empty it renders itself DISABLED showing "—". So the control was on
                      screen and dead, which reads as no control at all: "user enables those modes
                      and there is no gain control at all ... in free mode all the gain sliders are
                      there" (Onfliner via Stuart, 2026-09-24). The Free stages worked precisely
                      because they are plain Sliders with their own min/max and depend on no table.
                      ★★ AND THE TABLE IS THE WRONG IDEA FOR THIS RADIO ANYWAY. Sensitive and Linear
                         are a single 0-21 INDEX that libairspy looks up to set the LNA, mixer and
                         VGA together — a predetermined mix per profile, exactly as SDR++ presents
                         it. The index is what the slider should move; the shim already carries it
                         as tenths (index x 10) and remembers one per curve. Deriving the maximum
                         from the radio's own list when it sent one, and falling back to 21, so a
                         future Airspy with a longer curve is not clipped by a constant here. */}
                  <View style={styles.sliderRow}>
                    <Text style={styles.sliderEnd}>0</Text>
                    <Slider style={{ flex: 1, height: 40 }} minimumValue={0} step={1}
                      maximumValue={p.gains.length > 1 ? p.gains.length - 1 : 21}
                      value={Math.max(0, Math.round((p.gainTenthDb ?? 0) / 10))}
                      onSlidingComplete={(v) => p.onGain(Math.round(v) * 10)}
                      minimumTrackTintColor={K.fill} maximumTrackTintColor="#444" thumbTintColor={K.gold} />
                    <Text style={styles.sliderEnd}>{p.gains.length > 1 ? p.gains.length - 1 : 21}</Text>
                  </View>
                </>
              )}

              {aspMode === 2 && (<>
              <View style={styles.toggleRow}>
                <Text style={styles.toggleLabel}>LNA AGC</Text>
                <Switch value={!!p.aspLnaAgc} onValueChange={(v) => p.onAspLnaAgc?.(v)}
                  trackColor={{ true: K.abtn, false: '#444' }} thumbColor={p.aspLnaAgc ? K.gold : '#ccc'} />
              </View>
              <View style={styles.toggleRow}>
                <Text style={styles.toggleLabel}>Mixer AGC</Text>
                <Switch value={!!p.aspMixerAgc} onValueChange={(v) => p.onAspMixerAgc?.(v)}
                  trackColor={{ true: K.abtn, false: '#444' }} thumbColor={p.aspMixerAgc ? K.gold : '#ccc'} />
              </View>
              <Text style={styles.note}>
                The radio's own automatic gain for those two stages. With either on, its stage below
                is set by the radio and the slider for it does nothing.
              </Text>

              {/* Each stage 0-15, the hardware's own granularity. */}
              <Text style={styles.section}>LNA</Text>
              <View style={styles.sliderRow}>
                <Text style={styles.sliderEnd}>0</Text>
                <Slider style={{ flex: 1, height: 40 }} minimumValue={0} maximumValue={aspMax} step={1}
                  value={Math.max(0, p.aspLna ?? 0)} disabled={!!p.aspLnaAgc}
                  onSlidingComplete={(v) => p.onAspLna?.(Math.round(v))}
                  minimumTrackTintColor={K.fill} maximumTrackTintColor="#444" thumbTintColor={K.gold} />
                <Text style={styles.sliderEnd}>{aspMax}</Text>
              </View>
              <Text style={styles.section}>MIXER</Text>
              <View style={styles.sliderRow}>
                <Text style={styles.sliderEnd}>0</Text>
                <Slider style={{ flex: 1, height: 40 }} minimumValue={0} maximumValue={aspMax} step={1}
                  value={Math.max(0, p.aspMixer ?? 0)} disabled={!!p.aspMixerAgc}
                  onSlidingComplete={(v) => p.onAspMixer?.(Math.round(v))}
                  minimumTrackTintColor={K.fill} maximumTrackTintColor="#444" thumbTintColor={K.gold} />
                <Text style={styles.sliderEnd}>{aspMax}</Text>
              </View>
              <Text style={styles.section}>VGA</Text>
              <View style={styles.sliderRow}>
                <Text style={styles.sliderEnd}>0</Text>
                <Slider style={{ flex: 1, height: 40 }} minimumValue={0} maximumValue={aspMax} step={1}
                  value={Math.max(0, p.aspVga ?? 0)}
                  onSlidingComplete={(v) => p.onAspVga?.(Math.round(v))}
                  minimumTrackTintColor={K.fill} maximumTrackTintColor="#444" thumbTintColor={K.gold} />
                <Text style={styles.sliderEnd}>{aspMax}</Text>
              </View>
              <Text style={styles.note}>
                The VGA has no automatic setting on this radio — it is always yours.
              </Text>
              </>)}
              </>)}

              <View style={styles.toggleRow}>
                <Text style={styles.toggleLabel}>Bias-T (4.5V antenna power){biasLocked ? ` — ${ownerTip}` : ''}</Text>
                <Switch value={!!p.aspBiasT} onValueChange={(v) => p.onAspBiasT?.(v)}
                  disabled={biasLocked}
                  trackColor={{ true: K.abtn, false: '#444' }} thumbColor={p.aspBiasT ? K.gold : '#ccc'} />
              </View>
              {p.radio?.hasPacking && (
                <>
                  <View style={styles.toggleRow}>
                    <Text style={styles.toggleLabel}>Sample packing</Text>
                    <Switch value={!!p.aspPacking} onValueChange={(v) => p.onAspPacking?.(v)}
                      trackColor={{ true: K.abtn, false: '#444' }} thumbColor={p.aspPacking ? K.gold : '#ccc'} />
                  </View>
                  <Text style={styles.note}>
                    Sends 12-bit samples over USB instead of 16 — less to carry, a little more work
                    to unpack. Worth trying if the radio drops samples on this machine.
                  </Text>
                </>
              )}
            </>
          ) : isHrf ? (
            <>
              <Text style={styles.section}>GAIN — {p.radio?.model || 'HackRF One'}</Text>
              <Text style={styles.note}>
                Experimental, and manual: this radio has three gain stages and no automatic gain
                of any kind. Bring the LNA up until signals are clear of the noise and no further
                — eight bits clip where other radios cope.
              </Text>

              {/* ★★★ RF AMP — OWNER-ONLY, AND THE HARDEST-EARNED LOCK IN THE APP. Stuart: "the
                  preamp control MUST be treated with the same caution as the Bias-T and password
                  protected so a stranger cannot enable the preamp and blow it up." It is the U14
                  MGA-81563, a real 14 dB amplifier in FRONT of everything on a radio with no AGC
                  and an unprotected front end — max safe RX is -5 dBm and static while swapping
                  an aerial can kill it. ★★ AND THE TELL IS BACKWARDS: a blown amp acts as an
                  ATTENUATOR, so switching it ON makes the band go quieter. */}
              <View style={styles.toggleRow}>
                <Text style={styles.toggleLabel}>RF amp (+14 dB){ampLocked ? ` — ${ownerTip}` : ''}</Text>
                <Switch value={!!p.hrfAmp} onValueChange={(v) => p.onHrfAmp?.(v)}
                  disabled={ampLocked}
                  trackColor={{ true: K.abtn, false: '#444' }} thumbColor={p.hrfAmp ? K.gold : '#ccc'} />
              </View>
              <Text style={styles.note}>
                A 0 or +14 dB amplifier ahead of everything, and the part of a HackRF that most
                commonly dies. Leave it off unless you know what is on the end of the coax. If
                switching it on makes signals get QUIETER, the amp is already blown.
              </Text>

              {/* 0-40 dB in 8 dB steps — the hardware's own granularity, not a scale we invented.
                  ★ A slider, like every other gain control here, because it is swept while
                  watching the noise floor rather than stepped to a known number. */}
              <Text style={styles.section}>LNA GAIN</Text>
              <View style={styles.sliderRow}>
                <Text style={styles.sliderEnd}>0</Text>
                <Slider style={{ flex: 1, height: 40 }}
                  minimumValue={0} maximumValue={Math.max(hrfLnaStep, hrfLnaMax)} step={hrfLnaStep}
                  value={Math.min(hrfLnaNow, hrfLnaMax)}
                  onValueChange={(v) => p.onHrfLna?.(Math.min(hrfLnaMax, Math.round(v)))}
                  minimumTrackTintColor={K.fill} maximumTrackTintColor="#444" thumbTintColor={K.gold} />
                <Text style={styles.sliderEnd}>{hrfLnaMax}</Text>
              </View>
              <Text style={styles.stepVal}>{Math.min(hrfLnaNow, hrfLnaMax)} dB</Text>
              <Text style={styles.note}>
                The front-end stage. Raise this BEFORE the VGA — gain taken here costs the least
                noise. Back it off if you see images or the audio breaks up on peaks.
              </Text>

              {/* 0-62 dB in 2 dB steps, baseband, after the mixer. */}
              <Text style={styles.section}>VGA GAIN</Text>
              <View style={styles.sliderRow}>
                <Text style={styles.sliderEnd}>0</Text>
                <Slider style={{ flex: 1, height: 40 }}
                  minimumValue={0} maximumValue={Math.max(hrfVgaStep, hrfVgaMax)} step={hrfVgaStep}
                  value={Math.min(hrfVgaNow, hrfVgaMax)}
                  onValueChange={(v) => p.onHrfVga?.(Math.min(hrfVgaMax, Math.round(v)))}
                  minimumTrackTintColor={K.fill} maximumTrackTintColor="#444" thumbTintColor={K.gold} />
                <Text style={styles.sliderEnd}>{hrfVgaMax}</Text>
              </View>
              <Text style={styles.stepVal}>{Math.min(hrfVgaNow, hrfVgaMax)} dB</Text>
              <Text style={styles.note}>
                The baseband stage, after the mixer — it lifts noise along with signal. Use it to
                top up once the LNA is set, not as the main control.
              </Text>
              {/* ★ SAY WHY IT STOPS THERE. A slider that simply will not go further is
                  indistinguishable from a broken one, and the two stages moving each other's
                  ceilings is genuinely surprising until you know it is one shared budget. */}
              {capDb >= 0 && (
                <Text style={styles.note}>
                  This receiver's owner has limited the total gain to {capDb} dB, so the two
                  stages share one budget — raising one lowers what the other can reach. You are
                  using {Math.min(hrfLnaNow, hrfLnaMax) + Math.min(hrfVgaNow, hrfVgaMax)} dB of it.
                </Text>
              )}

              {/* ★ Bias-T, owner-only for the reason it is everywhere else: feeding voltage into
                  somebody else's feedline is not a listener's decision. */}
              <View style={styles.toggleRow}>
                <Text style={styles.toggleLabel}>Bias-T (3.3 V){biasLocked ? ` — ${ownerTip}` : ''}</Text>
                <Switch value={!!p.hrfBiasT} onValueChange={(v) => p.onHrfBiasT?.(v)}
                  disabled={biasLocked}
                  trackColor={{ true: K.abtn, false: '#444' }} thumbColor={p.hrfBiasT ? K.gold : '#ccc'} />
              </View>
              <Text style={styles.note}>
                Puts 3.3 V at 50 mA on the antenna port to power a mast-head amplifier. Off unless
                you know what is on the end of the coax.
              </Text>
            </>
          ) : p.radio?.driver === 'usrp' ? (
            /* ★★ V12: ETTUS USRP B2xx — EXPERIMENTAL. ONE gain (the radio's own 0-76 dB list, from hwinfo `gains`)
             *  and an automatic gain named for the loop that runs: VibeAGC (radio.vibeAgc, 12-19), or the AD9361's own on an
             *  older server. A plain slider, and an AGC switch only when the radio said it has one (hwAgc). Moving
             *  the slider is a manual gain: the server switches the radio's AGC off as it sets it. */
            <>
              <Text style={styles.section}>GAIN — {p.radio?.model || 'USRP'}</Text>
              <GainSlider gains={cappedGains} gainTenthDb={p.gainTenthDb} auto={!!p.radio?.agcOn}
                          onAuto={p.onAuto} onGain={p.onGain} vibeAgc={false} modeButtons={false}
                          ink={gainSliderInk(gt)} />
              {!!p.radio?.hwAgc && (() => {
                // ★ A pad or key reaches it too: Enter flips it, the row carries the ring (the bias-T row's pattern).
                const on = gslot(() => p.onAuto(!p.radio?.agcOn));
                return (
                <View style={[styles.toggleRow, on && kbNav && { borderColor: focusC.ring, borderWidth: 2, borderRadius: 8 }]}>
                  <Text style={styles.toggleLabel}>{p.radio?.vibeAgc ? 'VibeAGC' : 'The radio\u2019s own AGC (AD9361)'}</Text>
                  {/* nav-registered: the row above is this switch's slot (Enter toggles), ring on the row */}
                  <Switch value={!!p.radio?.agcOn} onValueChange={(v) => p.onAuto(v)}
                    trackColor={{ true: K.abtn, false: '#444' }} thumbColor={p.radio?.agcOn ? K.gold : '#ccc'} />
                </View>
                );
              })()}
              <Text style={styles.note}>
                Experimental. {p.radio?.agcOn
                  ? p.radio?.vibeAgc ? 'VibeAGC is setting the gain. Switch it off to keep the gain where it is now, or move the slider to set your own.'
                    : 'The radio is setting its own gain — move the slider to take it back by hand.'
                  : 'Manual gain. Bring it up until signals are clear of the noise and no further.'}
                {p.radio?.usb === 2 ? ' This radio is on a USB 2 port: rates stop at 8 MS/s.' : ''}
              </Text>
              {/* ★ V12: the REFERENCE the owner chose in the server's Setup page — read-only here, and only when the radio
               *  offers a choice and it is not the internal clock (nothing to say otherwise). */}
              {!!p.radio?.clockSources?.length && !!p.radio?.clock && p.radio.clock !== 'internal' && (
                <Text style={styles.note}>
                  Reference: {p.radio.clock === 'gpsdo' ? 'GPSDO' : p.radio.clock === 'external' ? 'external 10 MHz' : p.radio.clock}
                  {p.radio.refLocked === true ? ' — locked' : p.radio.refLocked === false ? ' — NOT locked' : ''}
                  {p.radio.gpsdo ? (p.radio.gpsLocked === true ? ' · GPS locked' : p.radio.gpsLocked === false ? ' · no GPS lock yet' : '') : ''}
                </Text>
              )}
            </>
          ) : p.radio?.driver === 'rx888' ? (
            /* ★★ 12-14 THE RX888 (the web's SDR HARDWARE row — main.ts applyUsrpCaps / rx888LiveGain): it has NO AGC of its
             *  own; VibeAGC here is VibeServer's loop on its ATTENUATOR and AMPLIFIER, not an RTL tuner gain, so the slider's
             *  RTL note would describe the wrong radio. While the loop runs the slider follows ITS figure (VGA − ATT), read-only,
             *  "23.1 dB · AGC" — not the ladder's resting top (Stuart 12-03: the chip and slider read 34.0 dB under VGA 23.1). */
            <>
              <Text style={styles.section}>GAIN — {p.radio?.model || 'RX888'}</Text>
              <GainSlider gains={cappedGains}
                          gainTenthDb={p.autoGain && (p.rx888AgcTenthDb ?? -1) >= 0 ? p.rx888AgcTenthDb! : p.gainTenthDb}
                          auto={p.autoGain} onAuto={p.onAuto} onGain={p.onGain} vibeAgc ink={gainSliderInk(gt)}
                          autoReadout={p.autoGain && (p.rx888AgcTenthDb ?? -1) >= 0 ? `${(p.rx888AgcTenthDb! / 10).toFixed(1)} dB \u00b7 AGC` : undefined}
                          agcNote={[
                            'VibeAGC: VibeServer sets the RX888\u2019s attenuator and amplifier for the most gain without overload. Switch to Manual to set the gain yourself.',
                            'Manual gain \u2014 nothing moves it but you. VibeAGC is VibeServer\u2019s own loop on the RX888\u2019s attenuator and amplifier; the RX888 has no AGC of its own.',
                          ]} />
            </>
          ) : p.radio?.noHwGain ? (
            /* ★ A RELAYED rtl_tcp stream: its server sent no gains, so there is no tuner to steer. */
            <Text style={[styles.note, { marginTop: 12 }]}>
              This RTL-TCP stream is relayed (from a VibeServer or UberSDR), not a dongle — there is no
              gain to adjust here. Gain belongs to whoever runs that receiver.
            </Text>
          ) : (
            <>
              <Text style={styles.section}>GAIN</Text>
              {/* ★★ Over RTL-TCP "auto" is VibeAGC too now (2026-09-22): the engine steers the
               *  dongle with rtl_tcp gain commands exactly as it does over USB. The dongle's own AGC
               *  is broken everywhere and is never used. */}
              <GainSlider gains={cappedGains} gainTenthDb={p.gainTenthDb} auto={p.autoGain}
                          onAuto={p.onAuto} onGain={p.onGain} vibeAgc ink={gainSliderInk(gt)} />
            </>
          ))}
          </View>
          {/* ★★ b101 THE RX888's AGC STATUS (the web's row): readable whoever may change the gain — it says what the loop is doing */}
          {!!p.rx888Status && p.radio?.driver === 'rx888' && (
            <>
              <Text style={styles.section}>AGC STATUS</Text>
              <Text style={[styles.note, { fontVariant: ['tabular-nums'] }, p.rx888Status.amber && { color: '#FFB020' }]}
                    accessibilityLabel={`AGC status: ${p.rx888Status.text}`}>{p.rx888Status.text}</Text>
            </>
          )}
          {/* ★★ b101 GAIN HISTORY (the web's row): the last hour and 24 h of gain, level and over-ranges live on the SERVER
              ADMIN page — an RX888 only, and only for the signed-in owner (the page needs the admin ticket) */}
          {!!p.onRx888History && p.radio?.driver === 'rx888' && (
            <>
              <Text style={styles.section}>GAIN HISTORY</Text>
              {/* nav-registered: slot() in its style */}
              <TouchableOpacity style={[styles.adminBtn, { alignSelf: 'flex-start' }, slot(() => p.onRx888History?.()) && kbNav && { borderColor: focusC.ring, borderWidth: 2 }]}
                onPress={p.onRx888History} accessibilityRole="link"
                accessibilityLabel="Gain history: the last hour and the last 24 hours of gain, level and over-ranges, on the SERVER ADMIN page">
                <Text style={styles.adminBtnTxt}>{'SERVER ADMIN \u2192'}</Text>
              </TouchableOpacity>
            </>
          )}
          {p.isSpy && <Text style={styles.note}>
            The SpyServer protocol sends a gain step, not a dB value — the labels are
            this receiver's nearest published gains. There is no auto-gain over the wire.
          </Text>}

          {/* ★★★ NO SAMPLE-RATE CONTROL ON AN AIRSPY HF+. Its rate is fixed when the radio opens,
              because changing it on a LIVE stream is a path no other SDR client takes — SDR++
              (mainline and Brown) grey the control out while running, gr-osmosdr sets it once at
              construction, OpenWebRX is profile-based and never changes it on the fly. Ours could,
              and it mis-tuned the receiver, put audio a full span off with an image beside it, and
              once wedged the USB endpoint hard enough that the host needed a reboot (2026-08-02).
              ★ Stuart: "we cannot have users wedge a device that shouldn't really have its sample
              rate changed on the fly." The owner still picks the rate — in the server's config,
              applied at startup, which is the stop-and-start every other client already requires.
              ★★ Hidden rather than disabled: a greyed control still reads as an offer. */}
          {!p.isSpy && p.radio?.driver !== 'airspyhf' && <>
          <Text style={styles.section}>SAMPLE RATE</Text>
          {p.dabOn ? (
            <Text style={styles.note}>2.048M — held by DAB while it runs. Leave DAB to change it.</Text>
          ) : p.adsbOn ? (
            <Text style={styles.note}>
              {`${(p.sampleRate / 1e6).toFixed(p.sampleRate % 1e6 === 0 ? 1 : 3).replace(/0+$/, '').replace(/\.$/, '.0')}M — held by ADS-B while it runs. Leave ADS-B to change it.`}
            </Text>
          ) : rateOwner ? (
            // ★★★ b101 the owner's rate pin, or a shared dial (ownerOnly sampleRate): the server drops a listener's choice,
            //     so the rate is a readout here — as the web client shows it — rather than a picker that does nothing.
            <Text style={styles.note}>
              {/* ★★ 12-14 an RX888 says the ADC, the IQ rate and the span, as the web's (utils/rateLabels.ts) */}
{(() => {
                const why = rangeRate ? 'fixed with the owner\u2019s locked range' : ownerTip;
                return p.radio?.driver === 'rx888'
                  ? `${rateText('rx888', p.sampleRate)} — ${why}.`
                  : `${(p.sampleRate / 1e6).toFixed(p.sampleRate % 1e6 === 0 ? 1 : 3).replace(/0+$/, '').replace(/\.$/, '.0')}M — ${why}.`;
              })()}
            </Text>
          ) : p.lockedRate && p.lockedRate > 0 && !ownSet ? (
            // The SERVER pinned the rate — it IGNORES a sampleRate message outright.
            // Showing a picker whose every use is silently dropped is worse than
            // showing none, so say who set it instead.
            <Text style={styles.note}>
              {p.radio?.driver === 'rx888' ? pinnedRateText('rx888', p.lockedRate)
                : `${(p.lockedRate / 1e6).toFixed(p.lockedRate % 1e6 === 0 ? 1 : 3)
                   .replace(/0+$/, '').replace(/\.$/, '.0')}M — set by the server.`}
            </Text>
          ) : <>
          {/* ★★★ ASK THE RADIO WHAT IT SUPPORTS. The >=1 MHz filter below is an RTL RULE —
              a real RTL dongle runs sluggish and underfiltered under ~1 MHz — and it was applied to
              ALL local USB hardware. The Airspy HF+ MAXES OUT AT 912 kHz, so every option in the
              list failed that test, every choice collapsed to the same rate, and the picker looked
              broken (Stuart: "Airspy sample rate does nothing on Android").
              ★★ This is the one-radio assumption family again: a rule true of the first radio,
              applied to a radio it was never about. hwinfo has carried `rates` all along.
              ★ Priority: the server's pin > the server's list > THE RADIO'S OWN LIST > the RTL
              default. The last branch keeps the >=1 MHz filter, because there it IS an RTL. */}
          {/* ★★ A REMOTE SERVER THAT NAMES NO RATES GETS A READOUT, NOT OUR LIST. SAMPLE_RATES is
              this app's own idea of an RTL, and offering it for somebody else's radio is a guess
              presented as the radio's menu (Stuart, 2026-09-28: no hard-coded settings against a
              server). Every current server sends `rates`; this is for one that does not. */}
          {p.fromServer && !(p.serverRates && p.serverRates.length) && !(p.radio?.rates && p.radio.rates.length) ? (
            <Text style={styles.note}>
              {`${(p.sampleRate / 1e6).toFixed(p.sampleRate % 1e6 === 0 ? 1 : 3)
                   .replace(/0+$/, '').replace(/\.$/, '.0')}M — this server does not list the rates it offers.`}
            </Text>
          ) : (
          <>
          {/* ★★ b101 THE OWNER'S CEILING IS A LISTENER LIMIT (9898a1231, Stuart 12-01): on a server that says so (ownerOnly
              present — its pins come as ownerOnly sampleRate, above) `lockedRate` is "up to": a listener is offered the rates
              at or under it, the signed-in admin every rate the radio has, those above it marked (live only — the next
              start comes back to the ceiling). An older server keeps the readout above. */}
          <Seg slot={slot} options={(p.serverRates && p.serverRates.length
                          ? [...p.serverRates].sort((a, b) => a - b)
                          : p.radio?.rates && p.radio.rates.length
                          ? [...p.radio.rates].sort((a, b) => a - b)
                          : p.isTcp ? SAMPLE_RATES : SAMPLE_RATES.filter(r => r >= 1_000_000))
                          .filter((r) => !(rateCeil > 0 && r > rateCeil && !isAdmin))}
               value={p.sampleRate} onChange={p.onSampleRate}
               // ★★ 12-14 an RSP's chip says what the rate costs in bits (the web's "— 12-bit ADC"; utils/rateLabels.ts) — RSP only
               fmt={(r) => `${(r / 1e6).toFixed(r % 1e6 === 0 ? 1 : 3).replace(/0+$/, '').replace(/\.$/, '.0')}M${rspAdcBits(p.radio?.driver, r) ? ` \u2014 ${rspAdcBits(p.radio?.driver, r)}-bit ADC` : ''}${rateCeil > 0 && r > rateCeil ? ' (admin)' : ''}`} />
          {rateCeil > 0 && (
            <Text style={styles.note}>
              {isAdmin
                ? `The owner's limit for listeners is ${(rateCeil / 1e6).toFixed(3).replace(/0+$/, '').replace(/\.$/, '')} MS/s. As the admin you may go above it — until the server restarts.`
                : `Up to ${(rateCeil / 1e6).toFixed(3).replace(/0+$/, '').replace(/\.$/, '')} MS/s — the owner's limit for listeners.`}
            </Text>
          )}
          </>
          )}
          </>}
          </>}
          {/* ★★★ THE TUNER'S IF FILTER — beside the sample rate, because they are the same
              decision twice over: setting a rate re-derives this filter in librtlsdr and the
              server re-asserts ours afterwards. The web client has had this picker for as long as
              the filter has existed; the app had NOTHING, so the one control that keeps a strong
              neighbour out of the front end was reachable only from a browser.
              ★★ AUTO IS THE ONE WORTH HAVING: it narrows as the listener zooms in and widens again
                 when they zoom out, so the selectivity follows what they are actually looking at
                 and nobody has to know what an IF filter is. It is also the only setting that
                 cannot be got wrong by leaving it alone.
              ★ Drawn only when the server has actually told us it has one — see hasTunerBw. */}
          {p.hasTunerBw && !p.isSpy && isRtl && p.onTunerBw && p.adsbOn && !p.dabOn && <>
          <Text style={styles.section}>IF FILTER</Text>
          <Text style={styles.note}>The capture width — held by ADS-B: a 1090 MHz reply is about 2 MHz wide, so a narrower filter would cut it.</Text>
          </>}
          {p.hasTunerBw && !p.isSpy && isRtl && p.onTunerBw && p.dabOn && <>
          <Text style={styles.section}>IF FILTER</Text>
          <Text style={styles.note}>2.048 MHz — held by DAB: wide enough for a 1.536 MHz ensemble, narrow enough to keep the next block out.</Text>
          </>}
          {p.hasTunerBw && !p.isSpy && isRtl && p.onTunerBw && !p.dabOn && !p.adsbOn && (() => {
            const now = p.tunerBw ?? 0;
            /* ★ What is in force, in words — the whole row when the filter is not this listener's,
             *  and the Auto chip's own label otherwise ("Auto · 1.4 MHz now"). */
            const nowText = p.tunerBwAuto
              ? `Auto${now > 0 ? ` · ${fmtIfWidth(now)} now` : ' · wide now'}`
              : now > 0 ? fmtIfWidth(now) : 'Wide — set by the sample rate';
            /* ★★★ NOT THIS LISTENER'S TO SET — no chips at all, and one line saying what the filter
             *  is doing and who set it. Stuart, 2026-09-28, on a shared tuner: changing it
             *  "immediately snaps back to auto", and "on shared VFO's this should be hidden anyway".
             *  The web client's syncIfMenu hides the row for the same two cases, and the server now
             *  refuses them outright. The line stays so the filter does not read as a missing
             *  feature (AGENTS.md). */
            if (p.ifOwnerOnly) return <>
              <Text style={styles.section}>IF FILTER</Text>
              <Text style={styles.note}>
                {p.tunerBwAuto
                  ? `IF filter: ${nowText} — following the zoom, set by the owner.`
                  : `IF filter: ${nowText} — set by the owner. This receiver is shared, so only its owner changes it.`}
              </Text>
            </>;
            /* ★ The owner has FIXED the width on this band: the server takes the owner's figure
             *  whatever a listener sends, so there is nothing to offer. */
            if (p.ifLocked && !isAdmin) return <>
              <Text style={styles.section}>IF FILTER</Text>
              <Text style={styles.note}>{`IF filter: ${fmtIfWidth(p.ifCap && p.ifCap > 0 ? p.ifCap : now)} — fixed on this band by the owner.`}</Text>
            </>;
            const widths = p.ifWidths && p.ifWidths.length
              ? [...p.ifWidths].sort((a, b) => b - a)
              : p.fromServer ? [] : IF_RUNGS_LOCAL;
            /* ★ A width the list does not offer (an owner's config value) is shown rather than the
             *  picker snapping to something the radio is not using — the web client does the same. */
            if (!p.tunerBwAuto && now > 0 && !widths.includes(now)) widths.push(now);
            const cap = (p.ifCap ?? -1) > 0 && !isAdmin ? (p.ifCap as number) : -1;
            /* ★ Auto is never refused — it is what the ceiling REFINES. Wide means "as wide as the
             *  capture", so a ceiling rules it out by definition; anything wider than the cap too. */
            const tooWide = (v: number) => cap > 0 && (v === 0 || v > cap);
            return <>
              <Text style={styles.section}>IF FILTER</Text>
              <Seg slot={slot} options={[-1, 0, ...widths]}
                   value={p.tunerBwAuto ? -1 : now}
                   disabled={tooWide}
                   onChange={(v) => p.onTunerBw?.(v)}
                   fmt={(v) => v < 0 ? (p.tunerBwAuto ? nowText : 'Auto') : v === 0 ? 'Wide' : fmtIfWidth(v)} />
              <Text style={styles.note}>
                {p.tunerBwAuto
                  ? 'Following the zoom — narrower as you zoom in, wide again as you zoom out.'
                  : 'Auto follows the zoom, which keeps strong neighbours out of the front end '
                    + 'without you having to think about it.'}
                {cap > 0 ? ` The owner has capped this band at ${fmtIfWidth(cap)}, so wider settings are not available.` : ''}
                {p.fromServer && !(p.ifWidths && p.ifWidths.length)
                  ? ' This server does not list its filter widths, so only Auto and Wide are offered.' : ''}
              </Text>
            </>;
          })()}
          {p.isSpy && <Text style={styles.note}>
            Sample rate is chosen automatically from the mode: the server decimates
            before sending, which is what keeps a SpyServer usable over a hotspot or
            mobile data.
          </Text>}

          {/* ★★ FM DE-EMPHASIS AND FM STEREO HAVE MOVED TO THE AUDIO SHEET (the speaker button),
              2026-08-02. They were never properties of the RADIO — they act on our own
              demodulator, which is exactly why the SpyServer note above had to carve out an
              exception for them while the rest of this panel did not apply. The web client has
              always grouped them with volume, NR and the auto-notch; the app is now the same.
              ★ If you are looking for them here, that is the point: this panel is the hardware. */}

          {/* ── CONVERTER ────────────────────────────────────────────────────────────────
              ★★★ THE HARDWARE PANEL IS WHERE THIS BELONGS, because that is what it is: a box
                bolted between the aerial and the tuner, sitting with the sample rate, the IF
                filter and the frequency correction rather than with the app's own display
                preferences. It began life in the settings menu and moved here.
              ★★★ AND IT SITS OUTSIDE THE DONGLE GATE BELOW — deliberately, and this is the trap
                in moving it. PPM, bias-T, digital AGC and direct sampling are all properties of
                an RTL dongle and are hidden for anything else; a converter is a property of the
                AERIAL, so an Airspy, an RSP or a HackRF can sit behind one exactly as a dongle
                can. Dropping this inside `isRtl` would have made it vanish on three of the four
                radios we support — the "a control that only works on one radio" fault from
                AGENTS.md, reached from the other side.
              ★★ NOR IS IT GATED ON isSpy. The note below says frequency correction and bias-T
                "belong to whoever runs this receiver", and that is right for those — but a
                SpyServer carries no notion of an LO in its protocol at all, so a listener with a
                converter on their own aerial has NOWHERE ELSE to correct it. It is ours.
              ★ The VibeServer case is gated by the PARENT, which simply passes no `converter` —
                there the owner sets one on the radio's setup page and the server publishes true
                RF, so correcting again here would double it. One gate, in one place. */}
          {p.converter && p.onConverter && (() => {
            const conv = p.converter, setConv = p.onConverter;
            const loMhz = conv.offsetHz ? Math.abs(conv.offsetHz) / 1e6 : 0;
            return (<>
              <Text style={styles.section}>CONVERTER</Text>
              <Seg slot={slot}
                   options={CONVERTER_PRESETS.map(c => c.id)}
                   value={conv.id}
                   onChange={(id) => {
                     const pr = presetById(id);
                     if (!pr) return;
                     setConv(id === 'custom'
                       ? { ...conv, id: 'custom', label: 'Custom' }
                       : fromPreset(pr, conv));
                   }}
                   fmt={(id) => presetById(id)?.label ?? id}
                   sub={(id) => presetById(id)?.model} />
              <Text style={styles.note}>{presetById(conv.id)?.hint ?? 'Custom converter'}</Text>

              {conv.id === 'custom' && (<>
                {/* ★★★ THREE NUMBERS, AND THE THIRD IS THE ONE THAT WAS MISSING. An LO alone says
                    how far the band moves; it does not say WHICH band moves, and without that the
                    dial offers hundreds of MHz the converter cannot reach. Stuart, 2026-09-01:
                    "for a Ham it up it would be 100KHz - 30MHz mapped to 125MHz."
                  ★★ THE LO IS WHAT IS PRINTED ON THE BOX, so that is what is asked for — for an
                    up-converter AND an LNB alike (9750 is on the LNB's label). It is NOT "where
                    the bottom of the band comes out": a Ham It Up's 100 kHz appears at 125.1 MHz,
                    not 125, and asking the question that way would put every entry 100 kHz out.
                  ★ The resulting output band is DERIVED and shown below, so the numbers can be
                    checked against the hardware rather than trusted. */}
                <Text style={styles.fieldLbl}>LO frequency (MHz)</Text>
                <TextInput
                  style={styles.convInput}
                  value={loTxt}
                  onChangeText={setLoTxt}
                  onEndEditing={() => commitConv()}
                  onSubmitEditing={() => commitConv()}
                  keyboardType="decimal-pad"
                  placeholder="125"
                  placeholderTextColor={gt.ink.textFaint}
                />
                <Seg slot={slot}
                     options={CONV_DIRS}
                     value={(conv.offsetHz > 0 ? 'down' : 'up') as 'up' | 'down'}
                     onChange={(d) => commitConv(d)}
                     fmt={(d) => d === 'down' ? 'Converts down' : 'Converts up'} />

                <Text style={styles.fieldLbl}>It converts (MHz)</Text>
                <View style={styles.convRow}>
                  <TextInput
                    style={[styles.convInput, styles.convHalf]}
                    value={inLoTxt} onChangeText={setInLoTxt}
                    onEndEditing={() => commitConv()} onSubmitEditing={() => commitConv()}
                    keyboardType="decimal-pad" placeholder="0.1"
                    placeholderTextColor={gt.ink.textFaint} />
                  <Text style={styles.convDash}>to</Text>
                  <TextInput
                    style={[styles.convInput, styles.convHalf]}
                    value={inHiTxt} onChangeText={setInHiTxt}
                    onEndEditing={() => commitConv()} onSubmitEditing={() => commitConv()}
                    keyboardType="decimal-pad" placeholder="30"
                    placeholderTextColor={gt.ink.textFaint} />
                </View>
                <Text style={styles.note}>
                  {(() => {
                    const out = outputRange(conv);
                    if (!out) return 'Leave the range blank and the dial is shifted but not '
                      + 'narrowed \u2014 useful when you are not sure what your converter passes.';
                    const mhz = (h: number) => (h / 1e6).toFixed(3).replace(/\.?0+$/, '');
                    return `Your radio must cover ${mhz(out[0])}\u2013${mhz(out[1])} MHz. `
                      + 'The dial will be limited to the range above.';
                  })()}
                </Text>
                <Text style={styles.note}>{V4_WARNING}</Text>
              </>)}

              {/* ★★★ CONFIGURATION ABOVE, STATE HERE, and they are kept apart on purpose. The
                  preset is set once per radio; this is flipped whenever the lead moves — an
                  up-converter is inline, and you unplug it to get VHF back. A switch, not a
                  button, because it mirrors something physical that is either true or not. */}
              {!isIdentity(conv) && (<>
                <View style={styles.toggleRow}>
                  <Text style={styles.toggleLabel}>Converter fitted</Text>
                  <Switch value={conv.engaged}
                          onValueChange={(v) => setConv({ ...conv, engaged: v })}
                          trackColor={{ true: K.abtn, false: '#444' }}
                          thumbColor={conv.engaged ? K.gold : '#ccc'} />
                </View>
                <Text style={styles.note}>
                  {conv.engaged
                    ? `Tuning is offset by ${loMhz} MHz, and the dial is limited to what the `
                      + 'converter passes. Turn this off when you unplug it.'
                    : 'Off — the app tunes the radio directly. Turn this on when the converter '
                      + 'is plugged in.'}
                </Text>
              </>)}
            </>);
          })()}

          {/* ★★ V12 AUTO PPM — the server's automatic frequency correction (vibe_afc.h). Every radio the server says can
              use it (afc.available: it learns from DAB), so it sits OUTSIDE the per-driver blocks. Stuart's rule 4: always
              visible (the line, for every listener — it is the radio's state), always undoable (Reset and Turn off, the
              owner's, gated as the ppm is), and the one sentence that tells a puzzled owner what to do. */}
          {p.afc?.available && <>
            <Text style={styles.section}>AUTOMATIC FREQUENCY CORRECTION</Text>
            <Text style={[styles.note, p.afc.state === 'suspended' && { color: '#ff6b6b' }]}>{afcLine(p.afc)}</Text>
            {/* ★★★ b101 greyed for a listener (was hidden): the owner's, gated as the ppm is (adminGate "ppm") */}
            {p.onAfcReset && p.onAfcOn && (
              <View style={[styles.stepperRow, ppmLocked && { opacity: 0.45 }]} pointerEvents={ppmLocked ? 'none' : 'auto'}>
                {(p.afc.state === 'applied' || p.afc.state === 'checking' || p.afc.state === 'suspended') && (
                  <TouchableOpacity disabled={ppmLocked} style={[styles.afcBtn, slotIf(ppmLocked)(() => p.onAfcReset?.()) && kbNav && { borderColor: focusC.ring, borderWidth: 2 }]} onPress={() => p.onAfcReset?.()}><Text style={styles.stepBtnTxt}>Reset</Text></TouchableOpacity>
                )}
                <TouchableOpacity disabled={ppmLocked} style={[styles.afcBtn, slotIf(ppmLocked)(() => p.onAfcOn?.(!p.afc?.on)) && kbNav && { borderColor: focusC.ring, borderWidth: 2 }]} onPress={() => p.onAfcOn?.(!p.afc?.on)}><Text style={styles.stepBtnTxt}>{p.afc.on ? 'Turn off' : 'Turn on'}</Text></TouchableOpacity>
              </View>
            )}
            <Text style={styles.note}>{ppmLocked ? `${ownerTip}. ` : ''}If tuning looks off on this radio, turn this off to return to your manual setting.</Text>
          </>}

          {/* ★ DONGLE-ONLY from here: PPM (the HF+ calibrates in parts per BILLION, and that
              control is admin-gated), bias-T, the RTL2832's digital AGC and direct sampling
              are all properties of an RTL dongle. Showing them for another radio is how the
              panel became a hybrid of two receivers. */}
          {/* ★★★ b101 GREYED FOR A LISTENER, NOT HIDDEN (Stuart 12-03): each row asks the server's list for its own key —
              ppm / bias-T / direct sampling are adminGate; the RTL2832's digital AGC is the front end (sharedGate). */}
          {!p.isSpy && isRtl && !p.radio?.noHwGain && <>
          <Text style={styles.section}>FREQUENCY CORRECTION (PPM){ppmLocked ? ` — ${ownerTip}` : ''}</Text>
          {/* ★★ A VALUE THE SERVER HAS NOT STATED IS SHOWN AS UNKNOWN, never as this phone's guess —
              a stepper reading "0 ppm", a bias-T switch reading OFF, on a radio at +12 with DC on its
              feedline is the lie these rows were hidden for once already. Current servers state
              all three (hwinfo `ppm`, `biasT`, `digitalAgc`); only an older one leaves them blank. */}
          {p.ppm === undefined ? (
            <Text style={styles.note}>Not reported by this server — it is set on the server itself.</Text>
          ) : (
          <View style={[styles.stepperRow, ppmLocked && { opacity: 0.45 }]} pointerEvents={ppmLocked ? 'none' : 'auto'}>
            <TouchableOpacity disabled={ppmLocked} style={[styles.stepBtn, slotIf(ppmLocked)(() => p.onPpm((p.ppm ?? 0) - 1)) && kbNav && { borderColor: focusC.ring, borderWidth: 2 }]} onPress={() => p.onPpm((p.ppm ?? 0) - 1)}><Text style={styles.stepBtnTxt}>−</Text></TouchableOpacity>
            <Text style={styles.stepVal}>{p.ppm > 0 ? `+${p.ppm}` : p.ppm} ppm</Text>
            <TouchableOpacity disabled={ppmLocked} style={[styles.stepBtn, slotIf(ppmLocked)(() => p.onPpm((p.ppm ?? 0) + 1)) && kbNav && { borderColor: focusC.ring, borderWidth: 2 }]} onPress={() => p.onPpm((p.ppm ?? 0) + 1)}><Text style={styles.stepBtnTxt}>+</Text></TouchableOpacity>
          </View>
          )}

          <View style={styles.toggleRow}>
            <Text style={styles.toggleLabel}>Bias-T (5V antenna power){biasLocked ? ` — ${ownerTip}` : ''}</Text>
            {p.biasTee === undefined
              ? <Text style={styles.note}>not reported</Text>
              : <Switch value={p.biasTee} onValueChange={p.onBiasTee} disabled={biasLocked} trackColor={{ true: K.abtn, false: '#444' }} thumbColor={p.biasTee ? K.gold : '#ccc'} />}
          </View>
          <View style={styles.toggleRow}>
            <Text style={styles.toggleLabel}>RTL2832 digital AGC{digAgcLocked ? ` — ${ownerTip}` : ''}</Text>
            {p.agc === undefined
              ? <Text style={styles.note}>not reported</Text>
              : <Switch value={p.agc} onValueChange={p.onAgc} disabled={digAgcLocked} trackColor={{ true: K.abtn, false: '#444' }} thumbColor={p.agc ? K.gold : '#ccc'} />}
          </View>

          <Text style={styles.section}>DIRECT SAMPLING{(dsLocked && autoDsLocked) ? ` — ${ownerTip}` : ''}</Text>
          <Seg slot={slotIf(dsLocked && autoDsLocked)}
               options={DS_MODES.filter(d => d.value >= 0 || !!p.onAutoDs).map(d => d.value)}
               value={p.autoDs ? -1 : p.directSampling}
               disabled={(v) => (v === -1 ? autoDsLocked : dsLocked || (!!p.autoDs && autoDsLocked))}
               onChange={(v) => {
                 if (v === -1 ? autoDsLocked : dsLocked || (!!p.autoDs && autoDsLocked)) return;   // ★ b101 the owner's
                 if (v === -1) { p.onAutoDs?.(true); return; }
                 if (p.autoDs) p.onAutoDs?.(false);
                 p.onDirectSampling(v);
               }}
               fmt={(v) => DS_MODES.find(d => d.value === v)?.label ?? String(v)} />
          {p.autoDs && (
            <Text style={styles.note}>
              Auto: below {((p.dsBelowHz ?? 24e6) / 1e6).toFixed(0)} MHz the tuner is switched out and HF comes
              straight off the ADC; above it, the tuner is back in. Now {(p.dsLive ?? p.directSampling) ? 'ON' : 'off'}.
            </Text>
          )}
          {/* ★★★ NAME THE RADIO WHEN WE KNOW IT, rather than hanging the exception off the end of
              advice that has already been given. The generic paragraph ends "not needed on a Blog V4"
              — which is true, and is still four lines AFTER telling the owner of a V4 that their
              radio "needs this ON" (Stuart, 2026-09-22, looking at the Sony TV's V4: "that should
              say this radio is an RTL-SDR V4 and does not require Direct Sampling"). Somebody who
              reads the first sentence and acts on it has been told the wrong thing by us.
              ★★ Same test and same wording as the web client's dsNote — one fact, two readers. */}
          {DS_UNNEEDED_RE.test(p.radio?.model || '') ? (
            <Text style={styles.note}>
              This radio is an {p.radio?.model} and does <Text style={styles.noteStrong}>not</Text> require
              direct sampling: it has an up-converter built in, so short wave, medium wave and long wave
              already arrive through the tuner. Leaving this OFF is correct here — switching it on bypasses
              the tuner and takes the gain controls with it.
            </Text>
          ) : (
            <Text style={styles.note}>
              To receive HF and below — short wave, medium wave and long wave — this radio needs this ON:
              the tuner is switched out and those bands come straight off the ADC, so the gain controls go with
              it. Leave it on and the VHF and UHF bands stay deaf, so turn it off when you come back up. Not
              needed on an RTL-SDR Blog V4, which covers them directly.
            </Text>
          )}
          </>}
          </>)}
          </View>
          {p.isSpy && <Text style={[styles.note, { marginTop: 16 }]}>
            Frequency correction, bias-T, digital AGC and direct sampling are not part
            of the SpyServer protocol — they belong to whoever runs this receiver.
          </Text>}
          {/* ★★ V12 the device benchmark — last, after the radio's own settings, and outside the lock shield above (it is
              about this phone, not the room's radio). Android local hardware only: `bench` is absent everywhere else. */}
          {Platform.OS === 'android' && !!p.bench && (
            <LocalBenchmarkCard bench={p.bench} styles={styles} m={gt.ink.m} fill={K.fill} track={gt.ink.keyBorder} slot={slot} />
          )}
    </>
  );
  if (p.inline) return <View style={styles.inlineBody}>{body}</View>;
  return (
    <Modal visible={p.visible} transparent animationType="slide" onRequestClose={p.onClose}
           supportedOrientations={['portrait', 'landscape', 'landscape-left', 'landscape-right']}>
      {/* ★★★ Transparency OFF: no dim over the live waterfall — the view stays, invisible, so a tap
          outside still closes the sheet. */}
      <TouchableWithoutFeedback onPress={p.onClose}>
        <View style={[styles.backdrop, fp.opaque && styles.backdropNone]} />
      </TouchableWithoutFeedback>
      {/* ★★★ THE KEYBOARD USED TO SIT ON TOP OF THIS SHEET. Focusing the admin-password field
          raised it over a bottom-anchored panel that never moved, leaving "a slither of the top of
          it" visible — you could not see the box you were typing into, let alone the controls
          below (Stuart, 2026-09-02, trying to check VibeAGC on a locked receiver).
          ★★ `padding` on iOS and `height` on Android: the two platforms report the keyboard
             differently, and iOS is the one that overlays rather than resizing the window. The
             wrapper is `pointerEvents: box-none` so the backdrop behind it still takes a tap to
             dismiss — otherwise fixing the keyboard would break closing the sheet.
          ★ The sheet keeps maxHeight 85%, so with the keyboard up it shrinks and its ScrollView
            scrolls; nothing is unreachable, which is the whole complaint. */}
      <KeyboardAvoidingView
        behavior={Platform.OS === 'ios' ? 'padding' : 'height'}
        style={styles.kbWrap} pointerEvents="box-none">
      <DecoderSurface transparency="on">
      <Animated.View style={[{ transform: [{ translateY: sheetDrag.y }] }, styles.sheet, sheetCap, { borderColor: frameBorder, backgroundColor: sheetBg,
        paddingBottom: insets.bottom + 12,
        paddingLeft: 16 + insets.left, paddingRight: 16 + insets.right,  // clear the notch in landscape
      }, metalFrame, metalFrame && { paddingTop: 0 }]}>
        <PopupPlate />
        <PopupHandle drag={sheetDrag} />
        <View style={styles.handleBar}>
          {/* ★ NAME THE ACTUAL RADIO. This said "RTL-SDR Controls" over a panel driving an
              Airspy HF+ (Stuart, 2026-07-27) — which is not just wrong, it tells the user the
              app has misidentified their hardware. The server already reports a model string
              taken from the USB descriptor, i.e. what is written on the box. */}
          {pt.metal ? (
            <Text style={[styles.title, engraveText(pt), styles.titleMetal]} numberOfLines={1}>
              {p.isSpy ? 'SpyServer Controls'
               : p.radio?.model ? `${p.radio.model} Controls`
               : 'Local SDR Controls'}
            </Text>
          ) : (
          <DecoderTitle style={styles.title}>
            {p.isSpy ? 'SpyServer Controls'
             : p.radio?.model ? `${p.radio.model} Controls`
             : 'Local SDR Controls'}
          </DecoderTitle>
          )}
          <DecoderKey tone="close" onPress={p.onClose} hitSlop={10} label="✕" />
        </View>
        <PopupWindow style={styles.bodyWrap} metalStyle={styles.bodyWin}>
        {/* ★ The indicator's lane: the gain / attenuator keys run to the right edge. */}
        <ScrollView contentContainerStyle={[{ paddingBottom: 16 }, scrollLane]}>
          {body}
        </ScrollView>
        </PopupWindow>
      </Animated.View>
      </DecoderSurface>
      </KeyboardAvoidingView>
    </Modal>
  );
}

const SHEET_BG_SOLID = solidOver(C.bg);

/* ★★ Colour by ROLE in the user's colours (2026-10-12; see LocalHardwarePanel): text in the TEXT colour, keys and
 *   switches in the CONTROLS colour, meanings fixed. Built once per token object (PopupTokens are memoised). */
const lhpCache = new WeakMap<PopupTokens, ReturnType<typeof makeLhpStyles>>();
/* ★★★ THE ICOM'S CONTROLS (receive only) — docs/ICOM-SUPPORT-PLAN.md "hwinfo + wire contract for clients".
 *  ★★ EVERY LIST IS THE RADIO'S: modes, FIL widths, spans, ATT steps, preamp, AGC speeds and the RF gain range
 *     come from hwinfo.radio, and the selected value from the radio (hwinfo + the icom status line) — never from
 *     what this panel last sent (feedback_app_no_hardcoded_settings; the shared-dial contract: the radio is the
 *     server state, and its own front panel is another user).
 *  ★★ WHO MAY: tuning (mode, FIL, span, centre/fixed) follows the OWNER LOCK; ATT/preamp/AGC/RF gain/NB/NR/ANF/
 *     scope speed are admin-only unless the owner opened them. A control this listener may not use is NOT drawn
 *     — its STATE is, as a read-only line, so a listener still sees what the radio is doing (the house rule:
 *     hidden, not greyed; and the contract: never let a refused control bounce).
 *  ★ No transmit control exists here or anywhere — the server reports canTransmit:false and has no TX path. */
function IcomSection({ icom, admin, onControl, slot, styles, K, setup }: {
  icom: IcomRadio; admin: boolean; onControl?: (f: IcomControlFields) => void;
  slot: (run: () => void) => boolean; styles: ReturnType<typeof makeLhpStyles>;
  K: { gold: string; abtn: string; fill: string }; setup?: React.ReactNode;
}) {
  const send = (f: IcomControlFields) => onControl?.(f);
  const focusC = useNavFocus();
  const kbNav = useKeyboardMode();
  const slotRing = (on: boolean) => on && kbNav && { borderColor: focusC.ring, borderWidth: 2, borderRadius: 8 };
  const mayTune = icomMayTune(icom, admin);
  const mayRf = icomMayRf(icom, admin);
  const widths = icomFilterWidths(icom);
  const follow = icomFollowNote(icom, admin);
  const banner = icomBanner(icom);
  // ★ RF gain moves on RELEASE only — a drag would queue a CI-V write per pixel on a 3/s serial line.
  const [rfDrag, setRfDrag] = useState<number | null>(null);
  const rfNow = rfDrag ?? icom.rfGainNow;
  const onOff = (b: boolean) => (b ? 'ON' : 'off');
  return (<>
    {!!banner && <Text style={[styles.note, styles.noteBad]}>{banner}</Text>}
    {!!follow && <Text style={[styles.note, styles.noteStrong]}>{follow}</Text>}
    <Text style={styles.note}>
      Receive only. You hear the radio&rsquo;s own audio, through its own filter, AGC and noise reduction, and the
      waterfall is its scope ({icom.scope.points || 475} points{icom.scope.fps > 0 ? `, ${icom.scope.fps.toFixed(0)} lines a second` : ''}).
    </Text>

    <Text style={styles.section}>MODE</Text>
    {mayTune && icom.modes.length ? (
      <Seg slot={slot} options={icom.modes} value={icom.modeNow} fmt={icomModeLabel}
           onChange={(m) => send({ mode: m })} />
    ) : <Text style={styles.stepVal}>{icomModeLabel(icom.modeNow) || '—'}</Text>}

    {icom.filters.length > 0 && (<>
      <Text style={styles.section}>FILTER</Text>
      {mayTune ? (
        <Seg slot={slot} options={icom.filters} value={icom.filNow} fmt={(f) => `FIL${f}`}
             sub={(f) => fmtWidth(widths[f - 1] ?? 0) || undefined}
             onChange={(f) => send({ fil: f })} />
      ) : <Text style={styles.stepVal}>FIL{icom.filNow}{widths[icom.filNow - 1] ? ` · ${fmtWidth(widths[icom.filNow - 1])}` : ''}</Text>}
      <Text style={styles.note}>
        Widths are the radio&rsquo;s factory settings &mdash; if the owner has changed them on the radio, the passband
        shown is approximate.
      </Text>
    </>)}

    {icom.scope.spans.length > 0 && (<>
      <Text style={styles.section}>SCOPE SPAN</Text>
      {mayTune && icom.scope.mode !== 'fixed' ? (
        <Seg slot={slot} options={icom.scope.spans} value={icom.scope.span} fmt={fmtSpan}
             onChange={(sp) => send({ span: sp })} />
      ) : <Text style={styles.stepVal}>{fmtSpan(icom.scope.span)}</Text>}
      <Text style={styles.note}>
        Zoom steps through these spans &mdash; the radio&rsquo;s own. {icom.scope.mode === 'fixed'
          ? 'The scope is in FIXED mode: the window stays put and the dial moves inside it, so the span is set on the radio.'
          : 'The window is centred on the dial.'}
      </Text>
      {mayTune && icom.scope.modes.length > 1 && (
        <Seg slot={slot} options={icom.scope.modes} value={icom.scope.mode}
             fmt={(m) => (m === 'fixed' ? 'FIXED' : m === 'centre' ? 'CENTRE' : m.toUpperCase())}
             onChange={(m) => send({ scopeMode: m })} />
      )}
    </>)}

    <Text style={styles.section}>RF</Text>
    {mayRf ? (<>
      {icom.preamp.length > 1 && (<>
        <Text style={styles.fieldLbl}>Preamp</Text>
        <Seg slot={slot} options={icom.preamp} value={icom.preampNow} fmt={fmtPreamp} onChange={(v) => send({ preamp: v })} />
      </>)}
      {icom.att.length > 1 && (<>
        <Text style={styles.fieldLbl}>Attenuator</Text>
        <Seg slot={slot} options={icom.att} value={icom.attNow} fmt={fmtAtt} onChange={(v) => send({ att: v })} />
      </>)}
      {icom.agc.length > 0 && (<>
        <Text style={styles.fieldLbl}>AGC</Text>
        <Seg slot={slot} options={icom.agc} value={icom.agcNow} fmt={(a) => a.toUpperCase()} onChange={(v) => send({ agc: v })} />
      </>)}
      {icom.rfGain && (<>
        <Text style={styles.fieldLbl}>RF gain</Text>
        <View style={styles.sliderRow}>
          {/* ★ A pad cannot drag a slider: − / + are its slots (a tenth of the range a press), the slider stays for touch. */}
          {(() => {
            const [lo, hi] = icom.rfGain!;
            const stepBy = (d: number) => send({ rfGain: Math.max(lo, Math.min(hi, rfNow + d * Math.max(1, Math.round((hi - lo) / 10)))) });
            return (<>
              <TouchableOpacity style={[styles.stepBtn, slotRing(slot(() => stepBy(-1)))]} onPress={() => stepBy(-1)}>
                <Text style={styles.stepBtnTxt}>−</Text></TouchableOpacity>
              {/* nav-skip: touch-only drag; the − / + beside it are the pad's slots */}
              <Slider style={{ flex: 1, height: 40 }}
                  minimumValue={lo} maximumValue={hi} step={1}
                  value={rfNow}
                  onValueChange={(v: number) => setRfDrag(Math.round(v))}
                  onSlidingComplete={(v: number) => { setRfDrag(null); send({ rfGain: Math.round(v) }); }}
                  minimumTrackTintColor={K.fill} maximumTrackTintColor="#444" thumbTintColor={K.gold} />
              <TouchableOpacity style={[styles.stepBtn, slotRing(slot(() => stepBy(1)))]} onPress={() => stepBy(1)}>
                <Text style={styles.stepBtnTxt}>+</Text></TouchableOpacity>
            </>);
          })()}
          <Text style={styles.sliderEnd}>{rfGainPct(rfNow, icom.rfGain)}%</Text>
        </View>
      </>)}
      {(icom.nb || icom.nr || icom.anf) && (<>
        <Text style={styles.fieldLbl}>The radio&rsquo;s noise controls</Text>
        {([['nb', 'NB', icom.nb, icom.nbNow], ['nr', 'NR', icom.nr, icom.nrNow], ['anf', 'ANF', icom.anf, icom.anfNow]] as const)
          .filter(([, , has]) => has).map(([k, label, , now]) => (
            <View key={k} style={[styles.toggleRow, slotRing(slot(() => send({ [k]: !now } as IcomControlFields)))]}>
              <Text style={styles.toggleLabel}>{label}</Text>
              {/* nav-registered: the row above is this switch's slot (Enter toggles), ring on the row */}
              <Switch value={now} onValueChange={(v) => send({ [k]: v } as IcomControlFields)}
                      trackColor={{ true: K.abtn, false: '#444' }} thumbColor={now ? K.gold : '#ccc'} />
            </View>
          ))}
      </>)}
      {icom.scope.speeds.length > 1 && (<>
        <Text style={styles.fieldLbl}>Scope speed</Text>
        {/* ★ value '' — the radio does not report its sweep speed, so no key is lit (a lit FAST would be a guess). */}
        <Seg slot={slot} options={icom.scope.speeds} value={''}
             fmt={(v) => v.toUpperCase()} onChange={(v) => send({ scopeSpeed: v })} />
        <Text style={styles.note}>The radio does not report its sweep speed, so none is shown as selected.</Text>
      </>)}
    </>) : (
      <Text style={styles.stepVal}>
        {[icom.preamp.length > 1 ? fmtPreamp(icom.preampNow) : '', icom.att.length > 1 ? `ATT ${fmtAtt(icom.attNow)}` : '',
          icom.agcNow ? `AGC ${icom.agcNow.toUpperCase()}` : '',
          icom.rfGain ? `RF ${rfGainPct(icom.rfGainNow, icom.rfGain)}%` : '',
          icom.nb ? `NB ${onOff(icom.nbNow)}` : '', icom.nr ? `NR ${onOff(icom.nrNow)}` : '', icom.anf ? `ANF ${onOff(icom.anfNow)}` : '']
          .filter(Boolean).join(' · ')}
      </Text>
    )}
    {!mayRf && <Text style={styles.note}>The owner sets this radio&rsquo;s RF controls.</Text>}
    {/* ★★ NO POWER ROW (Stuart, 2026-11-05: "the setup should handle it") — power is the Setup page's two settings and
        the owner's POWER ON / POWER OFF on the front door's radio list. */}
    {setup}
  </>);
}

function lhpStyles(pt: PopupTokens) {
  let s = lhpCache.get(pt);
  if (!s) { s = makeLhpStyles(pt); lhpCache.set(pt, s); }
  return s;
}
const makeLhpStyles = (pt: PopupTokens) => StyleSheet.create({
  backdrop: { position: 'absolute', top: 0, left: 0, right: 0, bottom: 0, backgroundColor: 'rgba(0,0,0,0.5)' },
  backdropNone: { backgroundColor: 'transparent' },
  /* ★ Fills the screen so KeyboardAvoidingView has something to shrink; the sheet inside stays
   *  bottom-anchored, so with no keyboard up nothing about the layout changes. */
  kbWrap: { position: 'absolute', left: 0, right: 0, top: 0, bottom: 0, justifyContent: 'flex-end' },
  sheet: { left: 0, right: 0, maxHeight: '85%',
           backgroundColor: C.bg, borderTopLeftRadius: 16, borderTopRightRadius: 16,
           borderWidth: 1, paddingHorizontal: 16, paddingTop: 10 },
  handleBar: { flexDirection: 'row', alignItems: 'center', justifyContent: 'space-between', marginBottom: 8 },
  // ★ Shrinks rather than pushing the close key off a narrow sheet (long USB model strings).
  title: { flexShrink: 1, marginRight: 8 },
  titleMetal: { fontSize: 12, letterSpacing: 2, fontWeight: '700' },
  bodyWrap: { flexShrink: 1 },
  inlineBody: { paddingTop: 4 },   // ★★★ beta97 the map TUNE card's ⌄
  bodyWin: { paddingHorizontal: 10 },
  section: { fontFamily: FONT, fontSize: 10, letterSpacing: 2, color: pt.ink.section, marginTop: 16, marginBottom: 4 },
  segRow: { flexDirection: 'row', flexWrap: 'wrap', gap: 6 },
  seg: { paddingHorizontal: 12, paddingVertical: 6, borderRadius: 6, borderWidth: 1, borderColor: pt.ink.keyBorder, backgroundColor: C.btnBg, alignItems: 'center' },
  segActive: { borderColor: pt.gold.selBorder, backgroundColor: pt.ink.keyBgAct },
  segTxt: { fontFamily: FONT, fontSize: 12, color: pt.ink.key },
  segTxtActive: { color: pt.gold.sel },
  /* ★ Dimmer and smaller than the title, because the LO is the fact and the product name is the
   *  hint — a newcomer finds their box by the name, and everyone else reads past it. Centred so a
   *  two-line button still reads as one control. */
  segSub: { fontFamily: FONT, fontSize: 9, color: pt.ink.key, opacity: 0.7, marginTop: 1, textAlign: 'center' },
  segSubActive: { color: pt.gold.sel, opacity: 0.85 },
  stepperRow: { flexDirection: 'row', alignItems: 'center', gap: 16 },
  stepBtn: { width: 44, height: 36, borderRadius: 6, borderWidth: 1, borderColor: pt.ink.keyBorder, backgroundColor: C.btnBg, alignItems: 'center', justifyContent: 'center' },
  afcBtn: { minWidth: 88, height: 36, paddingHorizontal: 12, borderRadius: 6, borderWidth: 1, borderColor: pt.ink.keyBorder, backgroundColor: C.btnBg, alignItems: 'center', justifyContent: 'center', marginRight: 8 },
  stepBtnTxt: { fontFamily: FONT, fontSize: 20, color: pt.gold.glyph },
  adminCard: { borderWidth: 1, borderColor: 'rgba(255,140,60,0.55)', borderRadius: 8,
               padding: 12, marginBottom: 14, backgroundColor: 'rgba(255,140,60,0.08)' },
  adminCardOk: { borderColor: 'rgba(120,220,140,0.5)', backgroundColor: 'rgba(120,220,140,0.08)' },
  adminTitle: { color: pt.ink.text, fontFamily: FONT, fontSize: 11, letterSpacing: 2, marginBottom: 6 },
  adminRow:  { flexDirection: 'row', alignItems: 'center', gap: 8, marginTop: 10 },
  fieldLbl:  { fontFamily: FONT, fontSize: 12, color: pt.ink.textDim, marginTop: 10, marginBottom: 4 },
  convInput: { borderWidth: 1, borderColor: pt.ink.keyBorder, borderRadius: 6,
               paddingHorizontal: 10, paddingVertical: 8, color: pt.ink.text, fontFamily: FONT, fontSize: 15 },
  convRow:   { flexDirection: 'row', alignItems: 'center', gap: 10 },
  convHalf:  { flex: 1 },
  convDash:  { fontFamily: FONT, fontSize: 13, color: pt.ink.textDim },
  /* ★ Red only while the refusal stands — it clears the moment a new attempt starts (see
   *  onAdminUnlockPw, which resets the flag before it asks), so the box is not permanently
   *  accusing somebody who has since corrected it. */
  adminInputBad: { borderColor: '#ff6b5e', borderWidth: 1.5 },
  adminInput: { flex: 1, borderWidth: 1, borderColor: pt.ink.keyBorder, borderRadius: 6,
                paddingHorizontal: 10, paddingVertical: 8, color: pt.ink.text, fontFamily: FONT, fontSize: 14 },
  adminBtn:  { borderWidth: 1, borderColor: pt.gold.selBorder, borderRadius: 6,
               paddingHorizontal: 14, paddingVertical: 9 },
  adminBtnTxt: { color: pt.gold.sel, fontFamily: FONT, fontSize: 12, letterSpacing: 1 },
  sliderRow: { flexDirection: 'row', alignItems: 'center', gap: 10 },
  sliderEnd: { color: pt.ink.textDim, fontFamily: FONT, fontSize: 12, minWidth: 26, textAlign: 'center' },
  stepVal: { fontFamily: FONT, fontSize: 15, color: pt.gold.value, minWidth: 80, textAlign: 'center' },
  toggleRow: { flexDirection: 'row', alignItems: 'center', justifyContent: 'space-between', marginTop: 16 },
  toggleLabel: { fontFamily: FONT, fontSize: 14, color: pt.ink.textSoft },
  note: { fontFamily: FONT, fontSize: 11, color: pt.ink.textDim, marginTop: 6, fontStyle: 'italic' },
  noteStrong: { color: pt.ink.text, fontWeight: '700' },
  // ★ A refusal / an overload: `bad` — white BOLD on red text (meaningsFor).
  noteBad: meaningText(pt.ink.m, pt.ink.m.bad),
  valBad: meaningText(pt.ink.m, pt.ink.m.bad),
  // ★ The AGC readout line: plain, not italic (it is a reading, not advice); `warn` when the loop has stuck.
  agcLine: { fontFamily: FONT, fontSize: 12, color: pt.ink.textSoft, marginTop: 8 },
  agcLineWarn: meaningText(pt.ink.m, pt.ink.m.warn),
});
