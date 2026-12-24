// Steer — any tune through OUR upmix (VibeUpmix51 flat + positioning fix, as Spatial Sound), its 7 speakers + sub placed
// anywhere around your head in 3D, heard through OUR head (SADIE II KU100, mirror-symmetric) + a shoebox room's first
// reflections, or through APPLE's (AVAudioEnvironmentNode HRTF HQ), or the ORIGINAL stereo. Scratch tool for Stuart, 12-24.
// Coordinates: x = right, y = up, z = FRONT (metres; your head at 0).
import SwiftUI
import AVFoundation
import Accelerate
import UniformTypeIdentifiers

struct P3: Equatable { var x: Float, y: Float, z: Float
  static func azEl(_ az: Float, _ el: Float, _ r: Float = 1) -> P3 {
    let a = az * .pi / 180, e = el * .pi / 180; return P3(x: r * sin(a) * cos(e), y: r * sin(e), z: r * cos(a) * cos(e)) }
}
let SPK = ["L", "R", "C", "Ls", "Rs", "Lh", "Rh"]
let UPCH = [0, 1, 2, 4, 5, 6, 7]                     // the upmix's channel for each speaker (3 = LFE, unused in flat mode)
let PAIRS = [0: 1, 1: 0, 3: 4, 4: 3, 5: 6, 6: 5]
let DEFAULT: [P3] = [P3.azEl(-30, 0), P3.azEl(30, 0), P3.azEl(0, 0), P3.azEl(-110, 0), P3.azEl(110, 0), P3.azEl(-45, 55), P3.azEl(45, 55)]
enum Mode: Int { case ours, apple, stereo }

final class Params {             // UI → audio thread (plain values: a test tool)
  var pos = DEFAULT
  var gain = [Float](repeating: 1, count: 7)
  var delay = [Int](repeating: 0, count: 7)          // extra samples (ours only)
  var subGain: Float = 1
  var mode = Mode.ours
  var roomOn = true, W: Float = 5, D: Float = 6, H: Float = 2.6, earY: Float = 1.2, refl: Float = 0.5
  var seatBack: Float = 3, seatLeft: Float = 2.5      // your head's distance from the back wall / the left wall
  var aimAuto = [Bool](repeating: true, count: 7), aimDown = [Float](repeating: 45, count: 7)
  var pattern = 0                                     // 0 BMR wide · 1 omni · 2 cone
  var tailOn = true, tailDB: Float = 0, rt60: Float = 0.35   // the late reverb: level re the room's physical level, decay time
  var absDB: [Float] = [0, 0, 0, 0, 0]               // reflection loss: side walls, front wall, back wall, floor, ceiling
  var autoRT = false
  var calibrated = true                               // like an AV receiver's setup: every speaker equally loud at the seat
  func meanD() -> Float { pos.reduce(Float(0)) { $0 + max(0.3, sqrt($1.x * $1.x + $1.y * $1.y + $1.z * $1.z)) } / 7 }   // keeps the overall level
  func tailKeyNow() -> String { "\(W) \(D) \(H) \(rt60) \(autoRT) \(absDB) \(refl)" }
  func surf(_ k: Int) -> Float { [0, 0, 0, 1, 2, 3, 4][k] == 0 && k == 0 ? 0 : absDB[[0, 0, 0, 1, 2, 3, 4][k]] }   // image k → surface
  /** Sabine RT60 from the surfaces (α = 1 − r²) + 4 m² of furniture and people */
  func sabine() -> Float {
    let r0 = refl, a = { (db: Float) -> Float in let r = r0 * powf(10, db / 20); return max(0.03, 1 - r * r) }
    let A = 2 * D * H * a(absDB[0]) + W * H * a(absDB[1]) + W * H * a(absDB[2]) + W * D * a(absDB[3]) + W * D * a(absDB[4]) + 4
    return min(1.5, max(0.1, 0.161 * W * D * H / A)) }
  var gOurs: Float = 1
  var version = 0
}

final class HRIRSet {
  let n: Int, taps: Int
  var dirs: [Float] = [], ir: [Float] = []
  init(url: URL) {
    let d = try! Data(contentsOf: url)
    let h = d.withUnsafeBytes { Array($0.bindMemory(to: Int32.self).prefix(2)) }; n = Int(h[0]); taps = Int(h[1])
    let f: [Float] = d.withUnsafeBytes { Array($0.bindMemory(to: Float.self)) }
    let pos = Array(f[2..<(2 + n * 2)]); ir = Array(f[(2 + n * 2)...])
    for i in 0..<n { let az = pos[i * 2] * .pi / 180, el = pos[i * 2 + 1] * .pi / 180; dirs += [sin(az) * cos(el), sin(el), cos(az) * cos(el)] }
  }
  func nearest(_ p: P3) -> Int {
    let r = max(1e-6, sqrt(p.x * p.x + p.y * p.y + p.z * p.z)); let ux = p.x / r, uy = p.y / r, uz = p.z / r
    var best = 0; var bd: Float = -2
    for i in 0..<n { let d = dirs[i * 3] * ux + dirs[i * 3 + 1] * uy + dirs[i * 3 + 2] * uz; if d > bd { bd = d; best = i } }
    return best
  }
}

struct Tap: Equatable { var delay: Int, gain: Float, ir: Int }

final class Engine: ObservableObject {
  static let shared = Engine()
  let eng = AVAudioEngine(), env = AVAudioEnvironmentNode()
  var players: [AVAudioPlayerNode] = []; let subPlayer = AVAudioPlayerNode(), stereoPlayer = AVAudioPlayerNode()
  var src: AVAudioSourceNode!
  let p = Params()
  let hrir: HRIRSet; let T: Int
  let sr: Double = 48000
  // the tune: 7 speaker feeds (upmixed), the sub feed, the original stereo — all aligned (upmix latency removed)
  var feed: [[Float]] = [], sub: [Float] = [], st: [[Float]] = [[], []]
  var raw: [[Float]] = [], subParts: [[Float]] = []            // the upmix's own feeds · each one's part below the crossover
  var managedVersion = 0
  // ── VIRTUAL YPAO: each speaker's feed EQ'd so its TONE at the ears (both ears' power) matches a speaker straight ahead;
  //    the same filter on both ears keeps every interaural cue. Broad (1-octave) so the pinna notches that say "above" stay;
  //    full correction 300 Hz–5 kHz, half above, none below 150 Hz / above 16 kHz, ±8 dB at most. Linear phase, 255 taps (all speakers).
  var eqOn = false, eqFeed: [[Float]] = [], eqKey = [Int](repeating: -1, count: 7), eqBusy = false, eqPending = false
  var eqCurve = [[Float]](repeating: [], count: 7)          // dB at 1/3-octave points, for the panel
  static let EQN = 255
  func hrirPower(_ i: Int) -> [Double] {
    (0...256).map { k in var P = 0.0
      for e in 0..<2 { var re = 0.0, im = 0.0
        for t in 0..<T { let v = Double(hrir.ir[(i * 2 + e) * T + t]), w = -2 * Double.pi * Double(k * t) / 512; re += v * cos(w); im += v * sin(w) }
        P += re * re + im * im }
      return P } }
  func eqFIR(_ i: Int) -> ([Float], [Float]) {
    let ref = hrirPower(hrir.nearest(P3(x: 0, y: 0, z: 1))), pw = hrirPower(i)
    func sm(_ x: [Double], _ k: Int) -> Double { let lo = max(1, Int(Double(k) / 1.414)), hi = min(256, max(lo, Int(Double(k) * 1.414))); return x[lo...hi].reduce(0, +) / Double(hi - lo + 1) }
    var mag = [Double](repeating: 1, count: 257)
    for k in 1...256 { let f = Double(k) * 48000 / 512
      var w = 0.0
      if f >= 300 && f <= 5000 { w = 1 } else if f > 150 && f < 300 { w = (f - 150) / 150 } else if f > 5000 && f <= 12000 { w = 0.5 } else if f > 12000 && f < 16000 { w = 0.5 * (16000 - f) / 4000 }
      let db = max(-8, min(8, 10 * log10(sm(ref, k) / max(1e-12, sm(pw, k)))))
      mag[k] = pow(10, w * db / 20) }
    mag[0] = 1
    var h = [Float](repeating: 0, count: Self.EQN)
    for n in 0..<Self.EQN { let m = Double(n - Self.EQN / 2); var v = mag[0] + mag[256] * cos(Double.pi * m)
      for k in 1..<256 { v += 2 * mag[k] * cos(2 * Double.pi * Double(k) * m / 512) }
      h[n] = Float(v / 512 * (0.5 - 0.5 * cos(2 * Double.pi * Double(n + 1) / Double(Self.EQN + 1)))) }
    let pts: [Double] = [100, 200, 400, 800, 1600, 3150, 6300, 12500]
    let curve = pts.map { f -> Float in let k = min(256, max(1, Int(f / 93.75 + 0.5))); return Float(20 * log10(mag[k])) }
    return (h, curve)
  }
  func refreshEQ() {
    guard eqOn, N > 0, feed.count == 7 else { return }
    if eqBusy { eqPending = true; return }
    let keys = (0..<7).map { hrir.nearest(p.pos[$0]) }
    if keys == eqKey && eqFeed.count == 7 && eqFeed[0].count == N { return }
    eqBusy = true
    let src = feed, old = eqKey, n = N
    DispatchQueue.global(qos: .userInitiated).async {
      var out = self.eqFeed.count == 7 && self.eqFeed[0].count == n ? self.eqFeed : [[Float]](repeating: [], count: 7)
      var curves = self.eqCurve
      DispatchQueue.concurrentPerform(iterations: 7) { s in
        if keys[s] == old[s] && out[s].count == n { return }
        let (h, c) = self.eqFIR(keys[s])
        let x = [Float](repeating: 0, count: Self.EQN - 1) + src[s]
        var y = [Float](repeating: 0, count: n)
        vDSP_conv(x, 1, h, 1, &y, 1, vDSP_Length(n), vDSP_Length(Self.EQN))
        out[s] = y; curves[s] = c }
      DispatchQueue.main.async {
        self.eqFeed = out; self.eqKey = keys; self.eqCurve = curves; self.eqBusy = false; self.eqVersion += 1
        if self.eqPending { self.eqPending = false; self.refreshEQ() } } }
  }
  @Published var eqVersion = 0
  // ── TONE CALIBRATION (YPAO's "flat" target): the whole render's measured response vs the original, generic room, 8 songs,
  //    loudness-matched (12-24 02:05) — the same on every song, so it is the system's, not the music's. Inverted 200 Hz–16 kHz,
  //    bass left as the user set it. Linear phase, 511 taps, both ears the same (no cue touched).
  var toneOn = true
  static let tonePts: [Double] = [100,125,160,200,250,315,400,500,630,800,1000,1250,1600,2000,2500,3150,4000,5000,6300,8000,10000,12500,16000]
  static let toneMeas: [Double] = [1.8,0.6,1.0,-0.8,0.1,-1.0,-1.5,-2.1,-2.6,-3.4,-1.9,-2.0,-3.1,-3.1,-1.5,-0.2,0.2,0.2,0.8,-0.9,-5.1,-1.7,-0.5]
  static let toneFIR: [Float] = {
    let NT = 511, NF = 2048
    func corr(_ f: Double) -> Double {
      if f <= 160 { return 0 }
      let lf = log(f); var db = -toneMeas.last!
      if f < tonePts.last! { for i in 0..<(tonePts.count - 1) where f >= tonePts[i] && f < tonePts[i + 1] {
        let t = (lf - log(tonePts[i])) / (log(tonePts[i + 1]) - log(tonePts[i])); db = -(toneMeas[i] * (1 - t) + toneMeas[i + 1] * t) } }
      let w = f < 250 ? (f - 160) / 90 : 1
      return max(-6, min(6, db)) * w }
    let mag = (0...NF / 2).map { k in pow(10, corr(Double(k) * 48000 / Double(NF)) / 20) }
    return (0..<NT).map { n in let m = Double(n - NT / 2); var v = mag[0] + mag[NF / 2] * cos(Double.pi * m)
      for k in 1..<(NF / 2) { v += 2 * mag[k] * cos(2 * Double.pi * Double(k) * m / Double(NF)) }
      return Float(v / Double(NF) * (0.5 - 0.5 * cos(2 * Double.pi * Double(n + 1) / Double(NT + 1)))) } }()
  var toneHist = [[Float]](repeating: [Float](repeating: 0, count: 510), count: 2), toneBuf: [Float] = [], toneOut: [Float] = []
  func toneApply(_ F: Int, _ oL: UnsafeMutablePointer<Float>, _ oR: UnsafeMutablePointer<Float>) {
    let L = Self.toneFIR.count - 1
    if toneBuf.count < F + L { toneBuf = [Float](repeating: 0, count: F + L); toneOut = [Float](repeating: 0, count: F) }
    for (c, o) in [oL, oR].enumerated() {
      for i in 0..<L { toneBuf[i] = toneHist[c][i] }
      for i in 0..<F { toneBuf[L + i] = o[i] }
      for i in 0..<L { toneHist[c][i] = toneBuf[F + i] }
      vDSP_conv(toneBuf, 1, Self.toneFIR, 1, &toneOut, 1, vDSP_Length(F), vDSP_Length(L + 1))
      for i in 0..<F { o[i] = toneOut[i] } }
  }
  var subDelay = 0, hrirDC: Float = 1, managed = true, xoverHz: Double = 160
  /** BASS MANAGEMENT as a real AV receiver: every speaker loses everything below fc (LR4 high-pass), the sub gets each speaker's
   *  part below fc (LR4 low-pass) — LR4 high + low sum flat. Off = full-range speakers, no sub. */
  static func lr4(_ x: [Float], _ fc: Double, high: Bool) -> [Float] {
    let w = tan(Double.pi * fc / 48000), k2 = w * w, q = sqrt(2.0), a0 = 1 + q * w + k2
    let b0 = high ? 1 / a0 : k2 / a0, b1 = high ? -2 / a0 : 2 * k2 / a0, b2 = b0, a1 = 2 * (k2 - 1) / a0, a2 = (1 - q * w + k2) / a0
    var y = [Float](repeating: 0, count: x.count); var z = [Double](repeating: 0, count: 8)
    for j in 0..<x.count { var v = Double(x[j])
      for stg in 0..<2 { let o = stg * 4; let u = b0 * v + b1 * z[o] + b2 * z[o + 1] - a1 * z[o + 2] - a2 * z[o + 3]; z[o + 1] = z[o]; z[o] = v; z[o + 3] = z[o + 2]; z[o + 2] = u; v = u }
      y[j] = Float(v) }
    return y
  }
  func manage(on: Bool, fc: Double) {
    managed = on; xoverHz = fc
    guard !raw.isEmpty else { return }
    let r = raw
    DispatchQueue.global(qos: .userInitiated).async {
      var f = r, parts = [[Float]](repeating: [], count: 7)
      if on { DispatchQueue.concurrentPerform(iterations: 7) { s in f[s] = Self.lr4(r[s], fc, high: true); parts[s] = Self.lr4(r[s], fc, high: false) } }
      else { for s in 0..<7 { parts[s] = [Float](repeating: 0, count: r[s].count) } }
      DispatchQueue.main.async {
        self.paused = true; for q in self.players + [self.subPlayer, self.stereoPlayer] { q.stop() }
        self.feed = f; self.subParts = parts; self.last = [[Tap?]](repeating: [Tap?](repeating: nil, count: 7), count: 7)
        self.eqKey = [Int](repeating: -1, count: 7); self.eqFeed = []; self.refreshEQ(); self.schedule(); self.paused = false; self.managedVersion += 1 }
    }
  }
  var N = 0, readPos = 0, paused = true, offline = false
  var taps: [[Tap]] = [], last: [[Tap?]] = [], tapsVersion = -1
  var seg: [Float] = [], c1: [Float] = [], c2: [Float] = []
  @Published var status = "Loading…"
  @Published var title = ""
  var appleBlend: Float = 0, gApple: Float = 1

  init() {
    let res = Bundle.main.resourceURL!
    hrir = HRIRSet(url: res.appendingPathComponent("hrir.bin")); T = hrir.taps
    do { var dc: Float = 0; for i in 0..<hrir.n { for e in 0..<2 { var sm: Float = 0; for t in 0..<T { sm += hrir.ir[(i * 2 + e) * T + t] }; dc += abs(sm) } }
         hrirDC = dc / Float(hrir.n * 2)
         let f0 = hrir.nearest(P3(x: 0, y: 0, z: 1)); var pk = 0; var pv: Float = 0
         for t in 0..<T { let v = abs(hrir.ir[(f0 * 2) * T + t]) + abs(hrir.ir[(f0 * 2 + 1) * T + t]); if v > pv { pv = v; pk = t } }
         subDelay = pk }
    last = [[Tap?]](repeating: [Tap?](repeating: nil, count: 7), count: 7)
    let stereo = AVAudioFormat(standardFormatWithSampleRate: sr, channels: 2)!, mono = AVAudioFormat(standardFormatWithSampleRate: sr, channels: 1)!
    src = AVAudioSourceNode(format: stereo) { [unowned self] _, _, frames, abl -> OSStatus in
      if self.offline { let o = UnsafeMutableAudioBufferListPointer(abl); for b in o { memset(b.mData!, 0, Int(b.mDataByteSize)) }; return noErr }
      self.renderOurs(Int(frames), abl); return noErr }
    eng.attach(src); eng.connect(src, to: eng.mainMixerNode, format: stereo)
    eng.attach(env)
    env.listenerPosition = AVAudio3DPoint(x: 0, y: 0, z: 0)
    env.distanceAttenuationParameters.distanceAttenuationModel = .inverse
    env.distanceAttenuationParameters.referenceDistance = 1; env.distanceAttenuationParameters.rolloffFactor = 1
    env.reverbParameters.enable = true; env.reverbParameters.loadFactoryReverbPreset(.mediumRoom); env.reverbParameters.level = 0
    for _ in 0..<7 { let q = AVAudioPlayerNode(); eng.attach(q); eng.connect(q, to: env, format: mono); q.renderingAlgorithm = .HRTFHQ; q.sourceMode = .pointSource; players.append(q) }
    eng.connect(env, to: eng.mainMixerNode, format: nil)
    eng.attach(subPlayer); eng.connect(subPlayer, to: eng.mainMixerNode, format: mono)
    eng.attach(stereoPlayer); eng.connect(stereoPlayer, to: eng.mainMixerNode, format: stereo)
    if ProcessInfo.processInfo.environment["STEER_SETTINGS"] == nil { try! eng.start() }   // batch renders never open the audio device (pops in the headphones)
    load(res.appendingPathComponent("drummer.wav"))
  }

  // ── loading: any audio file → 48 kHz stereo → our upmix (offline, once) → feeds
  func load(_ url: URL) {
    paused = true; for q in players + [subPlayer, stereoPlayer] { q.stop() }
    DispatchQueue.main.async { self.status = "Upmixing…"; self.title = url.deletingPathExtension().lastPathComponent }
    DispatchQueue.global(qos: .userInitiated).async {
      guard let (l, r) = Self.read48k(url) else { DispatchQueue.main.async { self.status = "Could not read that file" }; return }
      let n = l.count, LAT = 2048
      let up = VibeUpmix51(height: false, top2: true, flat: true)
      let li = l + [Float](repeating: 0, count: LAT), ri = r + [Float](repeating: 0, count: LAT)
      var out = [Float](repeating: 0, count: li.count * 8)
      var i = 0
      while i < li.count { let k = min(480, li.count - i)
        li.withUnsafeBufferPointer { lp in ri.withUnsafeBufferPointer { rp in out.withUnsafeMutableBufferPointer { o in
          up.process(l: lp.baseAddress! + i, r: rp.baseAddress! + i, frames: k, dst: o.baseAddress! + i * 8) } } }
        i += k }
      var f = [[Float]](repeating: [Float](repeating: 0, count: n), count: 7)
      for s in 0..<7 { let c = UPCH[s]; for j in 0..<n { f[s][j] = out[(j + LAT) * 8 + c] } }
      DispatchQueue.main.async {
        self.raw = f; self.feed = f; self.subParts = [[Float]](repeating: [Float](repeating: 0, count: n), count: 7); self.st = [l, r]; self.N = n; self.readPos = 0
        self.last = [[Tap?]](repeating: [Tap?](repeating: nil, count: 7), count: 7); self.tapsVersion = -1
        self.status = String(format: "Playing — %.0f s, looping", Double(n) / self.sr)
        self.manage(on: self.managed, fc: self.xoverHz)
      }
    }
  }
  static func read48k(_ url: URL) -> ([Float], [Float])? {
    guard let file = try? AVAudioFile(forReading: url) else { return nil }
    let inF = file.processingFormat
    guard let inBuf = AVAudioPCMBuffer(pcmFormat: inF, frameCapacity: AVAudioFrameCount(file.length)), (try? file.read(into: inBuf)) != nil else { return nil }
    let outF = AVAudioFormat(standardFormatWithSampleRate: 48000, channels: 2)!
    guard let conv = AVAudioConverter(from: inF, to: outF) else { return nil }
    let cap = AVAudioFrameCount(Double(inBuf.frameLength) * 48000 / inF.sampleRate + 4096)
    let outBuf = AVAudioPCMBuffer(pcmFormat: outF, frameCapacity: cap)!
    var done = false
    _ = conv.convert(to: outBuf, error: nil) { _, stt in if done { stt.pointee = .endOfStream; return nil }; done = true; stt.pointee = .haveData; return inBuf }
    let n = Int(outBuf.frameLength)
    return (Array(UnsafeBufferPointer(start: outBuf.floatChannelData![0], count: n)), Array(UnsafeBufferPointer(start: outBuf.floatChannelData![1], count: n)))
  }
  /** jump to a point in the tune: every path restarts from there in step */
  func seek(_ frac: Double) {
    guard N > 0 else { return }
    paused = true; for q in players + [subPlayer, stereoPlayer] { q.stop() }
    let at = min(N - 1, max(0, Int(frac * Double(N))))
    last = [[Tap?]](repeating: [Tap?](repeating: nil, count: 7), count: 7)
    schedule(from: at); readPos = at; paused = false
  }
  func schedule(from: Int = 0) {
    let mono = AVAudioFormat(standardFormatWithSampleRate: sr, channels: 1)!, stereo = AVAudioFormat(standardFormatWithSampleRate: sr, channels: 2)!
    func mb(_ x: [Float], _ o: Int = 0) -> AVAudioPCMBuffer { let n = N - o; let b = AVAudioPCMBuffer(pcmFormat: mono, frameCapacity: AVAudioFrameCount(n))!; b.frameLength = AVAudioFrameCount(n)
      x.withUnsafeBufferPointer { b.floatChannelData![0].update(from: $0.baseAddress! + o, count: n) }; return b }
    func sched(_ q: AVAudioPlayerNode, _ x: [Float]) { if from > 0 { q.scheduleBuffer(mb(x, from), at: nil) }; q.scheduleBuffer(mb(x), at: nil, options: .loops) }
    for s in 0..<7 { sched(players[s], feed[s]) }
    var sb = [Float](repeating: 0, count: N)
    for s in 0..<7 where subParts[s].count == N { let q = p.pos[s]; let g = p.gain[s] / (p.calibrated ? p.meanD() : max(0.3, sqrt(q.x * q.x + q.y * q.y + q.z * q.z))); for j in 0..<N { sb[j] += subParts[s][j] * g } }
    sub = sb
    sched(subPlayer, sub)
    let sbuf = AVAudioPCMBuffer(pcmFormat: stereo, frameCapacity: AVAudioFrameCount(N))!; sbuf.frameLength = AVAudioFrameCount(N)
    for c in 0..<2 { st[c].withUnsafeBufferPointer { sbuf.floatChannelData![c].update(from: $0.baseAddress!, count: N) } }
    if from > 0 { let n = N - from; let sb2 = AVAudioPCMBuffer(pcmFormat: stereo, frameCapacity: AVAudioFrameCount(n))!; sb2.frameLength = AVAudioFrameCount(n)
      for c in 0..<2 { st[c].withUnsafeBufferPointer { sb2.floatChannelData![c].update(from: $0.baseAddress! + from, count: n) } }
      stereoPlayer.scheduleBuffer(sb2, at: nil) }
    stereoPlayer.scheduleBuffer(sbuf, at: nil, options: .loops)
    let t = AVAudioTime(hostTime: mach_absolute_time() + AVAudioTime.hostTime(forSeconds: 0.2))
    for q in players + [subPlayer, stereoPlayer] { q.play(at: t) }
    apply()
  }
  func applePreset(_ i: Int) { env.reverbParameters.loadFactoryReverbPreset([.smallRoom, .mediumRoom, .largeRoom, .mediumHall, .plate][i]) }
  /** Apple / original paths: positions + volumes (ours reads Params on the audio thread). */
  func apply() {
    let m = p.mode
    for s in 0..<7 { let q = p.pos[s]; players[s].position = AVAudio3DPoint(x: q.x, y: q.y, z: -q.z); players[s].volume = min(8, p.gain[s] * (p.calibrated ? max(0.3, sqrt(q.x * q.x + q.y * q.y + q.z * q.z)) / p.meanD() : 1)); players[s].reverbBlend = appleBlend }
    env.outputVolume = m == .apple ? gApple : 0
    subPlayer.volume = m == .apple ? p.subGain * gApple : 0
    stereoPlayer.volume = m == .stereo ? 1 : 0
  }

  // ── OURS: every speaker = direct + 6 first-order reflections (image sources), each through the nearest SADIE HRIR
  func makeTaps() {
    let P = p; let W = P.W, D = P.D, fl = -P.earY, ce = P.H - P.earY
    taps = (0..<7).map { s in
      let q = P.pos[s]
      let xr = W - P.seatLeft, xl = -P.seatLeft, zf = D - P.seatBack, zb = -P.seatBack
      let img = [q, P3(x: 2 * xr - q.x, y: q.y, z: q.z), P3(x: 2 * xl - q.x, y: q.y, z: q.z), P3(x: q.x, y: q.y, z: 2 * zf - q.z), P3(x: q.x, y: q.y, z: 2 * zb - q.z),
                 P3(x: q.x, y: 2 * fl - q.y, z: q.z), P3(x: q.x, y: 2 * ce - q.y, z: q.z)]
      let d0 = sqrt(q.x * q.x + q.y * q.y + q.z * q.z)
      // where the speaker points: at you, or across the room towards you and tilted down
      var A: P3
      if P.aimAuto[s] { A = P3(x: -q.x / max(d0, 1e-6), y: -q.y / max(d0, 1e-6), z: -q.z / max(d0, 1e-6)) }
      else { let hh = max(1e-6, sqrt(q.x * q.x + q.z * q.z)), t = P.aimDown[s] * .pi / 180
             A = P3(x: -q.x / hh * cos(t), y: -sin(t), z: -q.z / hh * cos(t)) }
      return img.enumerated().map { k, m in
        let d = sqrt(m.x * m.x + m.y * m.y + m.z * m.z)
        // the direction the sound LEAVES the speaker on this path: (listener − image) with the wall's axis flipped
        var v = P3(x: -m.x, y: -m.y, z: -m.z)
        if k == 1 || k == 2 { v.x = -v.x } else if k == 3 || k == 4 { v.z = -v.z } else if k == 5 || k == 6 { v.y = -v.y }
        let c = (A.x * v.x + A.y * v.y + A.z * v.z) / max(d, 1e-6)
        let dir: Float = P.pattern == 1 ? 1 : (P.pattern == 0 ? 0.6 + 0.4 * c : max(0.03, powf(0.5 + 0.5 * c, 2)))
        let g = (k == 0 ? 1 : (P.roomOn ? P.refl * powf(10, P.surf(k) / 20) : 0)) / max(0.3, d) * P.gain[s] * P.gOurs * dir * (P.calibrated ? max(0.3, d0) / P.meanD() : 1)
        let dl = P.delay[s] + (k == 0 ? 0 : max(0, Int(((d - d0) / 343 * Float(sr)).rounded())))
        return Tap(delay: dl, gain: g, ir: hrir.nearest(m))
      }
    }
    tapsVersion = P.version
  }
  /** each reflection's arrival after the direct sound, ms (geometry only — for the panel) */
  func reflectionList(_ s: Int) -> [Float] {
    let P = p; let q = P.pos[s]; let W = P.W, D = P.D, fl = -P.earY, ce = P.H - P.earY
    let xr = W - P.seatLeft, xl = -P.seatLeft, zf = D - P.seatBack, zb = -P.seatBack
    let img = [P3(x: 2 * xr - q.x, y: q.y, z: q.z), P3(x: 2 * xl - q.x, y: q.y, z: q.z), P3(x: q.x, y: q.y, z: 2 * zf - q.z), P3(x: q.x, y: q.y, z: 2 * zb - q.z),
               P3(x: q.x, y: 2 * fl - q.y, z: q.z), P3(x: q.x, y: 2 * ce - q.y, z: q.z)]
    let d0 = sqrt(q.x * q.x + q.y * q.y + q.z * q.z)
    return img.map { m in (sqrt(m.x * m.x + m.y * m.y + m.z * m.z) - d0) / 343 * 1000 }
  }
  // ── the ROOM TAIL: an 8-line feedback delay network fed by every speaker's POWER (not its distance), so its level is the same
  //    wherever the speakers are — the direct-to-reverberant ratio is the distance cue. Sabine: critical distance rc = 0.057·√(V/RT60).
  var fdn = [[Float]](repeating: [Float](repeating: 0, count: 8192), count: 8), fdnLen = [Int](repeating: 1000, count: 8), fdnG = [Float](repeating: 0.5, count: 8)
  var fdnPos = 0, fdnLP = [Float](repeating: 0, count: 8), tailScale: Float = 0, tailKey = ""
  var pre = [Float](repeating: 0, count: 4096), prePos = 0, preLen = 720, hp1: (Float, Float) = (0, 0), hp2: (Float, Float) = (0, 0)
  let sL: [Float] = [1, -1, 1, -1, 1, -1, 1, -1], sR: [Float] = [1, 1, -1, -1, 1, 1, -1, -1]
  var diffuseE: Float = -1
  func setupTail() {
    let P = p; let V = max(4, P.W * P.D * P.H), k = powf(V / 54, 1.0 / 3); let RT = P.autoRT ? P.sabine() : P.rt60
    let base: [Float] = [1031, 1327, 1523, 1787, 1999, 2269, 2531, 2801]
    for j in 0..<8 { fdnLen[j] = min(8191, max(200, Int(base[j] * k))); fdnG[j] = powf(10, -3 * Float(fdnLen[j]) / Float(sr) / max(0.05, RT)) }
    preLen = min(4000, max(48, Int(Float(sr) * (2 * powf(V, 1.0 / 3) / 343))))   // ≈ after the first reflections
    if diffuseE < 0 { var e: Float = 0; for i in 0..<hrir.n { for t in 0..<T { let v = hrir.ir[(i * 2) * T + t]; e += v * v } }; diffuseE = e / Float(hrir.n) }
    // measure the network's energy for a unit impulse, then scale so its output = the room's reverberant energy (1/rc)² × the head
    var buf = [[Float]](repeating: [Float](repeating: 0, count: 8192), count: 8), pos = 0, lp = [Float](repeating: 0, count: 8), E: Float = 0
    for n in 0..<Int(sr * Double(min(2, RT * 2))) {
      var o = [Float](repeating: 0, count: 8); var sum: Float = 0
      for j in 0..<8 { o[j] = buf[j][(pos - fdnLen[j] + 8192) % 8192]; sum += o[j] }
      for j in 0..<8 { let fb = (o[j] - 0.25 * sum) * fdnG[j]; lp[j] += 0.55 * (fb - lp[j]); buf[j][pos] = lp[j] + (n == 0 ? 1 : 0) }
      let yl = (0..<8).reduce(Float(0)) { $0 + o[$1] * sL[$1] }; E += yl * yl
      pos = (pos + 1) % 8192 }
    let rc = 0.057 * sqrtf(V / max(0.05, RT))
    tailScale = sqrtf(diffuseE / max(E, 1e-9)) / rc
    tailKey = P.tailKeyNow()
  }
  func tail(_ F: Int, _ oL: UnsafeMutablePointer<Float>, _ oR: UnsafeMutablePointer<Float>) {
    let P = p; if !(P.tailOn && P.roomOn) { return }
    if tailKey != P.tailKeyNow() { setupTail() }
    let g = tailScale * powf(10, P.tailDB / 20) * P.gOurs
    let a: Float = 0.9806   // one-pole high-pass ~150 Hz, twice: no tail in the bass
    for i in 0..<F {
      var x: Float = 0; for s in 0..<7 { x += feed[s][(readPos + i) % N] * P.gain[s] }
      let y1 = a * (hp1.1 + x - hp1.0); hp1 = (x, y1); let y2 = a * (hp2.1 + y1 - hp2.0); hp2 = (y1, y2)
      pre[prePos] = y2; let xin = pre[(prePos - preLen + 4096) % 4096]; prePos = (prePos + 1) % 4096
      var o = [Float](repeating: 0, count: 8); var sum: Float = 0
      for j in 0..<8 { o[j] = fdn[j][(fdnPos - fdnLen[j] + 8192) % 8192]; sum += o[j] }
      var l: Float = 0, r: Float = 0
      for j in 0..<8 { let fb = (o[j] - 0.25 * sum) * fdnG[j]; fdnLP[j] += 0.55 * (fb - fdnLP[j]); fdn[j][fdnPos] = fdnLP[j] + xin; l += o[j] * sL[j]; r += o[j] * sR[j] }
      fdnPos = (fdnPos + 1) % 8192
      oL[i] += l * g; oR[i] += r * g
    }
  }
  /** ★ the app's VibeRoom: every speaker's 7 taps summed into one 2048-tap FIR per ear + the constants of the sub, tail and tone */
  func bake(to path: String) {
    makeTaps(); setupTail()
    let NF = 2048; var fir = [Float](repeating: 0, count: 7 * 2 * NF); var maxd = 0
    for s in 0..<7 { for t in taps[s] where t.gain != 0 { maxd = max(maxd, t.delay)
      for e in 0..<2 { for k in 0..<T where t.delay + k < NF { fir[(s * 2 + e) * NF + t.delay + k] += t.gain * hrir.ir[(t.ir * 2 + e) * T + k] } } } }
    let P = p
    let w: [Float] = (0..<7).map { k in let q = P.pos[k]; return P.subGain * P.gOurs * P.gain[k] * hrirDC / (P.calibrated ? P.meanD() : max(0.3, sqrt(q.x * q.x + q.y * q.y + q.z * q.z))) }
    let tg = (P.tailOn && P.roomOn) ? tailScale * powf(10, P.tailDB / 20) * P.gOurs : 0
    let j: [String: Any] = ["xover": xoverHz, "managed": managed, "subW": w, "subDelay": subDelay + (eqOn ? Self.EQN / 2 : 0), "tailGain": tg,
      "tailIn": P.gain, "fdnLen": fdnLen, "fdnG": fdnG, "preLen": preLen, "tone": toneOn, "toneFIR": Self.toneFIR, "maxTapDelay": maxd, "eq": eqOn,
      "fir": Data(fir.withUnsafeBufferPointer { Data(buffer: $0) }).base64EncodedString()]
    let d = try! JSONSerialization.data(withJSONObject: j, options: [.sortedKeys])
    try! d.write(to: URL(fileURLWithPath: path)); print("baked", path, "max tap delay", maxd); fflush(stdout)
  }
  func outside() -> [String] {
    let P = p; return (0..<7).compactMap { s in let q = P.pos[s]
      return (q.x < -P.seatLeft || q.x > P.W - P.seatLeft || q.z < -P.seatBack || q.z > P.D - P.seatBack || q.y < -P.earY || q.y > P.H - P.earY) ? SPK[s] : nil } }
  func renderOurs(_ F: Int, _ abl: UnsafeMutablePointer<AudioBufferList>) {
    let out = UnsafeMutableAudioBufferListPointer(abl)
    let oL = out[0].mData!.assumingMemoryBound(to: Float.self), oR = out[1].mData!.assumingMemoryBound(to: Float.self)
    for i in 0..<F { oL[i] = 0; oR[i] = 0 }
    if paused || N == 0 { return }
    defer { readPos = (readPos + F) % N }
    if p.mode != .ours { return }
    if tapsVersion != p.version || taps.isEmpty { makeTaps() }
    let L = T - 1
    if seg.count < F + L { seg = [Float](repeating: 0, count: F + L); c1 = [Float](repeating: 0, count: F); c2 = c1 }
    for s in 0..<7 {
      for k in 0..<7 {
        let new = taps[s][k], old = last[s][k] ?? new
        if new.gain == 0 && old.gain == 0 { last[s][k] = new; continue }
        for ear in 0..<2 {
          conv(s, new, ear, F, &c1)
          if old != new { conv(s, old, ear, F, &c2); for i in 0..<F { let w = Float(i) / Float(F); c1[i] = c1[i] * w + c2[i] * (1 - w) } }
          let o = ear == 0 ? oL : oR
          for i in 0..<F { o[i] += c1[i] }
        }
        last[s][k] = new
      }
    }
    tail(F, oL, oR)
    if managed && p.subGain > 0 && subParts.count == 7 {
      let w: [Float] = (0..<7).map { k in let q = p.pos[k]; return p.subGain * p.gOurs * p.gain[k] * hrirDC / (p.calibrated ? p.meanD() : max(0.3, sqrt(q.x * q.x + q.y * q.y + q.z * q.z))) }
      for i in 0..<F { let j = ((readPos + i - subDelay - (eqOn ? Self.EQN / 2 : 0)) % N + N) % N; var v: Float = 0
        for k in 0..<7 { v += subParts[k][j] * w[k] }; oL[i] += v; oR[i] += v } }
    if toneOn { toneApply(F, oL, oR) }
  }
  /** the whole tune with the current OURS settings → a 48 kHz stereo WAV (same maths as the live path, its own play position) */
  func renderFile(to url: URL, done: @escaping (String) -> Void) {
    let keepPos = readPos, keepMode = p.mode, keepLast = last
    paused = true
    DispatchQueue.global(qos: .userInitiated).async {
      Thread.sleep(forTimeInterval: 0.1)
      self.p.mode = .ours; self.readPos = 0; self.makeTaps(); self.last = self.taps.map { $0.map { Optional($0) } }
      let F = 512, fmt = AVAudioFormat(standardFormatWithSampleRate: self.sr, channels: 2)!
      let all = AVAudioPCMBuffer(pcmFormat: fmt, frameCapacity: AVAudioFrameCount(self.N + F))!
      let blk = AVAudioPCMBuffer(pcmFormat: fmt, frameCapacity: AVAudioFrameCount(F))!; blk.frameLength = AVAudioFrameCount(F)
      self.toneHist = [[Float]](repeating: [Float](repeating: 0, count: 510), count: 2)
      var w = 0; self.paused = false; self.offline = true
      while w < self.N { self.renderOurs(F, blk.mutableAudioBufferList)
        let k = min(F, self.N - w)
        for c in 0..<2 { (all.floatChannelData![c] + w).update(from: blk.floatChannelData![c], count: k) }
        w += k }
      self.offline = false
      all.frameLength = AVAudioFrameCount(self.N)
      var msg = "Saved " + url.lastPathComponent
      do { let f = try AVAudioFile(forWriting: url, settings: fmt.settings); try f.write(from: all) } catch { msg = "Save failed: \(error)" }
      self.p.mode = keepMode; self.readPos = keepPos; self.last = keepLast; self.paused = false
      DispatchQueue.main.async { done(msg) }
    }
  }
  func conv(_ s: Int, _ t: Tap, _ ear: Int, _ F: Int, _ dst: inout [Float]) {
    if t.gain == 0 { for i in 0..<F { dst[i] = 0 }; return }
    let L = T - 1, start = ((readPos - t.delay - L) % N + N) % N
    let f = (eqOn && eqFeed.count == 7 && eqFeed[s].count == N) ? eqFeed[s] : feed[s]
    for i in 0..<(F + L) { seg[i] = f[(start + i) % N] * t.gain }
    hrir.ir.withUnsafeBufferPointer { irp in vDSP_conv(seg, 1, irp.baseAddress! + (t.ir * 2 + ear) * T + T - 1, -1, &dst, 1, vDSP_Length(F), vDSP_Length(T)) }
  }
}

// ── UI
struct Pad: View {
  @Binding var pos: [P3]; @Binding var sel: Int; var link: Bool
  var room: (W: Float, D: Float, back: Float, left: Float) = (5, 6, 3, 2.5)
  let span: CGFloat = 6
  func color(_ i: Int) -> Color { [Color.blue, .red, .green, .cyan, .orange, .purple, .pink][i] }
  var body: some View {
    GeometryReader { g in
      let s = min(g.size.width, g.size.height), c = CGPoint(x: g.size.width / 2, y: g.size.height / 2), k = s / 2 / span
      ZStack {
        Rectangle().fill(Color.black.opacity(0.001))
        // the ROOM: walls at x = −left … W−left, z = −back … D−back (your head at 0)
        let rx0 = c.x + CGFloat(-room.left) * k, rx1 = c.x + CGFloat(room.W - room.left) * k
        let rz0 = c.y - CGFloat(room.D - room.back) * k, rz1 = c.y + CGFloat(room.back) * k
        Rectangle().fill(Color.orange.opacity(0.06)).frame(width: g.size.width, height: g.size.height).position(x: g.size.width / 2, y: g.size.height / 2)
        Rectangle().fill(Color(NSColor.windowBackgroundColor)).frame(width: rx1 - rx0, height: rz1 - rz0).position(x: (rx0 + rx1) / 2, y: (rz0 + rz1) / 2)
        Rectangle().stroke(Color.orange.opacity(0.8), lineWidth: 2).frame(width: rx1 - rx0, height: rz1 - rz0).position(x: (rx0 + rx1) / 2, y: (rz0 + rz1) / 2)
        Text("FRONT WALL").font(.caption2).foregroundColor(.orange).position(x: (rx0 + rx1) / 2, y: rz0 + 9)
        ForEach([1, 2, 3, 4, 5, 6], id: \.self) { r in Circle().stroke(Color.gray.opacity(0.3)).frame(width: CGFloat(r) * 2 * k, height: CGFloat(r) * 2 * k).position(c) }
        Text("FRONT").font(.caption2).foregroundColor(.gray).position(x: c.x, y: c.y - s / 2 + 8)
        Text("BACK").font(.caption2).foregroundColor(.gray).position(x: c.x, y: c.y + s / 2 - 8)
        Circle().fill(Color.gray.opacity(0.5)).frame(width: 28, height: 28).position(c)
        Path { p in p.move(to: CGPoint(x: c.x - 5, y: c.y - 14)); p.addLine(to: CGPoint(x: c.x, y: c.y - 22)); p.addLine(to: CGPoint(x: c.x + 5, y: c.y - 14)) }.fill(Color.gray)
        ForEach(0..<7, id: \.self) { i in
          let d = 24 + CGFloat(max(-1, min(2.5, pos[i].y))) * 7
          Circle().fill(color(i).opacity(0.85)).frame(width: d, height: d)
            .overlay(Circle().stroke(Color.white, lineWidth: sel == i ? 3 : 0))
            .overlay(Text(SPK[i]).font(.caption2.bold()).foregroundColor(.white))
            .position(x: c.x + CGFloat(pos[i].x) * k, y: c.y - CGFloat(pos[i].z) * k)
            .gesture(DragGesture(minimumDistance: 0, coordinateSpace: .named("pad")).onChanged { v in
              sel = i
              let x = Float((v.location.x - c.x) / k), z = Float((c.y - v.location.y) / k)
              pos[i].x = max(-6, min(6, x)); pos[i].z = max(-6, min(6, z))
              if link, let j = PAIRS[i] { pos[j].x = -pos[i].x; pos[j].z = pos[i].z }
            })
        }
      }.coordinateSpace(name: "pad")
    }
  }
}

struct ContentView: View {
  @ObservedObject var e = Engine.shared
  @State var pos = DEFAULT
  @State var gainDB = [Float](repeating: 0, count: 7)
  @State var delayMS = [Float](repeating: 0, count: 7)
  @State var sel = 0
  @State var link = true
  @State var mode = 0
  @State var subDB: Float = 0
  @State var subOn = true
  @State var trimO: Float = 0
  @State var trimA: Float = 0
  @State var roomOn = true
  @State var W: Float = 5
  @State var D: Float = 6
  @State var H: Float = 2.6
  @State var reflDB: Float = -6
  @State var aBlend: Float = 0
  @State var aPreset = 1
  @State var note = ""
  @State var playFrac: Double = 0
  @State var scrubbing = false
  let tick = Timer.publish(every: 0.25, on: .main, in: .common).autoconnect()
  @State var seatBack: Float = 3
  @State var seatLeft: Float = 2.5
  @State var earY: Float = 1.2
  @State var aimAuto = [Bool](repeating: true, count: 7)
  @State var aimDown = [Float](repeating: 45, count: 7)
  @State var pattern = 0
  @State var tailOn = true
  @State var tailDB: Float = 0
  @State var rt60: Float = 0.35
  @State var absDB: [Float] = [0, 0, 0, 0, 0]
  @State var autoRT = false
  @State var xover: Float = 160
  @State var calibrated = true
  @State var speakerEQ = false
  @State var toneCal = true
  func push() {
    let p = e.p
    p.pos = pos; p.gain = gainDB.map { powf(10, $0 / 20) }; p.delay = delayMS.map { Int($0 * 48) }
    p.subGain = subOn ? powf(10, subDB / 20) : 0; p.mode = Mode(rawValue: mode)!
    p.roomOn = roomOn; p.W = W; p.D = D; p.H = H; p.seatBack = seatBack; p.seatLeft = seatLeft; p.earY = earY; p.aimAuto = aimAuto; p.aimDown = aimDown; p.pattern = pattern; p.tailOn = tailOn; p.tailDB = tailDB; p.rt60 = rt60; p.absDB = absDB; p.autoRT = autoRT; p.calibrated = calibrated; e.eqOn = speakerEQ; e.toneOn = toneCal; p.refl = powf(10, reflDB / 20); p.gOurs = powf(10, trimO / 20)
    e.gApple = powf(10, trimA / 20); e.appleBlend = aBlend; p.version += 1; e.apply(); e.refreshEQ()
  }
  func row(_ t: String, _ v: Binding<Float>, _ r: ClosedRange<Float>, _ f: String) -> some View {
    HStack { Text(t).frame(width: 92, alignment: .leading); Slider(value: v, in: r); Text(String(format: f, v.wrappedValue)).font(.caption.monospacedDigit()).frame(width: 64, alignment: .trailing) }
  }
  func desc(_ q: P3) -> String {
    let r = sqrt(q.x * q.x + q.y * q.y + q.z * q.z), az = atan2(q.x, q.z) * 180 / .pi, el = asin(q.y / max(r, 1e-6)) * 180 / .pi
    return String(format: "az %+4.0f°   el %+3.0f°   %.1f m", az, el, r)
  }
  func settingsText() -> String {
    var t = "Steer settings — \(e.title)\n"
    for i in 0..<7 { let q = pos[i]; let r = sqrt(q.x * q.x + q.y * q.y + q.z * q.z); let az = atan2(q.x, q.z) * 180 / .pi; let el = asin(q.y / max(r, 1e-6)) * 180 / .pi
      t += String(format: "%@  x %+.2f  y %+.2f  z %+.2f   az %+.0f° el %+.0f° %.2f m   level %+.1f dB   delay %.1f ms\n", SPK[i], q.x, q.y, q.z, az, el, r, gainDB[i], delayMS[i]) }
    t += (0..<7).map { "\(SPK[$0]) aim " + (aimAuto[$0] ? "at me" : String(format: "%.0f° down", aimDown[$0])) }.joined(separator: " · ") + " · dispersion \(["BMR wide", "omni", "cone"][pattern])\n"
    t += String(format: "room tail %@ %+.1f dB, RT60 %.2f s\n", tailOn ? "on" : "off", tailDB, rt60)
    t += String(format: "crossover %.0f Hz · levels %@ · speaker EQ %@ · tone calibration %@\n", xover, calibrated ? "calibrated" : "by distance", speakerEQ ? "on" : "off", toneCal ? "on" : "off")
    t += "surfaces " + absDB.map { String(format: "%.1f", $0) }.joined(separator: " ") + (autoRT ? " decay from surfaces" : " decay manual") + "\n"
    t += String(format: "seat %.2f m from back wall, %.2f m from left wall, ear %.2f m\n", seatBack, seatLeft, earY)
    t += String(format: "sub %@ %+.1f dB · reflections %@ %.1f dB · room %.1f × %.1f × %.1f m · level ours %+.1f dB · Apple %+.1f dB blend %.2f preset %d",
                subOn ? "on" : "off", subDB, roomOn ? "on" : "off", reflDB, W, D, H, trimO, trimA, aBlend, aPreset)
    return t
  }
  func tstr(_ t: Double) -> String { String(format: "%d:%02d", Int(t) / 60, Int(t) % 60) }
  func pasteSettings(_ t: String) {
    func nums(_ line: Substring) -> [Float] {
      var out: [Float] = []; var cur = ""
      for ch in line { if ch.isNumber || ch == "." || ch == "-" || ch == "+" { cur.append(ch) } else { if let v = Float(cur) { out.append(v) }; cur = "" } }
      if let v = Float(cur) { out.append(v) }; return out }
    var got = 0
    for line in t.split(separator: "\n") {
      let w = line.split(separator: " ").first.map(String.init) ?? ""
      if let i = SPK.firstIndex(of: w), line.contains(" x ") {
        let n = nums(line.dropFirst(w.count)); if n.count >= 8 { pos[i] = P3(x: n[0], y: n[1], z: n[2]); gainDB[i] = n[6]; delayMS[i] = n[7]; got += 1 } }
      else if line.contains(" aim ") {
        for (i, part) in line.components(separatedBy: " · ").enumerated() where i < 7 {
          if part.contains("at me") { aimAuto[i] = true } else if let v = nums(Substring(part)).first { aimAuto[i] = false; aimDown[i] = v } }
        if line.contains("BMR") { pattern = 0 } else if line.contains("omni") { pattern = 1 } else if line.contains("cone") { pattern = 2 } }
      else if line.hasPrefix("room tail") { let n = nums(line); tailOn = line.contains(" on "); if n.count >= 2 { tailDB = n[0]; rt60 = n[n.count - 1] } }
      else if line.hasPrefix("crossover") { if let v = nums(line).first { xover = v; e.manage(on: subOn, fc: Double(v)) }; calibrated = !line.contains("by distance"); if line.contains("speaker EQ") { speakerEQ = line.contains("speaker EQ on") }; if line.contains("tone calibration") { toneCal = line.contains("tone calibration on") } }
      else if line.hasPrefix("surfaces") { let n = nums(line); if n.count >= 5 { absDB = Array(n.prefix(5)) }; autoRT = line.contains("from surfaces") }
      else if line.hasPrefix("seat") { let n = nums(line); if n.count >= 3 { seatBack = n[0]; seatLeft = n[1]; earY = n[2] } }
      else if line.hasPrefix("sub") { let n = nums(line); subOn = line.hasPrefix("sub on")
        if n.count >= 9 { subDB = n[0]; reflDB = n[1]; W = n[2]; D = n[3]; H = n[4]; trimO = n[5]; trimA = n[6]; aBlend = n[7]; aPreset = Int(n[8]) }
        roomOn = line.contains("reflections on") }
    }
    note = got == 7 ? "Settings pasted" : "Pasted \(got) of 7 speakers — is that a Copy settings text?"
  }
  func open() {
    let o = NSOpenPanel(); o.allowedContentTypes = [.audio]; o.allowsMultipleSelection = false
    if o.runModal() == .OK, let u = o.url { e.load(u) }
  }
  var body: some View {
    let sb = Binding(get: { pos[sel].y }, set: { v in pos[sel].y = v; if link, let j = PAIRS[sel] { pos[j].y = v } })
    let db = Binding<Float>(get: { let q = pos[sel]; return sqrt(q.x * q.x + q.y * q.y + q.z * q.z) }, set: { v in
      let q = pos[sel]; let r = max(1e-4, sqrt(q.x * q.x + q.y * q.y + q.z * q.z)), k = v / r
      pos[sel] = P3(x: q.x * k, y: q.y * k, z: q.z * k)
      if link, let j = PAIRS[sel] { pos[j] = P3(x: -pos[sel].x, y: pos[sel].y, z: pos[sel].z) } })
    VStack(alignment: .leading, spacing: 10) {
      HStack {
        Picker("", selection: $mode) { Text("Ours").tag(0); Text("Apple").tag(1); Text("Original stereo").tag(2) }.pickerStyle(.segmented).frame(width: 330)
        Button("Open…") { open() }
        Text(e.title).bold().lineLimit(1); Text(e.status).foregroundColor(.gray).lineLimit(1)
      }
      HStack(alignment: .top, spacing: 16) {
        VStack(alignment: .leading, spacing: 8) {
          Pad(pos: $pos, sel: $sel, link: link, room: (W, D, seatBack, seatLeft)).frame(minWidth: 460, minHeight: 460)
          HStack { Toggle("Mirror pairs", isOn: $link); Button("Reset layout") { pos = DEFAULT; gainDB = .init(repeating: 0, count: 7); delayMS = .init(repeating: 0, count: 7) }
            Button("Load 00:41 settings") {   // read off Stuart's screenshot 12-24 00:41 (Bon Jovi): the heights left at default
              pos = [P3(x: -1.22, y: 0, z: 0.95), P3(x: 1.22, y: 0, z: 0.95), P3(x: 0, y: 0, z: 1.48), P3(x: -1.29, y: 0, z: -0.74), P3(x: 1.29, y: 0, z: -0.74), DEFAULT[5], DEFAULT[6]]
              gainDB = .init(repeating: 0, count: 7); delayMS = .init(repeating: 0, count: 7)
              subOn = true; subDB = 12; roomOn = true; reflDB = 0; W = 5; D = 5; H = 2.6; mode = 0; note = "00:41 settings loaded" }
            Button("Copy settings") { NSPasteboard.general.clearContents(); NSPasteboard.general.setString(settingsText(), forType: .string); note = "Settings copied" }
            Button("Save render") {
              let dir = FileManager.default.homeDirectoryForCurrentUser.appendingPathComponent("Desktop/Spatial A-B")
              let fmt = DateFormatter(); fmt.dateFormat = "HHmmss"
              let base = "\(e.title) - Steer \(fmt.string(from: Date()))"
              try? settingsText().write(to: dir.appendingPathComponent(base + ".txt"), atomically: true, encoding: .utf8)
              note = "Rendering…"; e.renderFile(to: dir.appendingPathComponent(base + ".wav")) { m in note = m } } }
          Text(note).font(.caption).foregroundColor(.green)
          HStack {
            Text(tstr(playFrac * Double(e.N) / 48000)).font(.caption.monospacedDigit()).frame(width: 44, alignment: .trailing)
            Slider(value: $playFrac, in: 0...1) { ed in scrubbing = ed; if !ed { e.seek(playFrac) } }
            Text(tstr(Double(e.N) / 48000)).font(.caption.monospacedDigit()).frame(width: 44, alignment: .leading) }
            .onReceive(tick) { _ in if !scrubbing && e.N > 0 { playFrac = Double(e.readPos % e.N) / Double(e.N) } }
          Text("Drop an audio file on the window, or Open…").font(.caption2).foregroundColor(.gray)
        }
        VStack(alignment: .leading, spacing: 8) {
          Text("SPEAKER  \(SPK[sel])").font(.headline)
          Picker("", selection: $sel) { ForEach(0..<7, id: \.self) { Text(SPK[$0]).tag($0) } }.pickerStyle(.segmented)
          Text(desc(pos[sel])).font(.system(.body, design: .monospaced))
          row("Height", sb, -1.5...2.5, "%+.1f m")
          row("Distance", db, 0.3...6, "%.2f m")
          row("Level", $gainDB[sel], -30...10, "%+.0f dB")
          row("Extra delay", $delayMS[sel], 0...50, "%.1f ms")
          HStack { Toggle("Aim at me", isOn: $aimAuto[sel]); Slider(value: $aimDown[sel], in: 0...90).disabled(aimAuto[sel]); Text(aimAuto[sel] ? "—" : String(format: "%.0f° down", aimDown[sel])).font(.caption.monospacedDigit()).frame(width: 64, alignment: .trailing) }
          Picker("Speakers", selection: $pattern) { Text("BMR wide").tag(0); Text("Omni").tag(1); Text("Cone").tag(2) }.pickerStyle(.segmented)
          HStack { Toggle("Sub", isOn: $subOn); Slider(value: $subDB, in: -12...12); Text(String(format: "%+.0f dB", subDB)).font(.caption.monospacedDigit()).frame(width: 64, alignment: .trailing) }
          Toggle("Calibrated levels (like an AV receiver's setup)", isOn: $calibrated)
          Toggle("Tone calibration (YPAO flat: the render's measured mid dip + 10 kHz notch put back)", isOn: $toneCal)
          Toggle("Speaker EQ (virtual YPAO: every speaker's tone matched to straight ahead)", isOn: $speakerEQ)
          if speakerEQ && e.eqCurve[sel].count == 8 {
            Text("EQ " + SPK[sel] + ":  " + zip(["100", "200", "400", "800", "1.6k", "3k", "6k", "12k"], e.eqCurve[sel]).map { "\($0) \(String(format: "%+.1f", $1))" }.joined(separator: "  "))
              .font(.caption2.monospacedDigit()).foregroundColor(.gray) }
          HStack { Text("Crossover").frame(width: 92, alignment: .leading); Slider(value: $xover, in: 40...200, step: 10) { ed in if !ed { e.manage(on: subOn, fc: Double(xover)) } }
                   Text(String(format: "%.0f Hz", xover)).font(.caption.monospacedDigit()).frame(width: 64, alignment: .trailing) }
          Divider()
          Text("OUR ROOM (first reflections)").font(.caption.bold())
          Toggle("Reflections on", isOn: $roomOn)
          row("Width", $W, 2...20, "%.1f m"); row("Depth", $D, 2...20, "%.1f m"); row("Height", $H, 2...10, "%.1f m")
          row("Seat ← back", $seatBack, 0.2...10, "%.1f m"); row("Seat ← left", $seatLeft, 0.2...10, "%.1f m"); row("Ear height", $earY, 0.5...1.8, "%.1f m")
          row("Reflections", $reflDB, -30...0, "%.0f dB")
          HStack { Toggle("Room tail", isOn: $tailOn); Slider(value: $tailDB, in: -20...10); Text(String(format: "%+.0f dB", tailDB)).font(.caption.monospacedDigit()).frame(width: 64, alignment: .trailing) }
          HStack { Toggle("Decay from surfaces", isOn: $autoRT)
                   if autoRT { Text(String(format: "RT60 %.2f s", e.p.sabine())).font(.caption.monospacedDigit()).foregroundColor(.gray) } }
          if !autoRT { row("Decay (RT60)", $rt60, 0.1...1.5, "%.2f s") }
          Text("SURFACES (reflection loss)").font(.caption2.bold()).foregroundColor(.gray)
          row("Side walls", $absDB[0], -20...0, "%.0f dB"); row("Front wall", $absDB[1], -20...0, "%.0f dB"); row("Back wall", $absDB[2], -20...0, "%.0f dB")
          row("Floor", $absDB[3], -20...0, "%.0f dB"); row("Ceiling", $absDB[4], -20...0, "%.0f dB")
          HStack {
            Button("Furnished") { absDB = [-3, -1, -10, -6, -1]; autoRT = true; reflDB = 0; note = "Furnished: TV wall hard, sofa on the back wall, carpet" }
            Button("Generic room") {   // a textbook living room (ITU 5.1 + Dolby top-middle), seat a third of the way in; Stuart's 01:50 room levels kept
              W = 6; D = 5; H = 2.5; seatBack = 1.5; seatLeft = 3; earY = 1.1; roomOn = true; reflDB = -25; tailOn = true; tailDB = -15; autoRT = true
              absDB = [-3, -1, -10, -6, -1]; subOn = true; subDB = 4.7; pattern = 0; mode = 0; link = true; calibrated = true; xover = 80; e.manage(on: true, fc: 80); toneCal = true
              func sp(_ az: Float, _ el: Float, _ r: Float) -> P3 { let a = az * .pi / 180, b = el * .pi / 180
                return P3(x: r * cos(b) * sin(a), y: r * sin(b), z: r * cos(b) * cos(a)) }
              pos = [sp(-30, 0, 3), sp(30, 0, 3), sp(0, 0, 3),            // fronts + centre: ±30°, 3 m, ear level
                     sp(-110, 17, 2), sp(110, 17, 2),                      // surrounds: ±110°, 2 m, 0.6 m above the ears
                     sp(-45, 42, 2), sp(45, 42, 2)]                        // heights: top-middle-ish, ±45° el 42°, at the ceiling
              gainDB = [1.2, 1.2, 0, -0.2, -0.2, 2, 2]; delayMS = .init(repeating: 0, count: 7)
              aimAuto = [true, true, true, true, true, false, false]; aimDown = .init(repeating: 45, count: 7)
              note = "Generic room: seat 1.5 m from the back wall, ITU layout, your levels" }
            Button("My receiver") {   // Stuart's Yamaha setup 12-24 (IMG_1827-9), averaged L/R to make it symmetrical:
              // distances FL 4.2 FR 4.6 C 3.5 SL 1.8 SR 1.3 PL 2.4 PR 3.0 · trims FL 0 FR +1 C −1 SL −1.5 SR −2 PL 0 PR +2 sub −4 · all Small, 160 Hz, Overhead
              W = 6; D = 5; H = 2.5; seatBack = 0.7; seatLeft = 3; earY = 1.0; roomOn = true; reflDB = 0; tailOn = true; tailDB = -10; autoRT = true
              absDB = [-3, -1, -10, -6, -1]; subOn = true; subDB = -4; pattern = 0; mode = 0; link = true; calibrated = true; xover = 160; e.manage(on: true, fc: 160)
              let a = Float(34) * .pi / 180
              pos = [P3(x: -4.4 * sin(a), y: 0, z: 4.4 * cos(a)), P3(x: 4.4 * sin(a), y: 0, z: 4.4 * cos(a)), P3(x: 0, y: 0, z: 3.5),   // fronts 4.4 m ±34°, centre 3.5 m
                     P3(x: -0.95, y: 1.0, z: -0.68), P3(x: 0.95, y: 1.0, z: -0.68),                                                       // surrounds 1.55 m, +1 m, rear wall
                     P3(x: -2.0, y: 1.45, z: 1.1), P3(x: 2.0, y: 1.45, z: 1.1)]                                                            // presence 2.7 m, overhead
              gainDB = [0.5, 0.5, -1, -1.75, -1.75, 1, 1]; delayMS = .init(repeating: 0, count: 7)
              aimAuto = [true, true, true, true, true, false, false]; aimDown = .init(repeating: 45, count: 7)
              note = "Your receiver's distances + trims loaded (L/R averaged)" }
            Button("My room") {   // Stuart 12-24 01:20, made symmetrical: 6 × 5 × 2.5 m, ears 1.0 m (heights 1.5 m above = ceiling)
              W = 6; D = 5; H = 2.5; seatBack = 0.7; seatLeft = 3; earY = 1.0; roomOn = true; reflDB = 0; tailOn = true; tailDB = 0; autoRT = true
              absDB = [-3, -1, -10, -6, -1]; subOn = true; subDB = 0; pattern = 0; mode = 0; link = true; calibrated = true; xover = 160; e.manage(on: true, fc: 160)
              let fz = 4.5 * cos(Float(25) * .pi / 180), fx = 4.5 * sin(Float(25) * .pi / 180)      // fronts ±25° (50° between them), 4.5 m, ear level
              pos = [P3(x: -fx, y: 0, z: fz), P3(x: fx, y: 0, z: fz), P3(x: 0, y: 0, z: 4.0),       // centre on the chimney, 4 m
                     P3(x: -0.4, y: 1.0, z: -0.68), P3(x: 0.4, y: 1.0, z: -0.68),                   // surrounds on the rear wall, acute, +1 m
                     P3(x: -1.6, y: 1.45, z: 1.3), P3(x: 1.6, y: 1.45, z: 1.3)]                     // heights at the ceiling, 2.5 m, ahead of you
              gainDB = .init(repeating: 0, count: 7); delayMS = .init(repeating: 0, count: 7)
              aimAuto = [true, true, true, true, true, false, false]; aimDown = .init(repeating: 45, count: 7)
              note = "My room loaded — fronts read as ±25° (50° between them)" }
            Button("Load 01:13") {   // read off Stuart's screenshot 12-24 01:13 (GBWW) — Ls/Rs height +1.0 assumed (not on screen)
              W = 6; D = 5; H = 3; seatBack = 0.6; seatLeft = 3; earY = 1.2; roomOn = true; reflDB = -6; tailOn = true; tailDB = 0; rt60 = 0.2; autoRT = false
              subOn = true; subDB = 6; pattern = 0; mode = 0
              pos = [P3(x: -2.77, y: 0, z: 4.18), P3(x: 2.77, y: 0, z: 4.18), P3(x: 0, y: 0, z: 4.23), P3(x: -1.59, y: 1.0, z: -0.31), P3(x: 1.59, y: 1.0, z: -0.31),
                     P3(x: -2.75, y: 1.8, z: 1.46), P3(x: 2.75, y: 1.8, z: 1.46)]
              gainDB = .init(repeating: 0, count: 7); delayMS = .init(repeating: 0, count: 7)
              aimAuto = [true, true, true, true, true, false, false]; aimDown = .init(repeating: 45, count: 7); absDB = [0, 0, 0, 0, 0]
              note = "01:13 loaded (Ls/Rs height +1.0 assumed)" } }
          HStack { Button("Centre me") { seatLeft = W / 2 }
                   Button("Paste settings") { if let t = NSPasteboard.general.string(forType: .string) { pasteSettings(t) } } }
          Button("Load front room") {   // Stuart 12-24: 4 m seat→TV, 5 m wide; ceiling 2.4 + ear 1.0 + 0.5 m behind the seat are GUESSES
            W = 5; D = 4.5; H = 2.4; seatBack = 0.5; seatLeft = 2.5; earY = 1.0; roomOn = true; reflDB = 0
            pos[3] = P3(x: -1.0, y: 0, z: -0.45); pos[4] = P3(x: 1.0, y: 0, z: -0.45)
            for i in 0..<7 where pos[i].y > 1.35 { pos[i].y = 1.35 }
            note = "Front room loaded (ceiling 2.4 m and ear 1.0 m are guesses)" }
          let out = e.outside()
          if !out.isEmpty { Text("⚠︎ Outside the room: " + out.joined(separator: ", ") + " — their reflections are not real").font(.caption).foregroundColor(.orange) }
          Text(zip(["wall R", "wall L", "front", "back", "floor", "ceiling"], e.reflectionList(sel)).map { String(format: "%@ +%.1f ms", $0.0, $0.1) }.joined(separator: "   "))
            .font(.caption2.monospaced()).foregroundColor(.gray).fixedSize(horizontal: false, vertical: true)
          Divider()
          Text("APPLE'S ROOM").font(.caption.bold())
          Picker("Preset", selection: $aPreset) { Text("Small").tag(0); Text("Medium").tag(1); Text("Large").tag(2); Text("Hall").tag(3); Text("Plate").tag(4) }
          row("Reverb blend", $aBlend, 0...1, "%.2f")
          Divider()
          row("Level ours", $trimO, -12...12, "%+.0f dB"); row("Level Apple", $trimA, -12...12, "%+.0f dB")
          Text("Extra delay and our room apply to Ours only.").font(.caption2).foregroundColor(.gray)
        }.frame(width: 360)
      }
    }
    .padding(16)
    .onAppear { push()
      let env = ProcessInfo.processInfo.environment
      if let sp = env["STEER_SETTINGS"], let bk = env["STEER_BAKE"], let st = try? String(contentsOfFile: sp, encoding: .utf8) {
        pasteSettings(st)
        DispatchQueue.main.asyncAfter(deadline: .now() + 1.5) { e.bake(to: bk); exit(0) }
      }
      if let sp = env["STEER_SETTINGS"], let list = env["STEER_IN"], let out = env["STEER_OUT"],
         let st = try? String(contentsOfFile: sp, encoding: .utf8), let li = try? String(contentsOfFile: list, encoding: .utf8) {
        e.eng.mainMixerNode.outputVolume = 0
        pasteSettings(st)
        let files = li.split(separator: "\n").map(String.init).filter { !$0.isEmpty }
        DispatchQueue.global().async {
          Thread.sleep(forTimeInterval: 1.5)
          for f in files {
            var v0 = 0; DispatchQueue.main.sync { v0 = e.managedVersion; e.load(URL(fileURLWithPath: f)) }; print("loading", f, v0); fflush(stdout)
            while true { var v = 0; DispatchQueue.main.sync { v = e.managedVersion }; if v > v0 { break }; Thread.sleep(forTimeInterval: 0.2) }
            while true { var busy = true; DispatchQueue.main.sync { busy = e.eqOn && (e.eqBusy || e.eqFeed.count != 7) }; if !busy { break }; Thread.sleep(forTimeInterval: 0.2) }
            Thread.sleep(forTimeInterval: 0.5)
            let name = URL(fileURLWithPath: f).deletingPathExtension().lastPathComponent
            let sem = DispatchSemaphore(value: 0)
            DispatchQueue.main.sync { e.renderFile(to: URL(fileURLWithPath: out).appendingPathComponent(name + ".wav")) { m in print(m); fflush(stdout); sem.signal() } }
            sem.wait() }
          exit(0) } } }
    .onChange(of: pos) { _ in push() }.onChange(of: gainDB) { _ in push() }.onChange(of: delayMS) { _ in push() }
    .onChange(of: mode) { _ in push() }.onChange(of: subDB) { _ in push() }.onChange(of: subOn) { v in push(); e.manage(on: v, fc: Double(xover)) }
    .onChange(of: trimO) { _ in push() }.onChange(of: trimA) { _ in push() }.onChange(of: roomOn) { _ in push() }
    .onChange(of: W) { _ in push() }.onChange(of: D) { _ in push() }.onChange(of: H) { _ in push() }.onChange(of: reflDB) { _ in push() }.onChange(of: aimAuto) { _ in push() }.onChange(of: aimDown) { _ in push() }.onChange(of: pattern) { _ in push() }.onChange(of: tailOn) { _ in push() }.onChange(of: tailDB) { _ in push() }.onChange(of: rt60) { _ in push() }.onChange(of: absDB) { _ in push() }.onChange(of: autoRT) { _ in push() }.onChange(of: calibrated) { _ in push() }.onChange(of: speakerEQ) { _ in push() }.onChange(of: toneCal) { _ in push() }.onChange(of: earY) { _ in push() }.onChange(of: seatLeft) { _ in push() }.onChange(of: seatBack) { _ in push() }
    .onChange(of: aBlend) { _ in push() }.onChange(of: aPreset) { v in e.applePreset(v) }
    .onDrop(of: [.fileURL], isTargeted: nil) { items in
      _ = items.first?.loadObject(ofClass: URL.self) { u, _ in if let u { e.load(u) } }; return true
    }
  }
}

@main struct SteerApp: App {
  init() { NSApplication.shared.setActivationPolicy(.regular); NSApplication.shared.activate(ignoringOtherApps: true) }
  var body: some Scene { WindowGroup("Steer") { ContentView() } }
}
