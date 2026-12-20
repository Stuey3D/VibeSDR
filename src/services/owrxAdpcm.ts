/**
 * OpenWebRX / OpenWebRX+ compressed audio and FFT rows — our decoder, written for VibeSDR (2026-12-02) from a
 * functional description of the byte stream (docs/v12/OWRX-ADPCM.md), not from any other client's source.
 *
 * The coding is standard IMA/DVI ADPCM (IMA Recommended Practices for Enhancing Digital Audio Compatibility, 1992):
 * the 89-step table, the 16-entry index adjustment, two codes per byte with the LOW nibble first.
 *
 * Audio (message types 2 and 4) is one continuous byte stream per type, in blocks of 1009 bytes:
 *   "SYNC" · step index (int16 LE) · predictor (int16 LE) · 1001 data bytes (2002 samples).
 * Any part may be split across WebSocket messages, and a marker-like run inside the data is data.
 *
 * FFT rows (types 1 and 3) are one row per message, the codec starting from zero each time; the first 10 decoded
 * values are the encoder's warm-up and are dropped; the rest are dB × 100.
 *
 * ★★ COMPATIBILITY STEP RULE (kept on purpose — bit-identical with what VibeSDR and OpenWebRX's own page have always
 *    shown): the step size applied to a code is the one left by the PREVIOUS code's index change. A header resets
 *    index and predictor but not that remembered step, and a fresh decoder starts with step 0. The server's encoder
 *    uses the textbook rule, so the first block of a session decodes up to ±11 off (corrected by the next header) and
 *    FFT bins read 0.11 dB high. Changing it would move every OpenWebRX waterfall by 0.11 dB — so it stays.
 *    Verified byte-for-byte against real captures from OpenWebRX 1.3.0-dev and OpenWebRX+ 1.2.131 (test_owrx_adpcm).
 */

/** IMA ADPCM step sizes (standard table). */
const STEPS = new Int32Array([
  7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55, 60, 66, 73, 80, 88, 97, 107, 118,
  130, 143, 157, 173, 190, 209, 230, 253, 279, 307, 337, 371, 408, 449, 494, 544, 598, 658, 724, 796, 876, 963, 1060,
  1166, 1282, 1411, 1552, 1707, 1878, 2066, 2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871, 5358, 5894, 6484,
  7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767,
]);
/** IMA ADPCM index change per code (the sign bit ignored). */
const INDEX_ADJUST = new Int8Array([-1, -1, -1, -1, 2, 4, 6, 8, -1, -1, -1, -1, 2, 4, 6, 8]);

/** One IMA ADPCM channel under the compatibility step rule. */
class Channel {
  index = 0;
  predictor = 0;
  /** The step size the NEXT code uses — left by the previous code (0 before any code). */
  step = 0;

  clear(): void { this.index = 0; this.predictor = 0; this.step = 0; }

  /** Load a header's state. The remembered step is deliberately left alone (see the file comment). */
  load(index: number, predictor: number): void {
    this.index = index < 0 ? 0 : index > 88 ? 88 : index;
    this.predictor = predictor;
  }

  /** Decode one 4-bit code to a sample. */
  code(c: number): number {
    const s = this.step;
    let d = s >> 3;
    if (c & 4) d += s;
    if (c & 2) d += s >> 1;
    if (c & 1) d += s >> 2;
    let p = (c & 8) ? this.predictor - d : this.predictor + d;
    if (p > 32767) p = 32767; else if (p < -32768) p = -32768;
    this.predictor = p;
    let i = this.index + INDEX_ADJUST[c];
    if (i < 0) i = 0; else if (i > 88) i = 88;
    this.index = i;
    this.step = STEPS[i];
    return p;
  }
}

const MARKER = [0x53, 0x59, 0x4e, 0x43];   // "SYNC"
const HEADER_BYTES = 4;                       // step index + predictor, int16 LE each
const DATA_BYTES = 1001;                      // per block

const enum Stage { Marker, Header, Data }

/**
 * One audio stream (one message type). Feed every message's payload (after the type byte) in arrival order; each call
 * returns the samples that message completed — 2 per data byte it carried.
 */
export class OwrxAudioDecoder {
  private ch = new Channel();
  private stage = Stage.Marker;
  private matched = 0;                         // marker bytes matched so far
  private head = new Uint8Array(HEADER_BYTES);
  private headN = 0;
  private dataLeft = 0;

  /** Back to the start: no output until the next marker, codec state cleared (a new profile / service). */
  reset(): void {
    this.ch.clear();
    this.stage = Stage.Marker; this.matched = 0; this.headN = 0; this.dataLeft = 0;
  }

  decode(data: Uint8Array): Int16Array {
    // First pass sizes the output exactly; the walk below is cheap (a few compares per byte outside data).
    const out = new Int16Array(this.dataBytesIn(data) * 2);
    const ch = this.ch;
    let o = 0, i = 0;
    const n = data.length;
    while (i < n) {
      if (this.stage === Stage.Data) {
        const take = Math.min(this.dataLeft, n - i);
        for (const end = i + take; i < end; i++) {
          const b = data[i];
          out[o++] = ch.code(b & 0x0f);
          out[o++] = ch.code(b >> 4);
        }
        this.dataLeft -= take;
        if (this.dataLeft === 0) { this.stage = Stage.Marker; this.matched = 0; }
      } else if (this.stage === Stage.Marker) {
        // Strict in-sequence match: a byte that breaks a partial match is dropped and not tried as a new start.
        this.matched = data[i] === MARKER[this.matched] ? this.matched + 1 : 0;
        i++;
        if (this.matched === MARKER.length) { this.stage = Stage.Header; this.headN = 0; }
      } else {
        this.head[this.headN++] = data[i++];
        if (this.headN === HEADER_BYTES) {
          const h = this.head;
          const index = (h[0] | (h[1] << 8)) << 16 >> 16;
          const predictor = (h[2] | (h[3] << 8)) << 16 >> 16;
          ch.load(index, predictor);
          this.stage = Stage.Data; this.dataLeft = DATA_BYTES;
        }
      }
    }
    return o === out.length ? out : out.slice(0, o);   // a buffer of its own (callers may hand .buffer on)
  }

  /** How many of `data`'s bytes are ADPCM data, given the current position — without changing any state. */
  private dataBytesIn(data: Uint8Array): number {
    let stage = this.stage, matched = this.matched, headN = this.headN, left = this.dataLeft;
    let count = 0, i = 0;
    const n = data.length;
    while (i < n) {
      if (stage === Stage.Data) {
        const take = Math.min(left, n - i);
        count += take; i += take; left -= take;
        if (left === 0) { stage = Stage.Marker; matched = 0; }
      } else if (stage === Stage.Marker) {
        matched = data[i] === MARKER[matched] ? matched + 1 : 0;
        i++;
        if (matched === MARKER.length) { stage = Stage.Header; headN = 0; }
      } else {
        const take = Math.min(HEADER_BYTES - headN, n - i);
        headN += take; i += take;
        if (headN === HEADER_BYTES) { stage = Stage.Data; left = DATA_BYTES; }
      }
    }
    return count;
  }
}

/**
 * ★★★ 12-20 HD STEREO (message type 6, OpenWebRX+ from between 1.2.131 and 1.2.134 — Stuart heard it on a live server): its
 * broadcast FM now comes this way INSTEAD of type 4, so an app that only knew types 2 and 4 played nothing at all.
 * One stream for both sides: "SYNC" · left index, predictor · right index, predictor (int16 LE each) · 1001 pairs of data
 * bytes, left then right, two codes each. Returns interleaved L R L R…, what the players take as 2 channels.
 * Like the mono stream it may be cut anywhere, even between a left byte and its right one.
 */
export class OwrxStereoDecoder {
  private l = new Channel();
  private r = new Channel();
  private stage = Stage.Marker;
  private matched = 0;
  private head = new Uint8Array(2 * HEADER_BYTES);
  private headN = 0;
  private dataLeft = 0;
  private left = -1;                           // a left byte waiting for its right one (-1 = none)

  reset(): void {
    this.l.clear(); this.r.clear();
    this.stage = Stage.Marker; this.matched = 0; this.headN = 0; this.dataLeft = 0; this.left = -1;
  }

  decode(data: Uint8Array): Int16Array {
    const out = new Int16Array(2 * data.length + 2);   // 4 samples per pair; + a left byte carried in
    const { l, r, head } = this;
    let o = 0;
    for (let i = 0; i < data.length; i++) {
      const b = data[i];
      if (this.stage === Stage.Data) {
        if (this.left < 0) this.left = b;
        else {
          const a = this.left; this.left = -1;
          out[o] = l.code(a & 0x0f); out[o + 2] = l.code(a >> 4);
          out[o + 1] = r.code(b & 0x0f); out[o + 3] = r.code(b >> 4);
          o += 4;
        }
        if (--this.dataLeft === 0) { this.stage = Stage.Marker; this.matched = 0; }
      } else if (this.stage === Stage.Marker) {
        this.matched = b === MARKER[this.matched] ? this.matched + 1 : 0;
        if (this.matched === MARKER.length) { this.stage = Stage.Header; this.headN = 0; }
      } else {
        head[this.headN++] = b;
        if (this.headN === head.length) {
          const v = (k: number) => (head[k] | (head[k + 1] << 8)) << 16 >> 16;
          l.load(v(0), v(2)); r.load(v(4), v(6));
          this.stage = Stage.Data; this.dataLeft = 2 * DATA_BYTES; this.left = -1;
        }
      }
    }
    return out.slice(0, o);
  }
}

/** Samples at the start of every FFT row that are the encoder's warm-up (5 pad bytes). */
const FFT_PAD = 10;
const fftChannel = new Channel();

/** One compressed FFT row (the payload after the type byte) → its bins in dB. */
export function decodeOwrxFftFrame(data: Uint8Array): Float32Array {
  const bins = data.length * 2 - FFT_PAD;
  const row = new Float32Array(bins > 0 ? bins : 0);
  const ch = fftChannel;
  ch.clear();
  let k = -FFT_PAD;
  for (let i = 0; i < data.length; i++) {
    const b = data[i];
    const a = ch.code(b & 0x0f);
    if (k >= 0) row[k] = a / 100;
    k++;
    const c = ch.code(b >> 4);
    if (k >= 0) row[k] = c / 100;
    k++;
  }
  return row;
}
