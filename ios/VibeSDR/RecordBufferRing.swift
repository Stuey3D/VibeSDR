import Foundation

/**
 * RecordBufferRing — the V12 RECORD BUFFER's store: the last 30 or 60 seconds of exactly what a
 * recording captures, so ⏺ REC can start the file with the audio from before the tap.
 *
 * ★★ WHY CHUNKS AND NOT ONE BIG ARRAY. A recording starting must never make the audio thread wait
 *    (Network > Audio > Spectrum > Decoders). Each appended buffer becomes an immutable chunk, so
 *    `snapshot()` is a copy of an array of references — no audio is copied on audioQ — and the
 *    recorder's own queue converts and encodes it at leisure.
 * ★★ MEMORY. Int16, not Float (half), and MONO whenever L == R — which is every mode but WFM stereo
 *    or binaural — so 60 s is ≈ 5.8 MB mono, ≈ 11.5 MB stereo, at 48 kHz. Nothing is held while the
 *    setting is Off: capacity 0 frees every chunk and `isOn` gates the call sites, so Off costs one
 *    Bool read per buffer.
 * ★ audioQ only (VibePowerModule) — no locking inside. Foundation only, so the headless test
 *   (scripts/test_recordBuffer_swift.sh) compiles it on its own.
 */
final class RecordBufferRing {
  struct Chunk {
    /** Interleaved when `channels == 2`. */
    let samples: [Int16]
    let channels: Int
    let frames: Int
  }

  let rate: Double
  private(set) var capacitySeconds: Double = 0
  private var chunks: [Chunk] = []
  private var head = 0
  private var framesHeld = 0
  private var capacityFrames = 0

  init(rate: Double) { self.rate = rate }

  var isOn: Bool { capacityFrames > 0 }
  /** Seconds of audio currently held. */
  var seconds: Double { Double(framesHeld) / rate }
  /** Bytes of sample data held — for the debug line and the test. */
  var bytesHeld: Int {
    var n = 0
    for i in head..<chunks.count { n += chunks[i].samples.count * 2 }
    return n
  }

  /** 0 = Off: frees everything. Shrinking trims the oldest audio; growing keeps what is there. */
  func setCapacity(seconds: Double) {
    capacitySeconds = max(0, seconds)
    capacityFrames = Int(capacitySeconds * rate)
    if capacityFrames == 0 { clear(); chunks = []; return }
    trim()
  }

  func clear() {
    chunks.removeAll(keepingCapacity: true)
    head = 0
    framesHeld = 0
  }

  /** One planar float buffer (the post-converter 48 kHz feed). Stored mono when the channels match. */
  func append(left: UnsafePointer<Float>, right: UnsafePointer<Float>?, frames n: Int) {
    guard capacityFrames > 0, n > 0 else { return }
    var mono = true
    if let r = right {
      for i in 0..<n where left[i] != r[i] { mono = false; break }
    }
    @inline(__always) func s16(_ v: Float) -> Int16 {
      let x = v * 32767
      return x >= 32767 ? 32767 : x <= -32768 ? -32768 : Int16(x)
    }
    let samples: [Int16]
    if mono {
      samples = [Int16](unsafeUninitializedCapacity: n) { b, count in
        for i in 0..<n { b[i] = s16(left[i]) }
        count = n
      }
    } else {
      let r = right!
      samples = [Int16](unsafeUninitializedCapacity: n * 2) { b, count in
        for i in 0..<n { b[i * 2] = s16(left[i]); b[i * 2 + 1] = s16(r[i]) }
        count = n * 2
      }
    }
    chunks.append(Chunk(samples: samples, channels: mono ? 1 : 2, frames: n))
    framesHeld += n
    trim()
  }

  /** The held audio, oldest first. Cheap: chunks are immutable and shared, not copied. */
  func snapshot() -> [Chunk] { head == 0 ? chunks : Array(chunks[head...]) }

  private func trim() {
    // Drop whole chunks from the front while what remains still covers the capacity.
    while head < chunks.count, framesHeld - chunks[head].frames >= capacityFrames {
      framesHeld -= chunks[head].frames
      head += 1
    }
    // Compact now and then rather than shifting the array on every drop.
    if head > 512 && head * 2 > chunks.count {
      chunks.removeFirst(head)
      head = 0
    }
  }
}

/**
 * RecordHeadroom — the RECORDER's level stage, applied to what goes into the AAC encoder and nothing else
 * (live playback never passes through it). Same numbers on Android: RecordHeadroom.kt.
 *
 * ★★ WHY (Stuart 12-12, an 80 m LSB file from the iPhone recorder). What reaches the recorder is the decoded
 *    stream at its own level: every network path decodes to Int16 (opus_decode / PCM), so speech peaks sit ON the
 *    0 dBFS rail — the waveform arrives flat-topped at ±1.0. The recorder used to hand that straight to the AAC
 *    encoder with no gain, and AAC's reconstruction overshoots a full-scale, clipped waveform, so the saved file
 *    decodes ABOVE full scale (+0.06 dBFS by afconvert/ffmpeg, more in other players), and any float path that
 *    runs past ±1 (binaural, notch) went in over the top. Live sounded fine; the file did not.
 * ★ The fix is HEADROOM, not loudness processing:
 *    1. a fixed TRIM of −3 dB — a 0 dBFS input lands at −3 dBFS, which AAC's overshoot cannot carry past full
 *       scale; speech drops by exactly 3 dB (≈ −22 → −25 dBFS), nothing is normalised or compressed;
 *    2. a per-sample SOFT KNEE from −2 dBFS that approaches −1 dBFS and never exceeds it (tanh, slope 1 at the
 *       knee, so no corner). After the trim only an input above +1 dBFS can reach the knee — an Int16 source
 *       never does; it is the guard for the rare float peak, not a limiter that works on normal material.
 */
enum RecordHeadroom {
  /** −3 dB. */
  static let trim: Float = 0.70794578
  /** −2 dBFS: below it a sample is untouched (after the trim). */
  static let knee: Float = 0.79432823
  /** −1 dBFS: the asymptote — nothing written exceeds it. */
  static let ceiling: Float = 0.89125094

  @inline(__always) static func apply(_ x: Float) -> Float {
    let y = x * trim
    let a = abs(y)
    if a <= knee { return y }
    let span = ceiling - knee
    let o = knee + span * Float(tanh(Double((a - knee) / span)))
    return y < 0 ? -o : o
  }

  /** `dst[i] = apply(src[i])`; `dst` may be `src`. */
  static func apply(_ src: UnsafePointer<Float>, _ dst: UnsafeMutablePointer<Float>, _ n: Int) {
    for i in 0..<n { dst[i] = apply(src[i]) }
  }
}
