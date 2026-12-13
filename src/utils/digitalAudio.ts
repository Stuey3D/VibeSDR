/**
 * digitalAudio.ts — ★★★ 12-12 NO NR ON ANY DIGITAL MODE (Stuart: "NR should not be active on any digital mode no DAB DRM
 * FREEDV etc"). The web's rule (main.ts syncDigitalAudio, spectrum.ts setDigitalAudio — 8ee78bcb2 / 067530a89), for the app.
 *
 * DAB, DRM, FreeDV, M17 and DV arrive as DECODED audio — finished; NR, the auto notch, the electric notch and the hiss shelf
 * only colour it. While one plays: every one of them is held OFF (to the server and to the phone's own engine —
 * VibeServerWsClient.setDigitalAudio), the listener's own settings are KEPT and put straight back on leaving, no NR / NB /
 * AN / EN badge is drawn, and the audio sheet's NOISE section is replaced by `digitalNoiseNote`.
 */

/** The digital modes by their SDRMode id, named as the web's note names them. DAB is not a mode (dabOn). */
export const DIGITAL_AUDIO_MODES: Readonly<Record<string, string>> = {
  drm: 'DRM', freedv: 'FreeDV', m17: 'M17', dvsig: 'Digital voice',
};

/** The digital mode playing — its name — or '' (not digital). DAB wins: its demod underneath reads as WFM. */
export function digitalAudioMode(dabOn: boolean, mode: string | null | undefined): string {
  if (dabOn) return 'DAB';
  return DIGITAL_AUDIO_MODES[String(mode ?? '').toLowerCase()] ?? '';
}

/** The NOISE section's one line while a digital mode plays — the web's .dabNoiseNote, word for word. */
export function digitalNoiseNote(name: string): string {
  return `${name} is digital: the audio arrives finished, so noise reduction, the blanker and the notches don’t apply.`;
}
