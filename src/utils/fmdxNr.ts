/**
 * fmdxNr.ts — ★★ ADAPTIVE NR ON AN FM-DX SERVER, ON THIS DEVICE (Stuart 12-09 plan item 4; 12-10 build).
 *
 * An FM-DX Webserver sends its listeners MP3 audio and a /text frame with `sig` (the tuner's level, dBf — the same TEF
 * level our own TEF path reads), PI / PS / RT: no SNR, no USN, no multipath. The NR runs on THIS device (the native
 * FM-DX MP3 path, LINKED on the two ears so the stereo image is kept — one listener's NR is never another's) and, for
 * ADAPTIVE, needs an SNR to follow. This is it: the server's own TEF rule (local_sdr_shim.cpp tefSnrDb_, the level part
 * — FM-DX gives us no ultrasonic noise to average with):
 *     snr = 8 + (level − 15) · 24 / 25   dB, 0…60     (15 dBf → 8 dB: the whole slider; 40 dBf → 32 dB: backed off)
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
  return Math.max(0, Math.min(60, 8 + ((sigDbf - 15) * 24) / 25));
}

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
