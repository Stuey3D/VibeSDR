/**
 * contentCh.ts — ★★★ b101 the CONTENT's channel count of a decoded audio frame (Binaural Tuning leans mono only).
 *
 * WHY THE WRAPPER'S COUNT IS NO USE: a VibeServer's Opus is ALWAYS STEREO — "one stream shape for the life of the socket"
 * (local_sdr_shim.cpp sendClientAudio / sendAudioPcm duplicate a mono channel into both before the encoder, and the frame
 * header says 2). So every Opus frame read as stereo, Binaural Tuning took every mode for a stereo one and stood down:
 * the key lit and the audio never leant, in every mode, on every browser (Stuart, Safari, 12-04).
 *
 * A duplicated mono decodes to L == R: measured through libopus at 24-64 kb/s (application audio, complexity 6, as the
 * server encodes), the side / mid ratio of every 20 ms frame was below −160 dB, and identical once rounded to 16 bits.
 * Real stereo (FM stereo, Binaural AM / I/Q, VFO A/B's mix) is nowhere near that. So:
 *   • a frame whose side is under MONO_DB of its mid counts toward mono; MONO_FRAMES of them in a row → 1;
 *   • the first frame clearly over it → 2 at once (a stereo image is never folded for long);
 *   • a silent frame says nothing and holds the state (squelch, a pause).
 * ★ Self-contained (no imports, no closures, nothing outside its arguments): audio.ts also injects it into the Worker's
 *   source with toString().
 */
export interface ContentChState { ch: number; run: number }
export function newContentChState(): ContentChState { return { ch: 2, run: 0 }; }

export function contentChannels(pcm: Int16Array, ch: number, st: { ch: number; run: number }): number {
  if (ch !== 2) { st.ch = ch === 1 ? 1 : ch; st.run = 0; return st.ch; }
  let side = 0, mid = 0;
  const n = pcm.length >> 1;
  for (let i = 0; i < n; i++) {
    const l = pcm[2 * i], r = pcm[2 * i + 1];
    const d = l - r, s = l + r;
    side += d * d; mid += s * s;
  }
  // silence (mid under ~2 LSB rms): no evidence either way
  if (n === 0 || mid < 16 * n) return st.ch;
  // MONO_DB = −50 dB (1e-5 in power); MONO_FRAMES = 25 (0.5 s of 20 ms frames)
  if (side * 1e5 < mid) {
    if (st.ch !== 1 && ++st.run >= 25) { st.ch = 1; st.run = 0; }
  } else { st.ch = 2; st.run = 0; }
  return st.ch;
}
