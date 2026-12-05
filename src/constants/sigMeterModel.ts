/**
 * ★★★ THE APP'S ONE SIGNAL-METER MODEL (b101, Stuart 12-05): "signal bar in the app has to work over multiple different
 * server types but it also has to correctly drive things like the squelch on the VibeServers and correctly trigger the
 * correct adaptive NR AGC etc."
 *
 * Until b101 the app drew its bar on a LINEAR −130 … −40 dB map (top ≈ S9+33) while the web's bar is the S-meter scale
 * (sScaleNorm: S1 … S9+60 at their true dB, a tenth of the bar each) — and six places in SDRScreen each carried their own
 * copy of the forward or inverse map for the squelch line and its drags, some on the wrong map for the bar actually on
 * screen (a Kiwi's line on the dBFS map over an OpenWebRX-mapped fill; a VibeServer's line on the dBFS map over the SNR
 * bar). Everything now goes through this file:
 *
 *   THE BAR (SigBarMap, constants/sigBar.ts)
 *     'level'  every ABSOLUTE level, on the web's S-meter scale (sScaleNorm) — calibrated dB + the app's visual trim:
 *                VibeServer / this phone's own radio / rtl_tcp / SpyServer (all through the VibeServer protocol):
 *                    sig.chan (raw dBFS, what the server's squelch compares) + sig.cal (absent → 0, as the web);
 *                KiwiSDR: its S-meter, dBm;  OpenWebRX: its S-meter mapped to dBm (owrxSmeterCal.ts);
 *                Icom: the radio's own S-meter in dBm;  UberSDR: radiod's baseband power (≈ −73 = S9, see SDRScreen).
 *     'snr'    the SNR readout (sigNorm) — UberSDR's channel SNR, or a VibeServer's sig.snr (an older one: chan − floor).
 *     'snrpk'  the SNR readout on a VibeServer that sends sig.snrPk (the DISPLAY SNR) — same curve, its own zones.
 *     'dbf'    the FM-DX tuner screen (dBf / 70) — not a squelch bar, untouched.
 *
 *   THE SQUELCH (SqlGate) — what each backend's gate COMPARES, and so the units its threshold is sent in:
 *     'level'  VibeServer (dBFS, raw, via setSquelchVfo — never the calibrated or trimmed figure), Kiwi (dBm, the
 *              app's own gate on the S-meter), OpenWebRX (its squelch_level, in the same mapped dBm the bar shows; the
 *              adapter converts back to the server's raw).
 *     'snr'    UberSDR's audio gate (`set_audio_gate` min_snr) — in the SNR the meter shows; uberSnrGateWire() turns it
 *              into radiod's own figure for the wire.
 *     'none'   an Icom: the radio squelches, not us — no line, no drag.
 *
 *   A gate in one quantity on a bar in the other goes through `floor` = level − displayed SNR (raw, tracked by the
 *   caller and frozen while a finger is on the bar), the SAME relation the bar's own two readings stand in:
 *     level gate on an SNR bar:  line at sigNorm(thr − floor)   — the fill reaches it exactly when level reaches thr
 *     SNR gate on a level bar:   line at sScale(thr + floor + vg)
 *
 * ★★★ THE INVARIANT (scripts/test_sigMeterModel.ts proves it per backend): for every threshold, the bar's level crosses
 *     the line at exactly the reading where the backend's gate changes state, and a drag to position x sends the value
 *     whose line is drawn at x (sqlFromPos ∘ sqlPos = identity inside the bar).
 * ★★★ DISPLAY ONLY. Nothing here, and nothing that reads the bar, feeds the server's Adaptive NR or AGC: those decide
 *     server-side on sig.snr (the channel SNR); sig.snrPk is drawn and never decided on.
 * The handheld (handheld-ui ui.h sigbar::) and the watches draw their own bars from the phone's 0..1 position — they share
 * the position, not this map, and send squelch back as a position (onSquelchPos → onSquelchDrag → here).
 */
import { meterPos, METER_SCALES, VU_SEGMENTS } from './meters.ts';
import { sigNorm, sigDenorm, type SigBarMap } from './sigBar.ts';
import { VS_SQL_OFF, vsSqlOn } from '../services/vibeSquelch.ts';

// ── The S-meter scale and its exact inverse ─────────────────────────────────────────────────────────────────────────

/** The S-meter bar position (0..1) of a calibrated level — identical to sigBar.ts sScaleNorm (the web's barNormOf). */
export function sPos(db: number): number {
  'worklet';
  return meterPos('smeter', db) / VU_SEGMENTS;
}
/** The exact inverse of sPos on [0, 1] (meterPos is piecewise-linear and strictly increasing there). */
export function sDb(x: number): number {
  const vals = METER_SCALES.smeter.values, n = vals.length;
  const p = Math.max(0, Math.min(1, x)) * VU_SEGMENTS;
  if (p <= 0.5) return vals[0] + (p - 0.5) * (vals[1] - vals[0]);
  if (p >= n - 0.5) return vals[n - 1] + (p - (n - 0.5)) * (vals[n - 1] - vals[n - 2]);
  const i = Math.min(n - 2, Math.floor(p - 0.5));
  return vals[i] + (p - 0.5 - i) * (vals[i + 1] - vals[i]);
}
/** The calibrated levels at the two ends of the bar: S1 − one S-unit (−127) and +60 + half a division (−3). */
export const S_BAR_BOTTOM_DB = sDb(0);
export const S_BAR_TOP_DB = sDb(1);

/** A reading → bar position (0..1, clamped) on `map`. 'level' takes calibrated + trimmed dB; the SNR maps SNR dB. */
export function barPos(map: SigBarMap, v: number): number {
  if (!Number.isFinite(v)) return 0;
  switch (map) {
    case 'level': return Math.max(0, Math.min(1, sPos(v)));
    case 'dbf':   return Math.max(0, Math.min(1, v / 70));
    default:      return sigNorm(v);
  }
}
/** The exact inverse of barPos inside the bar. */
export function barValue(map: SigBarMap, x: number): number {
  const c = Math.max(0, Math.min(1, x));
  switch (map) {
    case 'level': return sDb(c);
    case 'dbf':   return c * 70;
    default:      return sigDenorm(c);
  }
}

// ── Which backend, which bar, which gate ────────────────────────────────────────────────────────────────────────────

/** 'vibe' = everything on the VibeServer protocol: a VibeServer, this phone's own radio, rtl_tcp, SpyServer. */
export type MeterBackend = 'vibe' | 'kiwi' | 'owrx' | 'icom' | 'ubersdr';
export type SignalMode = 'snr' | 'smeter' | 'dbfs';
export type SqlGate = 'level' | 'snr' | 'none';

export function meterBackendOf(o: { isLocal: boolean; isKiwi: boolean; isOwrx: boolean; icom: boolean }): MeterBackend {
  return o.icom ? 'icom' : o.isKiwi ? 'kiwi' : o.isOwrx ? 'owrx' : o.isLocal ? 'vibe' : 'ubersdr';
}
/** Does this backend have a channel SNR to draw an SNR bar from? Kiwi / OpenWebRX do not (the app forces S-meter
 *  there), and an Icom's meter is always the radio's own. */
export function backendHasSnr(b: MeterBackend): boolean { return b === 'vibe' || b === 'ubersdr'; }
/** The bar's map for a backend, readout mode, and whether the VibeServer sends the display SNR (sig.snrPk). */
export function barMapFor(b: MeterBackend, mode: SignalMode, snrIsPk = false): SigBarMap {
  if (mode !== 'snr' || !backendHasSnr(b)) return 'level';
  return snrIsPk ? 'snrpk' : 'snr';
}
export function sqlGateOf(b: MeterBackend): SqlGate {
  return b === 'ubersdr' ? 'snr' : b === 'icom' ? 'none' : 'level';
}
/** The value each backend's squelch takes for OFF. */
export function sqlOffOf(b: MeterBackend): number {
  return b === 'vibe' ? VS_SQL_OFF : b === 'kiwi' ? -130 : b === 'owrx' ? -150 : -999;
}
/** Is a threshold ON for this backend (each has its own off sentinel)? */
export function sqlIsOn(b: MeterBackend, thr: number): boolean {
  if (!Number.isFinite(thr)) return false;
  switch (b) {
    case 'vibe':    return vsSqlOn(thr);
    case 'kiwi':    return thr > -130;
    case 'owrx':    return thr > -130;
    case 'ubersdr': return thr > -999;
    default:        return false;
  }
}

// ── One frame's geometry, and the squelch on it ─────────────────────────────────────────────────────────────────────

export interface MeterFrame {
  /** The bar on screen this frame. */
  map: SigBarMap;
  /** Added to every drawn level: the visual trim + a VibeServer's sig.cal. Never in a gate. */
  vg: number;
  /** level − displayed SNR, in the gate's raw level units (tracked and smoothed by the caller); NaN = not known yet. */
  floor: number;
}
const isSnrMap = (m: SigBarMap) => m === 'snr' || m === 'snrpk';
const known = (f: number) => Number.isFinite(f) && f > -900;

/** The bar position of the level reading itself (raw level / displayed SNR), as the fill draws it. */
export function levelPos(fr: MeterFrame, levelRaw: number, snrShow: number): number {
  return isSnrMap(fr.map) ? barPos(fr.map, snrShow) : barPos(fr.map, levelRaw + fr.vg);
}

/** A threshold (in the gate's own units) → its line on the bar; −1 = cannot be placed (no floor yet / no gate). */
export function sqlPos(gate: SqlGate, fr: MeterFrame, thr: number): number {
  if (gate === 'none' || !Number.isFinite(thr) || fr.map === 'dbf') return -1;
  if (gate === 'level') {
    if (!isSnrMap(fr.map)) return barPos('level', thr + fr.vg);
    return known(fr.floor) ? barPos(fr.map, thr - fr.floor) : -1;
  }
  if (isSnrMap(fr.map)) return barPos(fr.map, thr);
  return known(fr.floor) ? barPos('level', thr + fr.floor + fr.vg) : -1;
}
/** A position on the bar (0..1) → the threshold to send, in the gate's own units; null = no honest answer yet. */
export function sqlFromPos(gate: SqlGate, fr: MeterFrame, x: number): number | null {
  if (gate === 'none' || !Number.isFinite(x) || fr.map === 'dbf') return null;
  if (gate === 'level') {
    if (!isSnrMap(fr.map)) return barValue('level', x) - fr.vg;
    return known(fr.floor) ? barValue(fr.map, x) + fr.floor : null;
  }
  if (isSnrMap(fr.map)) return barValue(fr.map, x);
  return known(fr.floor) ? barValue('level', x) - fr.vg - fr.floor : null;
}
/** The threshold in the READOUT's quantity (the LED ring / analogue red hand — constants/meters.ts sqlVal): SNR dB in
 *  SNR mode, the trimmed level otherwise. NaN = not expressible yet. */
export function sqlReadout(gate: SqlGate, fr: MeterFrame, snrReadout: boolean, thr: number): number {
  if (gate === 'none' || !Number.isFinite(thr)) return NaN;
  if (gate === 'level') return snrReadout ? (known(fr.floor) ? thr - fr.floor : NaN) : thr + fr.vg;
  return snrReadout ? thr : (known(fr.floor) ? thr + fr.floor + fr.vg : NaN);
}
/** Is the gate closed at this reading? (levelRaw for a level gate, the channel SNR for an SNR gate.) */
export function sqlClosed(b: MeterBackend, thr: number, reading: number): boolean {
  return sqlIsOn(b, thr) && Number.isFinite(reading) && reading < thr;
}

// ── UberSDR's wire figure ───────────────────────────────────────────────────────────────────────────────────────────

/** The filter width the app's UberSDR SNR is referred to (SDRScreen: bb − N0 − 10·log10(width), floored at 100 Hz). */
export function uberSnrBwDb(bwLo: number, bwHi: number): number {
  return 10 * Math.log10(Math.max(100, Math.abs(bwHi - bwLo)));
}
/**
 * ★★★ THE SNR GATE ON AN UBERSDR, IN RADIOD'S OWN FIGURE. The server compares its audio-stream SNR — bb − N0, the raw
 * figure the app receives in VibeSignal — against min_snr. The app's meter shows bb − N0 − 10·log10(filter width) since
 * b101 (30f36c1df), but the gate kept sending the old fixed +30 (the 1 kHz figure), so on a 2.7 kHz SSB filter the audio
 * opened 4.3 dB below the line, on a 10 kHz AM filter 10 dB below. The wire value is the exact inverse of the meter's
 * conversion, so the line on the bar IS the opening point; it is re-sent when the filter width changes.
 */
export function uberSnrGateWire(thrSnr: number, bwLo: number, bwHi: number): number {
  if (!(thrSnr > -999)) return -999;
  return Math.round((thrSnr + uberSnrBwDb(bwLo, bwHi)) * 10) / 10;
}
