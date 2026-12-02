import Foundation

/// IMA-ADPCM decoder — a Swift port of `src/services/imaAdpcm.ts` ('kiwi' flavour).
///
/// KiwiSDR uses the libcsdr/Kientzle variant: the step is sampled from the CURRENT index
/// BEFORE decoding a nibble, and the index adjusts AFTER. Nibble order is low-then-high.
/// Two streams need it: the audio (persistent state, s16 clamp, server may preset via
/// `MSG audio_adpcm_state=<index>,<prev>`) and the waterfall (u8 0..255 clamp, fresh per
/// frame, drop the first 10 ADPCM-settling samples).
final class ImaAdpcmDecoder {
  private static let indexTable = [-1, -1, -1, -1, 2, 4, 6, 8, -1, -1, -1, -1, 2, 4, 6, 8]
  private static let stepTable: [Int] = [
    7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34,
    37, 41, 45, 50, 55, 60, 66, 73, 80, 88, 97, 107, 118, 130, 143,
    157, 173, 190, 209, 230, 253, 279, 307, 337, 371, 408, 449, 494,
    544, 598, 658, 724, 796, 876, 963, 1060, 1166, 1282, 1411, 1552,
    1707, 1878, 2066, 2272, 2499, 2749, 3024, 3327, 3660, 4026,
    4428, 4871, 5358, 5894, 6484, 7132, 7845, 8630, 9493, 10442,
    11487, 12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623,
    27086, 29794, 32767,
  ]

  private var index = 0
  private var predictor = 0
  private let clampLo: Int
  private let clampHi: Int

  /// libcsdr rule: the step comes from the CURRENT index before a nibble, the index adjusts after.
  init(clampLo: Int = -32768, clampHi: Int = 32767) {
    self.clampLo = clampLo
    self.clampHi = clampHi
  }

  func reset() { index = 0; predictor = 0 }

  /// Kiwi `MSG audio_adpcm_state=<index>,<prev>`.
  func setState(index: Int, predictor: Int) {
    self.index = min(max(index, 0), 88)
    // ★ Clamped to the decoder's own range. The state comes off the wire (Kiwi's
    //   `audio_adpcm_state=idx,pred` is text, parsed with Int()), and an out-of-range predictor
    //   made the first `predictor + diff` in decodeNibble OVERFLOW — which in Swift is a trap,
    //   not a wrap. A bad state costs a click; it must not cost the app.
    self.predictor = min(max(predictor, clampLo), clampHi)
  }

  @inline(__always) func decodeNibble(_ nibble: Int) -> Int {
    let s = Self.stepTable[index]
    var diff = s >> 3
    if nibble & 1 != 0 { diff += s >> 2 }
    if nibble & 2 != 0 { diff += s >> 1 }
    if nibble & 4 != 0 { diff += s }
    if nibble & 8 != 0 { diff = -diff }
    predictor = min(max(predictor + diff, clampLo), clampHi)
    index = min(max(index + Self.indexTable[nibble], 0), 88)
    return predictor
  }

  /// Decode a payload (2 samples/byte, low nibble first) into Int16 PCM.
  func decode(_ data: ArraySlice<UInt8>) -> [Int16] {
    var out = [Int16](repeating: 0, count: data.count * 2)
    var o = 0
    for b in data {
      out[o] = Int16(clamping: decodeNibble(Int(b) & 0x0f)); o += 1
      out[o] = Int16(clamping: decodeNibble((Int(b) >> 4) & 0x0f)); o += 1
    }
    return out
  }
  func decode(_ data: [UInt8]) -> [Int16] { decode(data[...]) }
}

/// Kiwi waterfall frame → u8 bins (dBm = bin − 255 upstream). Fresh state per frame; the
/// first 10 samples are the ADPCM settling pad (openwebrx.js waterfall_recv).
func decodeKiwiWaterfallFrame(_ data: ArraySlice<UInt8>) -> [UInt8] {
  let dec = ImaAdpcmDecoder(clampLo: 0, clampHi: 255)
  let all = dec.decode(data)
  let pad = 10
  guard all.count > pad else { return [] }
  return all[pad...].map { UInt8(clamping: $0) }
}

// MARK: - OpenWebRX audio + FFT (VibeSDR's own decoder, 2026-12-02 — the Swift twin of src/services/owrxAdpcm.ts)
//
// Written from a functional description of the byte stream (docs/v12/OWRX-ADPCM.md). Standard IMA/DVI ADPCM codes,
// low nibble first. Audio = 1009-byte blocks: "SYNC", step index (int16 LE), predictor (int16 LE), 1001 data bytes;
// any part may straddle messages; a marker-like run inside data is data. FFT = one row per message from a fresh codec,
// the first 10 values dropped, dB = value / 100.
// ★★ Compatibility step rule (bit-identical with what VibeSDR has always shown): a code uses the step left by the
//    PREVIOUS code's index change; a header resets index and predictor but not that step; a fresh codec has step 0.

private let owrxSteps: [Int] = [
  7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55, 60, 66, 73, 80, 88, 97, 107, 118,
  130, 143, 157, 173, 190, 209, 230, 253, 279, 307, 337, 371, 408, 449, 494, 544, 598, 658, 724, 796, 876, 963, 1060,
  1166, 1282, 1411, 1552, 1707, 1878, 2066, 2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871, 5358, 5894, 6484,
  7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767,
]
private let owrxIndexAdjust: [Int] = [-1, -1, -1, -1, 2, 4, 6, 8, -1, -1, -1, -1, 2, 4, 6, 8]

/// One IMA ADPCM channel under the compatibility step rule.
private struct OwrxChannel {
  var index = 0, predictor = 0, step = 0
  mutating func clear() { index = 0; predictor = 0; step = 0 }
  mutating func load(index i: Int, predictor p: Int) { index = min(max(i, 0), 88); predictor = p }
  @inline(__always) mutating func code(_ c: Int) -> Int {
    let s = step
    var d = s >> 3
    if c & 4 != 0 { d += s }
    if c & 2 != 0 { d += s >> 1 }
    if c & 1 != 0 { d += s >> 2 }
    predictor = min(max(c & 8 != 0 ? predictor - d : predictor + d, -32768), 32767)
    index = min(max(index + owrxIndexAdjust[c], 0), 88)
    step = owrxSteps[index]
    return predictor
  }
}

/// One OpenWebRX audio stream (one message type): feed each message's payload in arrival order.
final class OwrxAudioDecoder {
  private enum Stage { case marker, header, data }
  private static let marker: [UInt8] = [0x53, 0x59, 0x4E, 0x43]   // "SYNC"
  private var ch = OwrxChannel()
  private var stage = Stage.marker
  private var matched = 0
  private var head = [UInt8](repeating: 0, count: 4)
  private var headN = 0
  private var dataLeft = 0

  /// Back to the start: nothing until the next marker, codec cleared (new profile / service).
  func reset() { ch.clear(); stage = .marker; matched = 0; headN = 0; dataLeft = 0 }

  func decode(_ data: ArraySlice<UInt8>) -> [Int16] {
    var out = [Int16](); out.reserveCapacity(data.count * 2)
    var i = data.startIndex
    let end = data.endIndex
    while i < end {
      switch stage {
      case .data:
        let take = min(dataLeft, end - i)
        for j in i..<(i + take) {
          let b = Int(data[j])
          out.append(Int16(ch.code(b & 0x0F)))
          out.append(Int16(ch.code(b >> 4)))
        }
        i += take; dataLeft -= take
        if dataLeft == 0 { stage = .marker; matched = 0 }
      case .marker:
        // Strict in-sequence match: a byte that breaks a partial match is dropped, not tried as a new start.
        matched = data[i] == Self.marker[matched] ? matched + 1 : 0
        i += 1
        if matched == 4 { stage = .header; headN = 0 }
      case .header:
        head[headN] = data[i]; headN += 1; i += 1
        if headN == 4 {
          let idx = Int(Int16(bitPattern: UInt16(head[0]) | (UInt16(head[1]) << 8)))
          let pred = Int(Int16(bitPattern: UInt16(head[2]) | (UInt16(head[3]) << 8)))
          ch.load(index: idx, predictor: pred)
          stage = .data; dataLeft = 1001
        }
      }
    }
    return out
  }
}

/// One compressed OpenWebRX FFT row (the payload after the type byte) → its bins in dB.
func decodeOwrxFftFrame(_ data: ArraySlice<UInt8>) -> [Float] {
  var ch = OwrxChannel()
  var row = [Float](); row.reserveCapacity(max(data.count * 2 - 10, 0))
  var k = -10
  for b in data {
    let a = ch.code(Int(b) & 0x0F); if k >= 0 { row.append(Float(Double(a) / 100)) }; k += 1
    let c = ch.code(Int(b) >> 4);   if k >= 0 { row.append(Float(Double(c) / 100)) }; k += 1
  }
  return row
}
