// harness.swift — replay gen_watch_vectors.mjs's TS session through a Swift copy of the watch auto-level and demand
// the same bytes. Built twice by run.sh:
//   -D JR   with spike/WristSDR/WristSDR/SignalProcessor.swift  (VibeSDR Jr's own processor, through its public API)
//   -D FWD  with ios/VibeSDR/WatchSpectrumForwarder.swift       (the locked-phone forwarder's WfAutoLevel, set up as
//                                                                its setLevels/start() set it up)
// Exact: every row byte, and dbMin / dbMax / wfDbMax to the last bit. Per scenario: frames, few-giants engaged, diffs.
import Foundation

let args = CommandLine.arguments
guard args.count >= 2 else { print("usage: harness <dir>"); exit(2) }
let dir = URL(fileURLWithPath: args[1])
let inB = [UInt8](try! Data(contentsOf: dir.appendingPathComponent("in.bin")))
let outB = [UInt8](try! Data(contentsOf: dir.appendingPathComponent("out.bin")))

struct Reader {
  let b: [UInt8]; var p = 0
  mutating func u8() -> UInt8 { defer { p += 1 }; return b[p] }
  mutating func i32() -> Int { var v: UInt32 = 0; for i in 0..<4 { v |= UInt32(b[p + i]) << (8 * i) }; p += 4; return Int(Int32(bitPattern: v)) }
  mutating func f64() -> Double { var v: UInt64 = 0; for i in 0..<8 { v |= UInt64(b[p + i]) << (8 * i) }; p += 8; return Double(bitPattern: v) }
  mutating func f32() -> Float { var v: UInt32 = 0; for i in 0..<4 { v |= UInt32(b[p + i]) << (8 * i) }; p += 4; return Float(bitPattern: v) }
  var done: Bool { p >= b.count }
}

#if JR
final class Under {
  var sp = SignalProcessor()
  func fresh() { sp = SignalProcessor() }
  func settings(ac: Double, br: Double, smooth: Bool, manual: Bool, mn: Double, mx: Double) {
    precondition(smooth, "Jr always smooths — the jr session never turns it off")
    sp.autoContrast = ac; sp.brightDb = br
    sp.manualRange = manual; sp.manualFloorDb = mn; sp.manualCeilDb = mx
  }
  func reset() { sp.reset() }
  func frame(_ bins: [Float], _ c: Double, _ bw: Double, _ now: Double) -> ([UInt8], Double, Double, Double) {
    let r = sp.process(bins, centerHz: c, bwHz: bw, nowMs: now)
    return (r, sp.actualMinDb, sp.actualMaxDb, sp.waterfallTopDb)
  }
}
let label = "jr "
#else
final class Under {
  var lv = WfAutoLevel()
  func fresh() { lv = WfAutoLevel() }
  func settings(ac: Double, br: Double, smooth: Bool, manual: Bool, mn: Double, mx: Double) {
    // as WatchSpectrumForwarder.setLevels
    lv.autoContrast = ac; lv.brightDb = br; lv.spatialSmooth = smooth
    lv.manualRange = manual ? (mn, mx) : nil
  }
  func reset() { lv.reset(adoptNext: true) }   // as WatchSpectrumForwarder.start()
  func frame(_ bins: [Float], _ c: Double, _ bw: Double, _ now: Double) -> ([UInt8], Double, Double, Double) {
    let r = lv.process(bins, centerHz: c, bwHz: bw, nowMs: now)
    return (r, lv.dbMin, lv.dbMax, lv.wfDbMax)
  }
}
let label = "fwd"
#endif

struct Sc { var name = ""; var frames = 0; var engaged = 0; var rowDiff = 0; var rangeDiff = 0; var bytesOff = 0 }
var scs: [Sc] = []
var r = Reader(b: inB), o = Reader(b: outB)
let u = Under()
var firstFail = ""
while !r.done {
  let tag = r.u8()
  switch tag {
  case 6:
    let len = Int(r.u8()); let name = String(decoding: inB[r.p ..< r.p + len], as: UTF8.self); r.p += len
    scs.append(Sc(name: name)); u.fresh()
  case 2:
    let ac = r.f64(), br = r.f64(); let sm = r.u8() != 0, man = r.u8() != 0; let mn = r.f64(), mx = r.f64()
    u.settings(ac: ac, br: br, smooth: sm, manual: man, mn: mn, mx: mx)
  case 4:
    u.reset()
  case 1:
    let n = r.i32(); let c = r.f64(), bw = r.f64(), now = r.f64()
    var bins = [Float](repeating: 0, count: n); for i in 0..<n { bins[i] = r.f32() }
    let on = o.i32(); precondition(on == n)
    let tMin = o.f64(), tMax = o.f64(), tWf = o.f64()
    let tRow = Array(outB[o.p ..< o.p + n]); o.p += n
    let (row, mn, mx, wf) = u.frame(bins, c, bw, now)
    var s = scs[scs.count - 1]
    s.frames += 1
    if tWf != tMax { s.engaged += 1 }
    var off = 0; for i in 0..<n where row[i] != tRow[i] { off += 1 }
    if off > 0 { s.rowDiff += 1; s.bytesOff += off }
    if mn.bitPattern != tMin.bitPattern || mx.bitPattern != tMax.bitPattern || wf.bitPattern != tWf.bitPattern { s.rangeDiff += 1 }
    if (off > 0 || mn.bitPattern != tMin.bitPattern || mx.bitPattern != tMax.bitPattern || wf.bitPattern != tWf.bitPattern) && firstFail.isEmpty {
      firstFail = "\(s.name) frame \(s.frames): ts \(tMin)/\(tMax)/\(tWf) swift \(mn)/\(mx)/\(wf), \(off) bytes off"
    }
    scs[scs.count - 1] = s
  default:
    print("bad tag \(tag) at \(r.p - 1)"); exit(2)
  }
}
var tot = Sc(name: "TOTAL")
for s in scs {
  print("  \(label) \(s.name.padding(toLength: 30, withPad: " ", startingAt: 0)) frames \(String(format: "%4d", s.frames))  engaged \(String(format: "%3d", s.engaged))  row diffs \(s.rowDiff)  range diffs \(s.rangeDiff)")
  tot.frames += s.frames; tot.engaged += s.engaged; tot.rowDiff += s.rowDiff; tot.rangeDiff += s.rangeDiff; tot.bytesOff += s.bytesOff
}
let ok = tot.rowDiff == 0 && tot.rangeDiff == 0
print("\(label): \(tot.frames) frames, \(tot.engaged) engaged, \(tot.rowDiff) row diffs (\(tot.bytesOff) bytes), \(tot.rangeDiff) range diffs — \(ok ? "PASS" : "FAIL")")
if !firstFail.isEmpty { print("  first: \(firstFail)") }
exit(ok ? 0 : 1)
