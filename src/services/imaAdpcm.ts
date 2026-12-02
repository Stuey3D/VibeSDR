/**
 * IMA ADPCM for KiwiSDR and VibeServer streams (libcsdr flavour — BSD-3, as KiwiSDR's web/openwebrx/ima_adpcm.js):
 * the step is taken from the CURRENT index before a nibble is decoded, the index adjusts afterwards; a fresh decoder
 * starts at step 7. Nibble order is low then high.
 *
 * Stream rules:
 *  - Kiwi audio:      s16 clamp, state persists; the server may preset it via `MSG audio_adpcm_state=<index>,<prev>`.
 *  - Kiwi waterfall:  u8 clamp (0..255 bins), reset every frame, the first 10 decoded samples are the settling pad.
 *  - VibeServer audio (decodeVibeAdpcmFrame): self-seeded blocks, no cross-frame state.
 *
 * ★ OpenWebRX's audio and FFT streams use a different step rule and framing: src/services/owrxAdpcm.ts (2026-12-02).
 */

const INDEX_TABLE = [-1, -1, -1, -1, 2, 4, 6, 8, -1, -1, -1, -1, 2, 4, 6, 8];

const STEP_TABLE = [
  7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34,
  37, 41, 45, 50, 55, 60, 66, 73, 80, 88, 97, 107, 118, 130, 143,
  157, 173, 190, 209, 230, 253, 279, 307, 337, 371, 408, 449, 494,
  544, 598, 658, 724, 796, 876, 963, 1060, 1166, 1282, 1411, 1552,
  1707, 1878, 2066, 2272, 2499, 2749, 3024, 3327, 3660, 4026,
  4428, 4871, 5358, 5894, 6484, 7132, 7845, 8630, 9493, 10442,
  11487, 12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623,
  27086, 29794, 32767,
];

export class ImaAdpcmDecoder {
  private index = 0;
  private predictor = 0;
  private clampLo: number;
  private clampHi: number;

  /** `_flavor` is accepted for the existing callers ('kiwi' only). */
  constructor(_flavor: 'kiwi' = 'kiwi', clampLo = -32768, clampHi = 32767) {
    this.clampLo = clampLo;
    this.clampHi = clampHi;
  }

  reset() {
    this.index = 0;
    this.predictor = 0;
  }

  /** Kiwi `MSG audio_adpcm_state=<index>,<prev>`, or a VibeServer block's seed. */
  setState(index: number, predictor: number) {
    this.index = Math.min(Math.max(index, 0), 88);
    this.predictor = predictor;
  }

  decodeNibble(nibble: number): number {
    const step = STEP_TABLE[this.index];

    let diff = step >> 3;
    if (nibble & 1) diff += step >> 2;
    if (nibble & 2) diff += step >> 1;
    if (nibble & 4) diff += step;
    if (nibble & 8) diff = -diff;

    this.predictor = Math.min(Math.max(this.predictor + diff, this.clampLo), this.clampHi);

    this.index = Math.min(Math.max(this.index + INDEX_TABLE[nibble], 0), 88);
    return this.predictor;
  }

  /** Decode a payload (2 samples/byte, low nibble first). */
  decode(data: Uint8Array, out?: Int16Array): Int16Array {
    const output = out ?? new Int16Array(data.length * 2);
    for (let i = 0; i < data.length; i++) {
      output[i * 2]     = this.decodeNibble(data[i] & 0x0f);
      output[i * 2 + 1] = this.decodeNibble((data[i] >> 4) & 0x0f);
    }
    return output;
  }
}

/** Kiwi audio stream decoder — persistent state, s16. */
export function createKiwiAudioDecoder(): ImaAdpcmDecoder {
  return new ImaAdpcmDecoder('kiwi', -32768, 32767);
}

/**
 * Decode a VibeServer compressed-audio frame (IMA-ADPCM, 'kiwi' flavour). The
 * shim's sendAudioPcm() emits, after the [0]=channels [1]=format [2..5]=rate
 * header: a u16 LE sample-count/channel, then one self-contained ADPCM block per
 * channel — [predictor int16 LE][index u8][pad] + ceil(count/2) nibble bytes.
 *   format 1 = mono (one block)
 *   format 2 = M/S stereo (mid then side blocks) → L=M+S, R=M−S
 * Returns interleaved int16 PCM. Each block is self-seeded, so no cross-frame
 * state — robust over the wire.
 */
export function decodeVibeAdpcmFrame(
  buf: ArrayBuffer,
): { channels: number; rate: number; pcm: Int16Array } {
  const dv = new DataView(buf);
  const u8 = new Uint8Array(buf);
  const format = dv.getUint8(1);
  const rate   = dv.getUint32(2, true);
  const count  = dv.getUint16(6, true);
  const nb     = Math.ceil(count / 2);
  let off = 8;

  const decodeBlock = (): Int16Array => {
    const predictor = dv.getInt16(off, true);
    const index     = dv.getUint8(off + 2);
    const dec = new ImaAdpcmDecoder('kiwi', -32768, 32767);
    dec.setState(index, predictor);
    const all = dec.decode(u8.subarray(off + 4, off + 4 + nb));   // nb*2 samples
    off += 4 + nb;
    return all;
  };

  const clamp = (v: number) => (v < -32768 ? -32768 : v > 32767 ? 32767 : v);
  const mid = decodeBlock();
  if (format === 2) {
    const side = decodeBlock();
    const pcm = new Int16Array(count * 2);
    for (let i = 0; i < count; i++) {
      const m = mid[i], s = side[i];
      pcm[i * 2]     = clamp(m + s);
      pcm[i * 2 + 1] = clamp(m - s);
    }
    return { channels: 2, rate, pcm };
  }
  const pcm = new Int16Array(count);
  for (let i = 0; i < count; i++) pcm[i] = mid[i];
  return { channels: 1, rate, pcm };
}

/**
 * Kiwi waterfall frame → u8 bins (dBm = bin − 255 + wf_cal happens upstream).
 * Fresh state per frame; the FIRST 10 samples are the ADPCM settling pad
 * (reference: `decomp_data.subarray(ADPCM_PAD)` in openwebrx.js waterfall_recv).
 */
export function decodeKiwiWaterfallFrame(data: Uint8Array): Uint8Array {
  const dec = new ImaAdpcmDecoder('kiwi', 0, 255);
  const all = dec.decode(data);
  const PAD = 10;
  const n = Math.max(all.length - PAD, 0);
  const bins = new Uint8Array(n);
  for (let i = 0; i < n; i++) bins[i] = all[i + PAD];
  return bins;
}
