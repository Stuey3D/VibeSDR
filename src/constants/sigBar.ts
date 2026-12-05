/**
 * ★★★ THE SIGNAL BAR'S COLOUR ZONES — ONE GRADIENT FIXED TO THE BAR'S FULL SCALE (Stuart, 2026-12-02).
 *
 * "the way the colours collapse so that there is green even on super low signal — it should be red amber green red.
 *  The colours should blend but only at FIXED POINTS on the bar, so low signal is only red, moderate signal is red into
 *  amber, strong is red into amber into green, and too-strong overload should be red into amber into green but the top
 *  of the green is a hard stop and the red is a clear overload situation. Red at the bottom = signal poor due to being
 *  too low, red at the top = signal poor due to being too strong and potentially distorting the audio / clipping the
 *  receiver."
 *
 * Until 12-02 every client drew its gradient across the FILLED part only, so the whole red → green ramp squeezed into
 * whatever width the level gave and a weak signal's tip was green. Now the gradient spans the WHOLE TRACK and the level
 * only REVEALS it: the colour at the tip is the colour of that place on the scale, whatever the level.
 *
 * The zones are placed BY READING (S-units, or SNR dB on an SNR bar), never by %, and each client maps them through its
 * own bar's level → position function (web: barNormOf, the S scale; app: the bar map of the current readout — the
 * same S scale on every absolute level since b101, sigMeterModel.ts):
 *   bottom → S3          red only (deep red deepening to red)
 *   S3 → S6              red blending into amber
 *   S6 → S9              amber blending into green
 *   S9 → the edge        solid green
 *   the edge → top       HARD edge (no blend) to overload red
 *
 * ★★★ THE OVERLOAD EDGE IS A RAW dBFS FIGURE, NOT AN S NUMBER (Stuart, 2026-12-02: "the overload should be based on the
 *  dBFS reading, not the S number. We already know what dBFS the radios are targeting"). A VibeServer sends, per radio,
 *  `sig.ovlDbfs`: the RAW channel level (ADC-referred, the squelch's own reference) at which its converter is driven as
 *  hard as the server's own gain loop would put it (RSP −20, RTL −6, RX888 −6, others −20 — meterOvlDbfs in
 *  local_sdr_shim.cpp). The bar draws the edge at ovlDbfs + cal (+ the app's visual trim) — the SAME calibration as the
 *  reading — so it MOVES WITH THE GAIN: at low gain the green runs further before the edge. ovlEdgeDb() below.
 *  ★ No `ovlDbfs` (an older VibeServer, an Icom, SpyServer) and every OTHER server type (OpenWebRX, Kiwi, UberSDR, WebSDR,
 *    FM-DX) → the fixed S9+40 edge, exactly as before (Stuart 12-02: safe defaults there, nothing invented).
 * ★★★ AND THE CONVERTER'S OWN OVERLOAD — `sig.adcOvl`, sent only where the server KNOWS (RSP power-overload, corroborated;
 *  RTL samples on the rail while VibeAGC measures; RX888 clip counter). While it holds, and SIG_BAR_ADC_OVL_HOLD_MS after,
 *  the WHOLE revealed bar is overload red (sigBarAdcOvlStops): "the red is a clear overload situation".
 * C++ twin: handheld-ui/src/ui.h (sigbar::), Swift: the watches' SignalGradient — keep all three in step.
 * Squelch is NOT touched by any of this: the bar is a visual, the gate and its thresholds never read these numbers.
 */
import { S9_DB, DB_PER_S_UNIT, meterPos, VU_SEGMENTS } from './meters.ts';

/** A zone set: the four readings where the colour changes, in the bar's own quantity, strictly increasing. */
export interface SigBarZones {
  /** Top of the red-only zone (the red → amber blend starts here). */
  redTo: number;
  /** Full amber (the amber → green blend starts here). */
  amberAt: number;
  /** Full green. */
  greenAt: number;
  /** The hard edge: overload red from here to the top. */
  overloadFrom: number;
}

const sDb = (n: number) => S9_DB - DB_PER_S_UNIT * (9 - n);

/** ★ On a LEVEL bar (S-meter scale, calibrated dB: S9 = −73, 6 dB per S-unit): S3 · S6 · S9 · S9+40. */
export const SIG_BAR_ZONES_DB: SigBarZones = { redTo: sDb(3), amberAt: sDb(6), greenAt: sDb(9), overloadFrom: S9_DB + 40 };

/** ★ On an SNR bar (the app's SNR readout) there are no S-units, so the zones are SNR dB on the printed SNR scale
 *  (constants/meters.ts METER_SCALES.snr): 10 dB weak → 15 → 20 dB solid copy (the printed scale's top of the green) →
 *  50 dB, where that scale's red-zone monsters start. */
export const SIG_BAR_ZONES_SNR: SigBarZones = { redTo: 10, amberAt: 15, greenAt: 20, overloadFrom: 50 };
/** ★★★ b101 On a VibeServer's DISPLAY SNR (`sig.snrPk`: the strongest component over the floor in 100 Hz — not a channel
 *  SNR) the same bar reads higher: an SSB voice +8…+15 dB over its channel SNR, an AM carrier ~+20 (measured 12-02, RX888:
 *  noise alone 4, a just-readable 40 m LSB 12–23, BBC 909 kHz 64). So: red to 18, amber at 26, green from 35 — the sigNorm
 *  knee, 0.8 of the bar. No overload edge: an SNR cannot see a converter overloading, and here a strong local is
 *  50–65 dB as a matter of course (the converter's own overload still reds the bar where the server says so). */
export const SIG_BAR_ZONES_SNR_PK: SigBarZones = { redTo: 18, amberAt: 26, greenAt: 35, overloadFrom: 80 };

/** ★ The hold after the last `sig.adcOvl`. ★★★ b101 (Stuart 12-02) the SERVER now debounces and holds the flag itself
 *  (vibe_adc_ovl_gate.h: handled AGC clips never raise it; once up it is sent on every `sig` frame for ≥ 3 s and until
 *  3 s clean), so this only bridges a late frame — it never cuts a held flag short. An older server sends the raw flag
 *  (≤ 0.5 s), and this keeps that one-frame overload visible as before. */
export const SIG_BAR_ADC_OVL_HOLD_MS = 1000;
/** ★★★ b101 THE WORD WHERE THERE IS NO BAR TO TURN RED (Stuart 12-02): under the LED VU and the ANALOGUE needle the
 *  mode box's reading shows this, in the face's warning colour (the squelch's red — neon under Nixie), for exactly as
 *  long as `sig.adcOvl` holds, then the number returns. "OVER" fits every face: the VFD's segment readout is sized for
 *  "S9+99" (five cells) and the dot readout's value field for five. Fixed cells: segField SEG_READ_OVER, dotField
 *  DOT_READ_OVER. Only the app has bar-less meters: the web, the handheld and the watches always draw a bar. */
export const SIG_OVL_WORD = 'OVER';

/**
 * ★★★ THE OVERLOAD EDGE ON THE BAR'S CALIBRATED SCALE: the raw dBFS edge plus the reading's own calibration (and the
 * app's visual trim, which every drawn level carries). undefined = no edge sent → the zone set's fixed S9+40.
 * Rounded to 0.5 dB so a client rebuilding its gradient on a change does so only when it is really moving.
 */
export function ovlEdgeDb(ovlDbfs: number | undefined | null, calDb = 0, trimDb = 0): number | undefined {
  if (ovlDbfs == null || !Number.isFinite(ovlDbfs)) return undefined;
  const e = ovlDbfs + (Number.isFinite(calDb) ? calDb : 0) + (Number.isFinite(trimDb) ? trimDb : 0);
  return Math.round(e * 2) / 2;
}

/** A zone set with its overload edge moved to `edge` (same quantity as the zones); undefined = unchanged. */
export function zonesWithEdge(zones: SigBarZones, edge: number | undefined | null): SigBarZones {
  return edge == null || !Number.isFinite(edge) ? zones : { ...zones, overloadFrom: edge };
}

/** ★★ The converter actually overloaded: the whole revealed bar in overload red (two stops — a solid fill). */
export function sigBarAdcOvlStops(colours: SigBarColours = SIG_BAR_COLOURS): { colors: string[]; positions: number[] } {
  return { colors: [colours[4], colours[4]], positions: [0, 1] };
}
export function sigBarAdcOvlCss(colours: SigBarColours = SIG_BAR_COLOURS): string {
  return `linear-gradient(90deg, ${colours[4]} 0%, ${colours[4]} 100%)`;
}

/** The five colours, in order: deep red (bottom), red (top of the red zone), amber, green, overload red.
 *  The meter's own colours since 12-02 (also the Traffic Light waterfall palette — which stays as it is). */
export type SigBarColours = readonly [string, string, string, string, string];
export const SIG_BAR_COLOURS: SigBarColours = ['#bb1100', '#ff4400', '#ffaa00', '#00dd44', '#ff1a00'];

/** ★ The S-meter bar position (0..1) of a calibrated level — the app's printed S1 … +60 scale (meterPos 'smeter'), which
 *  is exactly the web bar's barNormOf. */
export function sScaleNorm(db: number): number {
  return meterPos('smeter', db) / VU_SEGMENTS;
}

/**
 * ★★ The full-track gradient: colours and positions (0..1 of the WHOLE track) for a bar whose level → position map is
 * `posOf`. The overload edge is a doubled stop (green and overload red at one position) — a hard line, no blend. A zone
 * the bar cannot reach (e.g. an app bar that tops out below S9+40) is simply past 1 and not drawn: never squeezed in.
 */
export function sigBarStops(posOf: (v: number) => number, zones: SigBarZones = SIG_BAR_ZONES_DB,
                            colours: SigBarColours = SIG_BAR_COLOURS): { colors: string[]; positions: number[] } {
  const c = (v: number) => Math.max(0, Math.min(1, posOf(v)));
  const a = c(zones.redTo), b = Math.max(a, c(zones.amberAt)), g = Math.max(b, c(zones.greenAt));
  const rawO = posOf(zones.overloadFrom);
  const colors = [colours[0], colours[1], colours[2], colours[3]];
  const positions = [0, a, b, g];
  if (rawO < 1) {
    const o = Math.max(0, rawO);
    if (o < g) {
      /* ★ b101 a MOVING edge can land below S9 (a radio at very high gain: its converter fills before the S-reading gets
       *  there). Honest, not squeezed: the gradient stops where the edge is, in the colour it has reached there. */
      let k = 1;
      while (k < positions.length && positions[k] <= o) k++;
      const p0 = positions[k - 1], p1 = positions[k], t = p1 > p0 ? (o - p0) / (p1 - p0) : 0;
      const at = mixHex(colors[k - 1], colors[k], t);
      colors.length = k; positions.length = k;
      colors.push(at, colours[4], colours[4]);
      positions.push(o, o, 1);
    } else {
      colors.push(colours[3], colours[4], colours[4]);
      positions.push(o, o, 1);
    }
  } else {
    colors.push(colours[3]);
    positions.push(1);
  }
  return { colors, positions };
}

/** #rrggbb between two #rrggbb colours (t 0..1). */
function mixHex(x: string, y: string, t: number): string {
  const p = (h: string) => [1, 3, 5].map(i => parseInt(h.slice(i, i + 2), 16));
  const A = p(x), B = p(y);
  return '#' + A.map((v, i) => Math.round(v + (B[i] - v) * Math.max(0, Math.min(1, t))).toString(16).padStart(2, '0')).join('');
}

/** The same as a CSS `linear-gradient(90deg, …)` (the web's #mSig). */
export function sigBarCss(posOf: (v: number) => number, zones: SigBarZones = SIG_BAR_ZONES_DB,
                          colours: SigBarColours = SIG_BAR_COLOURS): string {
  const { colors, positions } = sigBarStops(posOf, zones, colours);
  return `linear-gradient(90deg, ${colors.map((col, i) => `${col} ${(positions[i] * 100).toFixed(2)}%`).join(', ')})`;
}

/**
 * ★★ THE PEAK TICK — the app's standard bar's peak-hold (moved here from SDRScreen 12-02 so the web bar shares it).
 * Per meter frame: a level at or above the peak takes it and re-arms the hold (15 frames); then the peak falls 0.02 of
 * the bar per frame. Drawn as a 2 px tick centred on the peak, shown once it is more than 2 px in (peakTickX / peakTickOn).
 */
export interface PeakState { peak: number; hold: number }
export const PEAK_HOLD_FRAMES = 15;
export const PEAK_DECAY_PER_FRAME = 0.02;
export function peakStep(st: PeakState, level: number): void {
  if (level >= st.peak) { st.peak = level; st.hold = PEAK_HOLD_FRAMES; }
  else if (st.hold > 0) st.hold--;
  else st.peak = Math.max(0, st.peak - PEAK_DECAY_PER_FRAME);
}
/** The tick's left edge in px on a track `width` wide (2 px wide, centred on the peak). */
export function peakTickX(peak: number, width: number): number {
  'worklet';
  return width * Math.min(1, Math.max(0, peak)) - 1;
}
/** Shown only once the peak is more than 2 px into the track. */
export function peakTickOn(peak: number, width: number): boolean {
  'worklet';
  return peakTickX(peak, width) + 1 > 2;
}

// ── The app bar's maps (moved verbatim from SDRScreen 12-02 so SignalCanvas can place the zones on them) ─────────────

/* SNR-bar compression — the skin's sigNorm curve (30/60@0.8/80) shifted down 30dB: upstream UberSDR's S-meter reads
 * radiod's raw audio-stream SNR which FLOORS at ~30dB with no signal (madpsy/ka9q_ubersdr#77); ours comes from spectrum
 * bins (the correct source), so no-signal ≈ 0-5dB. Same shape: 30dB of span to the knee at 0.8 fill, top fifth
 * compressed for 45-55dB monsters. ★ The squelch line and its drags use these too — the maths is unchanged by the move. */
const SIG_FLOOR = 5, SIG_KNEE = 35, SIG_KNEE_FILL = 0.8, SIG_CEIL = 55;
export function sigNorm(v: number): number {
  if (v <= SIG_FLOOR) return 0;
  if (v >= SIG_CEIL)  return 1;
  if (v <= SIG_KNEE)
    return SIG_KNEE_FILL * (v - SIG_FLOOR) / (SIG_KNEE - SIG_FLOOR);
  return SIG_KNEE_FILL +
         (1 - SIG_KNEE_FILL) * (v - SIG_KNEE) / (SIG_CEIL - SIG_KNEE);
}
/** The exact inverse of sigNorm — bar fraction back to dB. Piecewise-linear, so this is exact,
 *  not an approximation. Needed by the draggable squelch ball: the user grabs a POSITION on the
 *  meter and the backend needs the dB it stands for. */
export function sigDenorm(x: number): number {
  if (x <= 0) return SIG_FLOOR;
  if (x >= 1) return SIG_CEIL;
  if (x <= SIG_KNEE_FILL)
    return SIG_FLOOR + (SIG_KNEE - SIG_FLOOR) * x / SIG_KNEE_FILL;
  return SIG_KNEE +
         (SIG_CEIL - SIG_KNEE) * (x - SIG_KNEE_FILL) / (1 - SIG_KNEE_FILL);
}

/** ★ dBf on the FM-DX tuner bar (level = dBf / 70): 15 weak → 25 → 40 dBf solid stereo → 65 dBf, a local blasting the
 *  tuner's front end. No S-units on an FM tuner, so dBf as its printed scale (METER_SCALES.dbf) reads. */
export const SIG_BAR_ZONES_DBF: SigBarZones = { redTo: 15, amberAt: 25, greenAt: 40, overloadFrom: 65 };

/**
 * ★★ WHICH MAP THE APP'S BAR IS DRAWN ON (SDRScreen's `norm`, the same one the squelch line is placed on — the model and
 * its squelch maths: constants/sigMeterModel.ts):
 *   'level' every ABSOLUTE level — ★★★ b101 the web's S-meter scale (sScaleNorm), so the app's bar and the web's are the
 *           same bar (it was a linear −130 … −40 map that topped out at S9+33, 3 dB above the web's S9+30 mark and
 *           nothing like its shape). Calibrated level (raw + trim + cal) on a VibeServer; Kiwi / OpenWebRX / Icom dBm;
 *           UberSDR baseband power. The fixed S9+40 edge is now ON the bar (85 %), as on the web; a VibeServer's moving
 *           edge replaces it. (Was 'dbfs' + 'owrx' — OpenWebRX's S-meter is mapped to dBm since 2026-10-13.)
 *   'snr'   the SNR readout, sigNorm — zones in SNR dB (SIG_BAR_ZONES_SNR).
 *   'snrpk' the SNR readout on a VibeServer that sends `sig.snrPk` (the display SNR), sigNorm — SIG_BAR_ZONES_SNR_PK.
 *   'dbf'   the FM-DX tuner screen, dBf / 70.
 */
export type SigBarMap = 'level' | 'snr' | 'snrpk' | 'dbf';
export function appBarStops(map: SigBarMap, colours: SigBarColours = SIG_BAR_COLOURS, edge?: number) {
  /* ★★★ b101 `edge` — the overload edge in THIS map's own quantity (SDRScreen: a VibeServer radio that sends
   *  sig.ovlDbfs — calibrated dB on 'level', SNR dB on 'snr'). Undefined (every other server type: Stuart 12-02, safe
   *  defaults) → the fixed S9+40 edge; always on 'dbf'. */
  /* ★★★ b101 'snrpk' (the display SNR, sig.snrPk) takes NO edge — its own zones (SIG_BAR_ZONES_SNR_PK) have no
   *  overload band; `edge` is ignored there. */
  switch (map) {
    case 'level': return sigBarStops(sScaleNorm, zonesWithEdge(SIG_BAR_ZONES_DB, edge), colours);
    case 'dbf':   return sigBarStops(v => v / 70, SIG_BAR_ZONES_DBF, colours);
    case 'snrpk': return sigBarStops(sigNormOpen, SIG_BAR_ZONES_SNR_PK, colours);
    default:      return sigBarStops(sigNormOpen, zonesWithEdge(SIG_BAR_ZONES_SNR, edge), colours);
  }
}

/**
 * ★★ THE EDGE ON THE APP's SNR BAR. An SNR has no dBFS, but a VibeServer sends both: the channel's raw level (sig.chan)
 * and its SNR, so the noise under it is chan − snr and the raw edge is reached at SNR = snr + (ovlDbfs − chan). Rounded
 * to 2 dB — the noise estimate breathes, and the gradient should not rebuild on every breath.
 */
export function snrOvlEdge(ovlDbfs: number | undefined | null, chanDb: number, snrDb: number): number | undefined {
  if (ovlDbfs == null || !Number.isFinite(ovlDbfs) || !Number.isFinite(chanDb) || !Number.isFinite(snrDb)) return undefined;
  return Math.round((snrDb + ovlDbfs - chanDb) / 2) * 2;
}
/** sigNorm without its clamp at the ceiling, so a zone past the top reads past 1 (sigBarStops then leaves it out). */
function sigNormOpen(v: number): number {
  return v >= SIG_CEIL ? 1 + (v - SIG_CEIL) / (SIG_CEIL - SIG_KNEE) : sigNorm(v);
}
