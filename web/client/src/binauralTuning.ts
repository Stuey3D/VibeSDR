/**
 * binauralTuning.ts — ★★ b101 BINAURAL TUNING on the web page, ported from the app (src/services/binauralOffset.ts drives
 * the native vibedsp/binaural.h there). Fetched the first time the switch goes on (main.ts binTuneMod) — the offset code
 * and the app's tables are not in the first visit.
 *
 * WHAT IT DOES: the mono audio leans toward the ear on the side the signal is — above the dial → right, tune up — and comes
 * back to the centre as you tune onto it. Inside the dead zone it never leans. Measured HERE, from the spectrum frames the
 * page already has; the server does nothing for it.
 *   • AM / SAM: the carrier peak against the dial. CW: the peak against the passband centre. NFM / WFM: the power
 *     centroid. All three use the app's own spectrumOffset + BinauralTracker (the fade hold, the jump check, the smoothing).
 *   • SSB: ★★★ 12-21 THE APP'S OWN ESTIMATOR, from the audio (ssbProbe.ts: vibedsp/binaural.cpp + ssb_offset.cpp as
 *     WebAssembly — Stuart: web binaural "very hit or miss compared to the app"), with native's hysteresis (lean from
 *     centred only past kSsbEnterHz 90, or at once when the dial moved; centre only inside the dead zone). While it has
 *     no answer yet: the waterfall cue (SsbCoarse, ±150-200 Hz) with native's hand-off rules (seed ≥ 150 Hz, follow past
 *     100 Hz, release under 100 Hz, lean by |cue| − 100 Hz) — as before 12-21, when the cue was all the web had.
 *     ★ Two voices in the passband (the cue's second voice): native places each by its own frequency (BinauralSpread);
 *       a single pan cannot, so the web centres instead of leaning toward one.
 * THE PAN LAW is binaural.h's: binauralPanFor (smoothstep from the dead zone to full) and binauralPanForSsb (the two-step
 * SSB curve), and the far ear drops by up to kMaxDropDb (10 dB) at full lean — the near ear stays at its level. The
 * interaural delay and head-shadow shelf of the native effect are not ported (a StereoPannerNode is level only).
 * ★ Pure (no DOM, no Web Audio): scripts/test-web-binaural.ts runs it under node with synthetic bins.
 */
import { BinauralTracker, BIN_SRC_SSB_USB, BIN_SRC_SSB_LSB, BIN_SRC_NONE, type BinauralSink, type SpecGeom }
  from '../../../src/services/binauralOffset.ts';
import { OnSignalGate, sigFamily, BINAURAL_XFADE_SEC } from '../../../src/services/binauralModes.ts';
/** ★★★ b101 the layers' crossfade as a setTargetAtTime time constant (≈ 3·tau settles: BINAURAL_XFADE_SEC). */
export const XFADE_TAU_SEC = BINAURAL_XFADE_SEC / 3;

/** binaural.h binauralPanFor: 0 inside ±dead, a smoothstep to ±1 at ±full; + = lean right. */
export function panFor(off: number, dead: number, full: number): number {
  if (!Number.isFinite(off)) return 0;
  const d = Math.max(0, dead), f = Math.max(d + 1, full), x = Math.abs(off);
  if (x <= d) return 0;
  const u = Math.min(1, (x - d) / (f - d)), s = u * u * (3 - 2 * u);
  return off > 0 ? s : -s;
}
const KNEE_AT = 0.158, KNEE_PAN = 0.30;   // binaural.h kSsbKneeAt / kSsbKneePan
/** binaural.h binauralPanForSsb: to 30 % by the knee (200 Hz at 50 / 1000), then on to full. */
export function panForSsb(off: number, dead: number, full: number): number {
  if (!Number.isFinite(off)) return 0;
  const d = Math.max(0, dead), f = Math.max(d + 2, full), x = Math.abs(off);
  if (x <= d) return 0;
  const knee = d + KNEE_AT * (f - d);
  const ss = (u: number) => { u = Math.min(1, Math.max(0, u)); return u * u * (3 - 2 * u); };
  const s = KNEE_PAN * ss((x - d) / (knee - d)) + (1 - KNEE_PAN) * ss((x - knee) / (f - knee));
  return off > 0 ? s : -s;
}

/** binaural.h BinauralSpatialiser: the far ear's drop at full lean, and the glide's time constant. */
export const MAX_DROP_DB = 10;
export const PAN_TAU_SEC = 0.12;
/** binaural.h kSsbEnterHz: an ESTIMATE starts a lean from centred only beyond this (the dial moving starts one at once). */
const SSB_ENTER_HZ = 90;
// binaural.h BinauralTuning's coarse-cue rules
const COARSE_MIN_HZ = 150, COARSE_FOLLOW_HZ = 100, COARSE_RELEASE_HZ = 100, COARSE_SHRINK_HZ = 100;

/** A lean (−1…+1) → a StereoPannerNode's pan (on a MONO input) and the make-up gain after it, so the NEAR ear keeps its
 *  level and the FAR ear drops by MAX_DROP_DB × |lean|. 0 → pan 0, make-up √2 (the panner's centre is −3 dB per ear). */
export function pannerFor(lean: number): { pan: number; makeup: number } {
  const drop = MAX_DROP_DB * Math.min(1, Math.abs(lean));
  const th = Math.atan(Math.pow(10, drop / 20));   // near / far = tan θ, θ = (pan' + 1)·π/4
  const p = (4 * th) / Math.PI - 1;
  return { pan: lean < 0 ? -p : p, makeup: 1 / Math.sin(th) };
}

/** One per page: the app's tracker, with a sink that keeps what native would have been told, turned into a lean. */
export class WebBinauralTuning {
  private src = BIN_SRC_NONE; private dead = 15; private full = 300;
  private given = 0; private givenOk = false;
  private cue = NaN; private cueOk = false;       // the coarse SSB cue (absolute carrier, Hz)
  private held = NaN;                              // the cue as held (absolute), NaN = not leaning
  private two = false;                             // the waterfall sees a second voice
  private fineLean = false;                        // ★★★ 12-21 the estimator's lean hysteresis (native lean_)
  private lastTune = NaN;
  private tracker: BinauralTracker;
  /** ★★★ b101 the listener is ON the signal (binauralModes.ts OnSignalGate) — Binaural AM / I/Q take the ears then. */
  onSignal = false;
  private gate = new OnSignalGate();
  constructor() {
    const sink: BinauralSink = {
      setBinauralSource: (s, d, f) => { if (s !== this.src) { this.held = NaN; this.givenOk = false; } this.src = s; this.dead = d; this.full = f; },
      setBinauralOffset: (hz, ok) => { this.given = hz; this.givenOk = ok; },
      setBinauralSsbHint: (hz, ok) => { this.cue = hz; this.cueOk = ok; },
      setBinauralSsbHint2: (_hz, ok) => { this.two = ok; },
    };
    this.tracker = new BinauralTracker(sink);
  }
  reset(): void { this.tracker.reset(); this.gate.reset(); this.onSignal = false; this.held = NaN; this.givenOk = false; this.cueOk = false; this.two = false; this.fineLean = false; }
  /** One spectrum frame → the lean (−1…+1, + = right). `now` injectable for the test. `fine` = the SSB estimator's
   *  offset of the voice from the dial NOW (ssbProbe.ts offsetAt; + = above), NaN = none. */
  onFrame(bins: ArrayLike<number>, g: SpecGeom, mode: string, now: number = Date.now(), fine: number = NaN): number {
    const moved = Number.isFinite(this.lastTune) && Math.abs(g.tuneHz - this.lastTune) >= 1;
    this.lastTune = g.tuneHz;
    const r = this.tracker.onFrame(bins, g, mode, now);
    this.onSignal = this.gate.step(sigFamily(mode), g.tuneHz, r, this.tracker.present, now,
                                   { binHz: bins.length > 0 ? g.bwHz / bins.length : 0, passHz: Math.abs(g.hi - g.lo) });
    if (this.src === BIN_SRC_SSB_USB || this.src === BIN_SRC_SSB_LSB) {
      // ★★★ 12-21 the estimator first (native leanUpdate_): firm when the dial moved, else past SSB_ENTER_HZ to start
      if (Number.isFinite(fine)) {
        const a = Math.abs(fine);
        if (!(a > this.dead)) this.fineLean = false;
        else if (!this.fineLean && (moved || a > SSB_ENTER_HZ)) this.fineLean = true;
        this.held = NaN;
        return this.fineLean && !this.two ? panForSsb(fine, this.dead, this.full) : 0;
      }
      this.fineLean = false;
      // native coarseStep_: seed at ≥ COARSE_MIN_HZ, follow only a real disagreement, let go near the dial
      const c = this.cueOk ? this.cue - g.tuneHz : NaN;
      if (!Number.isFinite(c)) this.held = NaN;
      else if (Number.isFinite(this.held)) {
        if (Math.abs(c) < COARSE_RELEASE_HZ) this.held = NaN;
        else if (Math.abs(this.cue - this.held) > COARSE_FOLLOW_HZ) this.held = this.cue;
      } else if (Math.abs(c) >= COARSE_MIN_HZ) this.held = this.cue;
      if (!Number.isFinite(this.held) || this.two) return 0;
      const off = this.held - g.tuneHz;   // the held carrier against the dial NOW — a turn of the knob moves it at once
      const shrunk = off > 0 ? Math.max(0, off - COARSE_SHRINK_HZ) : Math.min(0, off + COARSE_SHRINK_HZ);
      return panForSsb(shrunk, this.dead, this.full);
    }
    return this.givenOk ? panFor(this.given, this.dead, this.full) : 0;
  }
}
