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
/** One frame: `bands` [L, R] (dB, 15 each), `peaks` [L, R] (dBFS). Mutates and returns `s`. */
export function hifiStep(s: HifiState, bands: [number[], number[]] | null, peaks: [number, number] | null, now: number): HifiState {
  const dt = s.at ? Math.min(0.2, Math.max(0, (now - s.at) / 1000)) : 0.033;
  s.at = now;
  const fall = ((SA_TOP - SA_FLOOR) / 0.45) * dt;
  for (let ch = 0; ch < 2; ch++) {
    for (let i = 0; i < SA_BANDS.length; i++) {
      const raw = bands ? bands[ch][i] : -200;
      const v = Math.max(SA_FLOOR, Math.min(SA_TOP, Number.isFinite(raw) ? raw : -200));
      const l = s.lvl[ch];
      l[i] = v > l[i] ? v : Math.max(v, l[i] - fall);
      if (l[i] >= s.pk[ch][i]) { s.pk[ch][i] = l[i]; s.pkAt[ch][i] = now; }
      else if (now - s.pkAt[ch][i] > 900) s.pk[ch][i] = Math.max(SA_FLOOR, s.pk[ch][i] - ((SA_TOP - SA_FLOOR) / 2.2) * dt);
    }
    const p = peaks ? Math.max(LV_FLOOR, Math.min(LV_TOP, Number.isFinite(peaks[ch]) ? peaks[ch] : -200)) : LV_FLOOR;
    s.lv[ch] = p > s.lv[ch] ? p : Math.max(p, s.lv[ch] - ((LV_TOP - LV_FLOOR) / 0.45) * dt);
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
