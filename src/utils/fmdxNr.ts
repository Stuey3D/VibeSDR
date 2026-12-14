/**
 * fmdxNr.ts — ★★ ADAPTIVE NR ON AN FM-DX SERVER, ON THIS DEVICE (Stuart 12-09 plan item 4; 12-10 build).
 *
 * An FM-DX Webserver sends its listeners MP3 audio and a /text frame with `sig` (the tuner's level, dBf — the same TEF
 * level our own TEF path reads), PI / PS / RT: no SNR, no USN, no multipath. The NR runs on THIS device (the native
 * FM-DX MP3 path, LINKED on the two ears so the stereo image is kept — one listener's NR is never another's) and, for
 * ADAPTIVE, needs an SNR to follow. This is it: the server's own TEF rule (local_sdr_shim.cpp tefSnrDb_, the level part
 * — FM-DX gives us no ultrasonic noise to average with):
 *     snr = 8 + (level − 15) · 1.6   dB, 0…60     (15 dBf → 8 dB: the whole slider; 30 dBf → 32 dB: aside — 12-12, was 24/25)
 * ★★★ STABLE, NEVER PUMPING (feedback_nr_stable_never_pump). `sig` jumps ±2 dBf frame to frame and fades fast on a
 *     weak catch, so the figure the NR follows is AVERAGED over ≈ 4 s (the server's 12-07 "it swings wildly" fix:
 *     a running mean for the first readings on a channel, then a 4-s time constant), and started afresh on every
 *     retune so a new station never carries the last one's. VoiceNR adds its own glide on top (up ¼ s, down 4 s,
 *     ±0.04 dead band, ≤ 1 dB a frame) — the floor moves slowly or not at all.
 * ★ The standard (non-Adaptive) NR is a FIXED depth — this figure is not used then (Stuart 12-05).
 * Pure (scripts/test_fmdx_nr.ts).
 */

/** The level → SNR line (the server's TEF FM rule). NaN in, NaN out (the NR then holds where it is). */
export function fmdxSnrFromSig(sigDbf: number): number {
  if (!Number.isFinite(sigDbf) || sigDbf <= -90) return NaN;
  /* ★★ 12-12 STEEPER: 1.6 dB per dBf (was 24/25). Stuart, FM-DX Pride Radio at 27 dBf: "there is no real noticable noise
   *  when it is off yet in adaptive it wants to run NR72" — the old line held the whole slider up to 27 dBf and only stood
   *  aside at 40. Now (slider 75): ≤ 22 dBf the whole slider, 24 → NR67, 27 → NR46, aside from 30 dBf (snr 32). */
  /* ★★★ 12-14 + FMDX_CLEAN_DB: AN FM-DX STREAM ARRIVES PARTLY CLEANED (Stuart: "our audio for the same strengths seems more
   *  raw, so treat the audio as partly cleaned up, still keep the adaptive curve but reduce the aggression some more compared
   *  to our TEF"). The FM-DX Webserver itself does no NR (its ffmpeg chain is a volume and the MP3 — read 12-14), but the
   *  owner's TEF blends weak stations toward mono and cuts their treble, some stream mono, and MP3 drops low-level hiss. So
   *  the same dBf reads 5 dB cleaner: aside from 27 dBf (snr 32), 25 → NR38, 22 → NR60, the whole slider ≤ 18 dBf. */
  return Math.max(0, Math.min(60, 8 + (sigDbf - 15) * 1.6 + FMDX_CLEAN_DB));
}
/** ★★★ 12-14 how much cleaner an FM-DX stream is than our own TEF at the same level (dB) — see fmdxSnrFromSig */
export const FMDX_CLEAN_DB = 5;

/** The ≈ 4-s average Adaptive follows. Feed every /text frame; `freqHz` resets it on a retune. */
export class FmdxSnrAverager {
  private khz = -1;
  private n = 0;
  private v = NaN;
  private at = 0;
  static readonly TAU_MS = 4000;
  /** The averaged SNR (dB), NaN until the first reading on this channel. */
  push(sigDbf: number, freqHz: number, nowMs: number): number {
    const khz = Math.round(freqHz / 1e3);
    if (khz !== this.khz) { this.khz = khz; this.n = 0; this.v = NaN; this.at = nowMs; }
    const s = fmdxSnrFromSig(sigDbf);
    if (!Number.isFinite(s)) return this.v;
    ++this.n;
    const dt = Math.max(0, nowMs - this.at);
    this.at = nowMs;
    // a running mean for the first readings (so a new channel settles in ~1 s), then the 4-s time constant
    const a = Math.max(1 - Math.exp(-dt / FmdxSnrAverager.TAU_MS), 1 / this.n);
    this.v = this.n === 1 || !Number.isFinite(this.v) ? s : this.v + a * (s - this.v);
    return this.v;
  }
  get value(): number { return this.v; }
}

/** Only a change worth telling native about (0.5 dB) — the bridge is not crossed on every frame. */
export function snrWorthSending(prev: number, next: number): boolean {
  if (!Number.isFinite(next)) return false;
  return !Number.isFinite(prev) || Math.abs(next - prev) >= 0.5;
}

/* ★★★ 12-12 THE WEB's TEF CURVE, NOT VoiceNR's OWN (Stuart on 627: "the adaptive part … isn't working on FM-DX servers, or
 *  if it is it is overdoing it"). The app ran VoiceNR::autoFactor on this figure — its floor keeps 20 % of the slider at any
 *  signal (NR15 at slider 75 on a 60 dBf local, forever) and it never stood aside. The web, on a TEF's FM — the same
 *  receiver, the same dBf — does two things the app did not:
 *    1. STANDS ASIDE at full quieting: the server flags kAutoAside at level ≥ 40 dBf (local_sdr_shim.cpp tefQuiet_), and
 *       clientNr.ts clientNrPlan runs no NR at all on such a frame while Adaptive is on — the badge reads NR00.
 *       Here: the AVERAGED figure ≥ 32 dB (= 40 dBf on the line above), so a ±2 dBf jitter at the edge never pumps it.
 *    2. On two ears runs G (web/wasm/voicenr_wasm.cpp vnr_side) fed the figure AS IS (kClientFx: gSnr = snrDb) —
 *       autoFactor(snr − 5.5 − 4·(slider − 75)/25) × the 34 → 38 dB big-signal fade, G's glide (up ¼ s, down 4 s).
 *       The phones already carry that curve as VoiceNR::fmSdrFactor (b5ba21e2f), which first maps an SDR's figure
 *       g = 3.1 + 1.6·x; so native hands it x = (snr − 3.1) / 1.6 and fmSdrFactor sees g = snr EXACTLY (no C++ change).
 *    A MONO stream: the web's vnr_process — autoFactor on the figure as is (aside still honoured).
 *  ★★★ 12-12 AND G's ENGINE, not only its curve: two ears now run vibedsp/fm_g_nr.h (vibe_fmg_*, = vnr_side bit for bit —
 *  test_fm_g_nr.cpp) fed the figure as is. The linked VoiceNR at G's level was "more compressed, underwater" (Stuart 12-12).
 *  ONE RULE, FOUR READERS: this (tests + the table), VibePowerModule.swift fmdxNrRun, VibeFmdxNr.kt, and the web's
 *  vnr_side / clientNrPlan it copies. */
export const FMDX_ASIDE_SNR_DB = 32;
/** What native hands VoiceNR::setFmSdr so its g equals `snr` (fmSdrFactor's g = clamp(3.1 + 1.6·x, 0, 60)). */
export const fmdxFmSdrArg = (snr: number) => (snr - 3.1) / 1.6;

const autoFactor = (s: number): number => {
  if (!Number.isFinite(s) || s <= 12) return 1;
  if (s >= 32) return 0.2;
  const t = (s - 12) / 20;
  return 0.2 + 0.8 * (0.5 + 0.5 * Math.cos(Math.PI * t));
};
/** The web's G fraction of the slider on a TEF two-ear frame (vnr_side, kClientFx). strength = the slider (NR100 = 2.0). */
export function webTefGFactor(snr: number, strength: number): number {
  if (!Number.isFinite(snr)) return 1;
  const user = Math.max(0, Math.min(1, strength / 1.25));
  return autoFactor(snr - 5.5 - (4 * (user - 0.75)) / 0.25) * Math.max(0, Math.min(1, (38 - snr) / 4));
}
/** VoiceNR::fmSdrFactor as the phones compute it (C++ port) — for the proof that the mapped argument lands on G. */
export function phoneFmSdrFactor(x: number, strength: number): number {
  if (!Number.isFinite(x)) return 1;
  const g = Math.min(60, Math.max(0, 3.1 + 1.6 * x));
  const user = Math.max(0, Math.min(1, strength / 1.25));
  return autoFactor(g - 5.5 - (4 * (user - 0.75)) / 0.25) * Math.max(0, Math.min(1, (38 - g) / 4));
}
/** The level in use (as a slider %) the FM-DX NR settles on — the web's TEF rule. NaN figure = the whole slider. */
export function fmdxNrSettledPct(snr: number, sliderPct: number, stereo = true): number {
  const strength = sliderPct <= 80 ? sliderPct / 80 : 1 + (sliderPct - 80) / 20;
  if (Number.isFinite(snr) && snr >= FMDX_ASIDE_SNR_DB) return 0;
  const f = stereo ? webTefGFactor(snr, strength) : autoFactor(snr);
  const s = strength * f;
  return s <= 1 ? s * 80 : 80 + (s - 1) * 20;
}
/** The OLD app rule (627): VoiceNR::autoFactor on the figure, never aside — for the table only. */
export function fmdxNrOldPct(snr: number, sliderPct: number): number {
  const strength = sliderPct <= 80 ? sliderPct / 80 : 1 + (sliderPct - 80) / 20;
  const s = strength * autoFactor(snr);
  return s <= 1 ? s * 80 : 80 + (s - 1) * 20;
}
