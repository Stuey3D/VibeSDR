/**
 * ★★ 12-12 THE TEF SCREEN'S STEREO LIGHT, AS THE WEB'S (Stuart: "stereo icon missing in the app" — Horizon 104.7 on the
 * VibeServer TEF: the web's deck rings lit, the app's dark). The app lit the rings from the server's `stereo` alone, which
 * is the receiver's PILOT flag on a real carrier — and the DP-666's firmware stopped reporting its pilot (b103, 12-07), so
 * the web also MEASURES the audio: the side (L − R) against the middle (L + R) (web/client/src/tefUi.ts measureSide /
 * tefStereoLit). This is that logic, rule for rule, fed by the native "VibeAudioSide" ~30 times a second.
 *   · lit = a real carrier AND (the audio is plainly stereo, OR the pilot AND (some separation reaches us, OR no audio has
 *     been measured for 3 s — silence / an older app build: the pilot's word)).
 *   · audio stereo: on above −24 dB for ~1 s, off below −34 dB. Separation: on above −40, off below −46, ~1 s.
 *   · a mono broadcast or forced mono is L = R (side ≈ nothing), so the measure can never light on mono.
 * Pure (no React Native): scripts/test_tef_stereo.ts runs it.
 */

export interface StereoMeter {
  sideDb: number; audioStereo: boolean; audioStereoAt: number; audioSep: boolean; sepAt: number; sideAt: number;
}
export const stereoMeterInit = (): StereoMeter =>
  ({ sideDb: -99, audioStereo: false, audioStereoAt: 0, audioSep: false, sepAt: 0, sideAt: 0 });

/** The web smooths ×0.08 per animation frame (~60 / s); the native measure comes ~30 / s, so one step here is two there. */
export const SIDE_SMOOTH = 1 - (1 - 0.08) ** 2;

/** A retune forgets the last station's stereo at once (tefOnStatus). */
export function stereoMeterRetune(m: StereoMeter): void {
  m.sideDb = -99; m.audioStereo = m.audioSep = false; m.audioStereoAt = m.sepAt = 0;
}

/** One measure: `db` = 10·log10(Σ(L−R)² / Σ(L+R)²); ≤ −200 = silence, which says nothing. True when a light input flipped. */
export function stereoMeterFeed(m: StereoMeter, db: number, now: number): boolean {
  if (!(db > -200)) return false;
  m.sideDb += (db - m.sideDb) * SIDE_SMOOTH;
  let flipped = false;
  const want = m.audioStereo ? m.sideDb > -34 : m.sideDb > -24;
  if (want !== m.audioStereo) { if (now - m.audioStereoAt > 1000) { m.audioStereo = want; m.audioStereoAt = now; flipped = true; } }
  else m.audioStereoAt = now;
  m.sideAt = now;
  const sep = m.audioSep ? m.sideDb > -46 : m.sideDb > -40;
  if (sep !== m.audioSep) { if (now - m.sepAt > 1000) { m.audioSep = sep; m.sepAt = now; flipped = true; } } else m.sepAt = now;
  return flipped;
}

/** A real carrier, not noise: the server's verdict, or (an older server) the scanner's own test (tefUi carrierOk). */
export function carrierOk(level: number, usn: number | undefined, carrier: boolean | null | undefined): boolean {
  if (typeof carrier === 'boolean') return carrier;
  return level >= 10 && usn != null && usn >= 0 && usn <= 14;
}

/** The deck's stereo rings on a VibeServer TEF (tefUi tefStereoLit). */
export function tefStereoLit(m: StereoMeter, pilot: boolean, carrier: boolean, now: number): boolean {
  return carrier && (m.audioStereo || (pilot && (m.audioSep || now - m.sideAt > 3000)));
}

/**
 * The rings on the TEF screen, every receiver: a VibeServer TEF by tefStereoLit; an FM-DX server by its own `st` (the
 * receiver's pilot — FM-DX sends no carrier verdict and its stereo decoder's flag works). Dark off FM, and dark under the
 * listener's (or the owner's) forced mono.
 */
export function tefScreenStereo(o: { fm: boolean; forcedMono: boolean; vibeTef: boolean; pilot: boolean; carrier: boolean;
                                     meter: StereoMeter; now: number }): boolean {
  if (!o.fm || o.forcedMono) return false;
  return o.vibeTef ? tefStereoLit(o.meter, o.pilot, o.carrier, o.now) : o.pilot;
}
