/**
 * hifiAnalyser.ts — ★★ 12-10 THE HI-FI ANALYSER'S BALLISTICS, the web's tefUi drawSa rule for rule (feedback_tef_screen_vintage_hifi:
 * the big analyser + VU are the appeal). Native measures (VibeAudioBands: 15 third-octave bands per ear + each ear's
 * peak, ~30 /s); this keeps what is DRAWN: fast attack, full scale falls in ~450 ms, a peak-hold cap held 0.9 s (the
 * meters 1.2 s) then falling. Pure (scripts/test_tef_app_screen.ts).
 */
export const SA_BANDS = [25, 40, 63, 100, 160, 250, 400, 630, 1000, 1600, 2500, 4000, 6300, 10000, 16000];
export const SA_LABELS = ['25', '40', '63', '100', '160', '250', '400', '630', '1k', '1.6k', '2.5k', '4k', '6.3k', '10k', '16k'];
export const SA_SEGS = 22, SA_TOP = -12, SA_FLOOR = -78;
export const LV_SEGS = 40, LV_FLOOR = -48, LV_TOP = 0;

export interface HifiState {
  lvl: [number[], number[]]; pk: [number[], number[]]; pkAt: [number[], number[]];
  lv: [number, number]; lvPk: [number, number]; lvPkAt: [number, number];
  at: number;
}
export function hifiInit(): HifiState {
  const z = () => SA_BANDS.map(() => SA_FLOOR);
  const t = () => SA_BANDS.map(() => 0);
  return { lvl: [z(), z()], pk: [z(), z()], pkAt: [t(), t()], lv: [LV_FLOOR, LV_FLOOR], lvPk: [LV_FLOOR, LV_FLOOR], lvPkAt: [0, 0], at: 0 };
}
/* ★★ 12-12 CALM (Motion Effects off — the user's pick, else the OS's Reduce Motion; useMotionEffects): the bars still
 *  read the music but never jump — rises eased (~120 ms), full scale falls in 1.5 s, not 0.45. Stuart called the FM-DX
 *  flicker "seizure inducing"; someone who has asked the phone to stop moving things has asked us too (LedVu's rule). */
export const CALM_RISE_S = 0.12, CALM_FALL_S = 1.5;
/** One frame: `bands` [L, R] (dB, 15 each), `peaks` [L, R] (dBFS). Mutates and returns `s`. */
export function hifiStep(s: HifiState, bands: [number[], number[]] | null, peaks: [number, number] | null, now: number,
                         calm = false): HifiState {
  const dt = s.at ? Math.min(0.2, Math.max(0, (now - s.at) / 1000)) : 0.033;
  s.at = now;
  const fallS = calm ? CALM_FALL_S : 0.45;
  const rise = calm ? 1 - Math.exp(-dt / CALM_RISE_S) : 1;
  const up = (from: number, to: number) => (rise >= 1 ? to : from + (to - from) * rise);
  const fall = ((SA_TOP - SA_FLOOR) / fallS) * dt;
  for (let ch = 0; ch < 2; ch++) {
    for (let i = 0; i < SA_BANDS.length; i++) {
      const raw = bands ? bands[ch][i] : -200;
      const v = Math.max(SA_FLOOR, Math.min(SA_TOP, Number.isFinite(raw) ? raw : -200));
      const l = s.lvl[ch];
      l[i] = v > l[i] ? up(l[i], v) : Math.max(v, l[i] - fall);
      if (l[i] >= s.pk[ch][i]) { s.pk[ch][i] = l[i]; s.pkAt[ch][i] = now; }
      else if (now - s.pkAt[ch][i] > 900) s.pk[ch][i] = Math.max(SA_FLOOR, s.pk[ch][i] - ((SA_TOP - SA_FLOOR) / 2.2) * dt);
    }
    const p = peaks ? Math.max(LV_FLOOR, Math.min(LV_TOP, Number.isFinite(peaks[ch]) ? peaks[ch] : -200)) : LV_FLOOR;
    s.lv[ch] = p > s.lv[ch] ? up(s.lv[ch], p) : Math.max(p, s.lv[ch] - ((LV_TOP - LV_FLOOR) / fallS) * dt);
    if (s.lv[ch] >= s.lvPk[ch]) { s.lvPk[ch] = s.lv[ch]; s.lvPkAt[ch] = now; }
    else if (now - s.lvPkAt[ch] > 1200) s.lvPk[ch] = Math.max(LV_FLOOR, s.lvPk[ch] - ((LV_TOP - LV_FLOOR) / 2.5) * dt);
  }
  return s;
}
/** Segments lit for a band level, and the peak cap's segment (−1 = none) — the web's arithmetic. */
export function saLit(v: number): number { return Math.round(((v - SA_FLOOR) / (SA_TOP - SA_FLOOR)) * SA_SEGS); }
export function saCap(pk: number): number { return Math.min(SA_SEGS - 1, Math.round(((pk - SA_FLOOR) / (SA_TOP - SA_FLOOR)) * SA_SEGS) - 1); }
export function lvLit(v: number): number { return Math.round(((v - LV_FLOOR) / (LV_TOP - LV_FLOOR)) * LV_SEGS); }
export function lvCap(pk: number): number { return Math.round(((pk - LV_FLOOR) / (LV_TOP - LV_FLOOR)) * LV_SEGS) - 1; }
/** A segment's colour from the palette LUT (256 × RGBA): from 30 % up the palette; unlit = a ghost at 0.11. */
export function segRgb(frac: number, lut: Uint8Array | null, ink: [number, number, number]): [number, number, number] {
  if (lut && lut.length >= 1024) {
    const i = Math.max(0, Math.min(255, Math.round((0.3 + 0.7 * frac) * 255))) * 4;
    return [lut[i], lut[i + 1], lut[i + 2]];
  }
  return ink;
}
export function capRgb(lut: Uint8Array | null, ink: [number, number, number]): [number, number, number] {
  return lut && lut.length >= 1024 ? [lut[1020], lut[1021], lut[1022]] : ink;
}

/* ★★ 12-12 PACING (Stuart: "the spectrum analysers flicker far too much on FM-DX servers"). Native measures where the audio
 *  is DELIVERED, and an FM-DX server's MP3 arrives in bursts (3LAS chunks, ~5 a second on his 12-12 recording) — a VibeServer's
 *  Opus in steady 20 ms frames. Native used to measure at most once per delivered buffer, so a 200 ms chunk gave ONE measure
 *  and the frames between had none: hifiStep was handed "nothing" (= silence), every bar fell ~60 dB in 0.2 s, and the next
 *  chunk snapped them back up — five big jumps a second. Now native measures every 1/30 s of audio INSIDE the buffer and says
 *  where (`t`, ms after the buffer's first sample); this plays each measure at its place in the audio, one per display frame,
 *  and a frame with no fresh measure HOLDS the last one (the web's AnalyserNode is always readable) until it is stale. */
export interface BandsMeasure { l: number[]; r: number[]; pl: number; pr: number }
export interface BandsPacer { q: { due: number; m: BandsMeasure }[]; last: BandsMeasure | null; lastDue: number }
/** A frame with no fresh measure keeps the last this long — past it the audio has stopped and the bars fall. */
export const PACE_HOLD_MS = 160;
/** Never more than this much queued (ms of audio): a backlog is dropped oldest first rather than shown late. */
export const PACE_MAX_MS = 600;
export function paceInit(): BandsPacer { return { q: [], last: null, lastDue: 0 }; }
/** A measure arrives at `now`, `t` ms into the buffer it was taken from (an older native build sends none: 0). */
export function paceIn(p: BandsPacer, m: BandsMeasure, t: number | undefined, now: number): void {
  let due = now + Math.max(0, Math.min(PACE_MAX_MS, Number.isFinite(t) ? (t as number) : 0));
  const tail = p.q.length ? p.q[p.q.length - 1].due : -Infinity;
  if (due <= tail) due = tail + 1;   // keep the audio's order: a chunk that overlaps the last one's tail plays after it
  p.q.push({ due, m });
  while (p.q.length > 1 && p.q[p.q.length - 1].due - p.q[0].due > PACE_MAX_MS) p.q.shift();
}
/** The measure to draw this frame: the newest one now due, else the last one held while fresh, else null (silence). */
export function paceOut(p: BandsPacer, now: number): BandsMeasure | null {
  let got: { due: number; m: BandsMeasure } | null = null;
  while (p.q.length && p.q[0].due <= now) got = p.q.shift()!;
  if (got) { p.last = got.m; p.lastDue = got.due; return got.m; }
  if (p.last && now - p.lastDue <= PACE_HOLD_MS) return p.last;
  p.last = null;
  return null;
}
