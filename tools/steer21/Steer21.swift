/* ★★★ 12-27 STEER 2.1 (Stuart: "build a separate simpler steer 2.1") — the goal in his words: "oomph and presence … a subwoofer
 * style sound … really brightens up the treble … without crushing the mids", "it gives it the out of headphone feel".
 * NO upmix, heights, scramble, 160 Hz fill or YPAO. One 2 × 2 filter (ear = same side ii, other side ci), designed in frequency:
 *   below the crossover: the original bass straight to its own ear, lifted (no speaker, no room: tight, its width kept);
 *   above it: two virtual speakers (measured head) + a few quiet reflections with their low mids removed;
 *   then a broad correction so the MIDDLE of the mix (voices) keeps the original's tone, and a treble shelf.
 * Level-matched to the original (K-weighted, from the song's own spectrum), so A/B is fair. */
import SwiftUI
import AVFoundation
import Accelerate
import UniformTypeIdentifiers

let SR = 48000.0, NF = 4096, D0 = 1024, B = 512, KF = 8192

struct Cfg: Equatable {
  var angle = 45.0, sub = 4.0, xover = 110.0, room = -12.0, roomCut = 500.0, bright = 2.0, mids = 100.0, head = "KEMAR"
  static let ROOM_OFF = -30.0
  var text: String { String(format: "Steer 2.1 settings\nspeakers %.0f deg\nsub %+.1f dB\ncrossover %.0f Hz\nroom %@\nroom kept out below %.0f Hz\ntreble %+.1f dB\nmids true %.0f %%\nhead %@\n", angle, sub, xover, room <= Self.ROOM_OFF ? "off" : String(format: "%.1f dB", room), roomCut, bright, mids, head) }
  init() {}
  init(text t: String) {
    for l in t.split(separator: "\n").map(String.init) {
      let n = l.split(separator: " ").compactMap { Double($0) }.first
      if l.hasPrefix("speakers"), let n { angle = min(70, max(15, n)) }
      if l.hasPrefix("sub"), let n { sub = min(12, max(-6, n)) }
      if l.hasPrefix("crossover"), let n { xover = min(160, max(40, n)) }
      if l.hasPrefix("room kept"), let n { roomCut = min(1500, max(100, n)) } else if l.hasPrefix("room") { room = l.contains("off") ? Self.ROOM_OFF : min(0, max(-30, n ?? room)) }
      if l.hasPrefix("treble"), let n { bright = min(10, max(-6, n)) }
      if l.hasPrefix("mids"), let n { mids = min(100, max(0, n)) }
      if l.hasPrefix("head") { head = l.contains("KU100") ? "KU100" : "KEMAR" } } }
}

final class Head {
  let n: Int, T: Int; var dirs: [Float] = [], ir: [Float] = []
  init(_ url: URL) {
    let d = try! Data(contentsOf: url), h = d.withUnsafeBytes { Array($0.bindMemory(to: Int32.self).prefix(2)) }
    n = Int(h[0]); T = Int(h[1]); let f: [Float] = d.withUnsafeBytes { Array($0.bindMemory(to: Float.self)) }
    ir = Array(f[(2 + n * 2)...])
    for i in 0..<n { let a = f[2 + i * 2] * .pi / 180, e = f[3 + i * 2] * .pi / 180; dirs += [sin(a) * cos(e), sin(e), cos(a) * cos(e)] } }
  func nearest(_ x: Double, _ y: Double, _ z: Double) -> Int {
    let r = Float(1 / max(1e-9, (x * x + y * y + z * z).squareRoot())), a = Float(x) * r, b = Float(y) * r, c = Float(z) * r
    var best = 0, bd: Float = -2; for i in 0..<n { let d = dirs[i * 3] * a + dirs[i * 3 + 1] * b + dirs[i * 3 + 2] * c; if d > bd { bd = d; best = i } }; return best }
  static var cache: [String: Head] = [:]; static let lk = NSLock()
  static func get(_ name: String) -> Head { lk.lock(); defer { lk.unlock() }
    if let h = cache[name] { return h }
    let h = Head(Bundle.main.resourceURL!.appendingPathComponent(name == "KU100" ? "hrir.bin" : "hrir-kemar.bin")); cache[name] = h; return h }
}

/** complex FFT of KF points, doubles */
final class FFT { let s = vDSP_create_fftsetupD(13, FFTRadix(kFFTRadix2))!
  func run(_ re: inout [Double], _ im: inout [Double], inverse: Bool = false) {
    re.withUnsafeMutableBufferPointer { r in im.withUnsafeMutableBufferPointer { i in
      var z = DSPDoubleSplitComplex(realp: r.baseAddress!, imagp: i.baseAddress!)
      vDSP_fft_zipD(s, &z, 1, 13, FFTDirection(inverse ? kFFTDirection_Inverse : kFFTDirection_Forward)) } } } }

struct Design { var ii: [Float], ci: [Float], iiR: [Double], iiI: [Double], ciR: [Double], ciI: [Double] }

func design(_ c: Cfg) -> Design {
  let h = Head.get(c.head), T = h.T, fft = FFT()
  let a = c.angle * .pi / 180, d = 2.4, W = 4.5, DP = 5.5, H = 2.5, back = 2.0, ear = 1.15
  // same-side and other-side responses, the head's two halves averaged so the image cannot lean
  func pair(_ x: Double, _ y: Double, _ z: Double) -> ([Double], [Double]) {   // x < 0: a source on the left (its own ear = left)
    let l = h.nearest(x, y, z), r = h.nearest(-x, y, z)
    return ((0..<T).map { 0.5 * Double(h.ir[(l * 2) * T + $0] + h.ir[(r * 2 + 1) * T + $0]) }, (0..<T).map { 0.5 * Double(h.ir[(l * 2 + 1) * T + $0] + h.ir[(r * 2) * T + $0]) }) }
  let sx = -d * sin(a), sz = d * cos(a), dir = pair(sx, 0, sz)
  let pk = (0..<T).max { abs(dir.0[$0]) < abs(dir.0[$1]) }!
  var A = [Double](repeating: 0, count: KF), Ai = A, C = A, Ci = A, R = A, Ri = A, Q = A, Qi = A
  for t in 0..<T { let p = D0 - pk + t; A[p] += dir.0[t]; C[p] += dir.1[t] }
  if c.room > Cfg.ROOM_OFF {
    for nx in -2...2 { for ny in -1...1 { for nz in -2...2 { let o = abs(nx) + abs(ny) + abs(nz); if o == 0 || o > 3 { continue }
      func im(_ v: Double, _ n: Int, _ hi: Double, _ lo: Double) -> Double { var q = v, k = n   // reflect n times, first in the wall on n's side
        var up = n > 0; while k != 0 { q = 2 * (up ? hi : lo) - q; up.toggle(); k += k > 0 ? -1 : 1 }; return q }
      let x = im(sx, nx, W / 2, -W / 2), y = im(0, ny, H - ear, -ear), z = im(sz, nz, DP - back, -back)
      let r = (x * x + y * y + z * z).squareRoot(), dl = Int(((r - d) / 343 * SR).rounded()); if dl < 48 || dl > 2300 { continue }
      let g = d / r * pow(0.7, Double(abs(nx) + abs(nz))) * pow(0.45, Double(abs(ny))), q = pair(x, y, z)
      for t in 0..<T { let p = D0 - pk + dl + t; R[p] += g * q.0[t]; Q[p] += g * q.1[t] } } } } }
  fft.run(&A, &Ai); fft.run(&C, &Ci); fft.run(&R, &Ri); fft.run(&Q, &Qi)
  let f = (0..<KF).map { k in max(0.5, Double(min(k, KF - k)) * SR / Double(KF)) }
  // the room: low mids out, the extreme top softened, then set to `room` dB under the speakers' direct sound (total energy)
  var eD = 0.0, eR = 0.0
  for k in 0..<KF { let g = 1 / (1 + pow(c.roomCut / f[k], 4)) / (1 + pow(f[k] / 9000, 2)); R[k] *= g; Ri[k] *= g; Q[k] *= g; Qi[k] *= g
    eD += A[k] * A[k] + Ai[k] * Ai[k] + C[k] * C[k] + Ci[k] * Ci[k]; eR += R[k] * R[k] + Ri[k] * Ri[k] + Q[k] * Q[k] + Qi[k] * Qi[k] }
  let rg = eR > 0 ? (eD / eR).squareRoot() * pow(10, c.room / 20) : 0
  for k in 0..<KF { A[k] += rg * R[k]; Ai[k] += rg * Ri[k]; C[k] += rg * Q[k]; Ci[k] += rg * Qi[k] }
  // the tone at the ear for the middle (M, L = R) and the sides (S): the middle alone below 400 Hz (the sides cancel there: counting
  // them would lift the low mids = mud), 65/35 above 2 kHz. Third-octave smoothed.
  var P = [Double](repeating: 0, count: KF / 2 + 2)
  for k in 0...KF / 2 { let m = pow(A[k] + C[k], 2) + pow(Ai[k] + Ci[k], 2), s = pow(A[k] - C[k], 2) + pow(Ai[k] - Ci[k], 2)
    let w = 1 - 0.35 * min(1, max(0, log2(f[k] / 400) / log2(5.0))); P[k + 1] = P[k] + w * m + (1 - w) * s }
  var ii = A, iiI = Ai, ci = C, ciI = Ci
  for k in 0..<KF { let q = min(k, KF - k), lo = max(0, Int(Double(q) * 0.891)), hi = min(KF / 2, max(lo, Int((Double(q) * 1.122).rounded(.up))))
    let e = 10 * log10(max(1e-9, (P[hi + 1] - P[lo]) / Double(hi - lo + 1)))
    let G = pow(10, (min(14, max(-14, -e)) * c.mids / 100 + c.bright / (1 + pow(7000 / f[k], 4))) / 20)
    let lp = 1 / (1 + pow(f[k] / c.xover, 4)), hp = (1 - lp) * G, sb = lp * pow(10, c.sub / 20), ph = -2 * Double.pi * Double(k) * Double(D0) / Double(KF)
    ii[k] = A[k] * hp + sb * cos(ph); iiI[k] = Ai[k] * hp + sb * sin(ph); ci[k] = C[k] * hp; ciI[k] = Ci[k] * hp }
  func time(_ r: [Double], _ i: [Double]) -> [Float] { var a = r, b = i; fft.run(&a, &b, inverse: true)
    return (0..<NF).map { t in let w = t < 128 ? 0.5 - 0.5 * cos(.pi * Double(t) / 128) : t > NF - 256 ? 0.5 - 0.5 * cos(.pi * Double(NF - t) / 256) : 1; return Float(a[t] / Double(KF) * w) } }
  return Design(ii: time(ii, iiI), ci: time(ci, ciI), iiR: ii, iiI: iiI, ciR: ci, ciI: ciI)
}

/** the filter's partitioned spectra: [ii, ci][8 partitions][B] */
final class Spectra { static let P = NF / B, N = 2 * B
  let r: UnsafeMutablePointer<Float>, i: UnsafeMutablePointer<Float>
  init(_ d: Design, _ s: FFTSetup) { let P = Self.P, N = Self.N
    r = .allocate(capacity: 2 * P * B); i = .allocate(capacity: 2 * P * B); var t = [Float](repeating: 0, count: N)
    for (c, x) in [d.ii, d.ci].enumerated() { for p in 0..<P { for k in 0..<N { t[k] = k < B ? x[p * B + k] / Float(4 * N) : 0 }
      var z = DSPSplitComplex(realp: r + (c * P + p) * B, imagp: i + (c * P + p) * B)
      t.withUnsafeBytes { vDSP_ctoz($0.bindMemory(to: DSPComplex.self).baseAddress!, 2, &z, 1, vDSP_Length(B)) }
      vDSP_fft_zrip(s, &z, 1, 10, FFTDirection(kFFTDirection_Forward)) } } }
  deinit { r.deallocate(); i.deallocate() } }

/** song → blocks: 2.1 or the original (same delay), a filter change or an A/B crossfaded over one block, a one-block look-ahead limiter */
final class Renderer { static let P = Spectra.P, N = Spectra.N
  let fs = vDSP_create_fftsetup(10, FFTRadix(kFFTRadix2))!
  private let xr = UnsafeMutablePointer<Float>.allocate(capacity: 2 * P * B), xi = UnsafeMutablePointer<Float>.allocate(capacity: 2 * P * B)
  private let ar = UnsafeMutablePointer<Float>.allocate(capacity: B), ai = UnsafeMutablePointer<Float>.allocate(capacity: B), t = UnsafeMutablePointer<Float>.allocate(capacity: N)
  private let w = UnsafeMutablePointer<Float>.allocate(capacity: 4 * B), nxt = UnsafeMutablePointer<Float>.allocate(capacity: 2 * B)
  private var slot = 0, cur: Spectra?, gCur: Float = 1, mixCur: Float = 1, lim: Float = 1, nextPk: Float = 0; var minLim: Float = 1
  init() { reset() }
  func reset() { memset(xr, 0, 2 * Self.P * B * 4); memset(xi, 0, 2 * Self.P * B * 4); memset(nxt, 0, 2 * B * 4); lim = 1; nextPk = 0; minLim = 1 }
  private func conv(_ s: Spectra, _ e: Int, _ g: Float, _ out: UnsafeMutablePointer<Float>) { let P = Self.P, n = vDSP_Length(B)
    memset(ar, 0, B * 4); memset(ai, 0, B * 4); var acc = DSPSplitComplex(realp: ar, imagp: ai), dc: Float = 0, ny: Float = 0
    for c in 0..<2 { let h = c == e ? 0 : 1; for p in 0..<P { let xo = (c * P + (slot + p) % P) * B, ho = (h * P + p) * B
      dc += xr[xo] * s.r[ho]; ny += xi[xo] * s.i[ho]
      var X = DSPSplitComplex(realp: xr + xo, imagp: xi + xo), H = DSPSplitComplex(realp: s.r + ho, imagp: s.i + ho); vDSP_zvma(&X, 1, &H, 1, &acc, 1, &acc, 1, n) } }
    ar[0] = dc; ai[0] = ny; vDSP_fft_zrip(fs, &acc, 1, 10, FFTDirection(kFFTDirection_Inverse))
    t.withMemoryRebound(to: DSPComplex.self, capacity: B) { vDSP_ztoc(&acc, 1, $0, 2, n) }
    var gg = g; vDSP_vsmul(t + B, 1, &gg, out, 1, n) }
  /** one block of 512 from song position `pos` into l/r */
  func block(_ L: UnsafePointer<Float>, _ R: UnsafePointer<Float>, _ n: Int, _ pos: Int, _ s: Spectra, _ gain: Float, _ on: Bool, _ base: Float, _ l: UnsafeMutablePointer<Float>, _ r: UnsafeMutablePointer<Float>) {
    let P = Self.P, N = Self.N; slot = (slot + P - 1) % P
    for c in 0..<2 { let src = c == 0 ? L : R; for k in 0..<N { let q = pos - B + k; t[k] = q >= 0 && q < n ? src[q] : 0 }
      var z = DSPSplitComplex(realp: xr + (c * P + slot) * B, imagp: xi + (c * P + slot) * B)
      t.withMemoryRebound(to: DSPComplex.self, capacity: B) { vDSP_ctoz($0, 2, &z, 1, vDSP_Length(B)) }; vDSP_fft_zrip(fs, &z, 1, 10, FFTDirection(kFFTDirection_Forward)) }
    let old = cur ?? s, change = old !== s || gCur != gain, m0 = mixCur, m1: Float = on ? 1 : 0
    var pk: Float = 0
    for e in 0..<2 { conv(s, e, gain, w + e * B); if change { conv(old, e, gCur, w + (2 + e) * B) }
      let src = e == 0 ? L : R, dst = e == 0 ? l : r, hold = nxt + e * B
      for k in 0..<B { let f = Float(k) / Float(B); var y = w[e * B + k]; if change { y = y * f + w[(2 + e) * B + k] * (1 - f) }
        let q = pos + k - D0, dry = q >= 0 && q < n ? src[q] : 0, m = m0 + (m1 - m0) * f; y = (y * m + dry * (1 - m)) * base
        dst[k] = hold[k]; hold[k] = y; pk = max(pk, abs(y)) } }
    // out goes the held block; its gain slides to what both it and the next block need
    let needNext = pk > 0.97 ? 0.97 / pk : 1, needNow = nextPk > 0.97 ? 0.97 / nextPk : 1, g0 = min(lim, needNow), g1 = min(needNow, needNext, g0 + 0.02)
    for k in 0..<B { let g = g0 + (g1 - g0) * Float(k) / Float(B); l[k] *= g; r[k] *= g }
    lim = g1; minLim = min(minLim, g1, g0); nextPk = pk; cur = s; gCur = gain; mixCur = m1 }
}

/** the song's own average spectrum (LL + RR, Re LR), K-weighted → the gain that makes 2.1 as loud as the original */
struct Song { var L: [Float], R: [Float], p = [Double](), x = [Double]()
  init?(_ url: URL) {
    guard let f = try? AVAudioFile(forReading: url), f.length > 0, let b = AVAudioPCMBuffer(pcmFormat: f.processingFormat, frameCapacity: AVAudioFrameCount(f.length)), (try? f.read(into: b)) != nil, let d = b.floatChannelData else { return nil }
    let n = Int(b.frameLength), ch = Int(b.format.channelCount), rate = b.format.sampleRate
    var l = Array(UnsafeBufferPointer(start: d[0], count: n)), r = Array(UnsafeBufferPointer(start: d[ch > 1 ? 1 : 0], count: n))
    if ch >= 5 { let c = d[2], s = ch == 5 ? 3 : 4   // a surround file: folded to stereo
      for i in 0..<n { l[i] = 0.6 * (l[i] + 0.7071 * (c[i] + d[s][i])); r[i] = 0.6 * (r[i] + 0.7071 * (c[i] + d[s + 1][i])) } }
    if rate != SR { let a = AVAudioFormat(standardFormatWithSampleRate: rate, channels: 2)!, o = AVAudioFormat(standardFormatWithSampleRate: SR, channels: 2)!
      let ib = AVAudioPCMBuffer(pcmFormat: a, frameCapacity: AVAudioFrameCount(n))!; ib.frameLength = AVAudioFrameCount(n)
      memcpy(ib.floatChannelData![0], l, n * 4); memcpy(ib.floatChannelData![1], r, n * 4)
      let ob = AVAudioPCMBuffer(pcmFormat: o, frameCapacity: AVAudioFrameCount(Double(n) * SR / rate) + 4096)!, cv = AVAudioConverter(from: a, to: o)!; var done = false
      cv.sampleRateConverterQuality = AVAudioQuality.max.rawValue
      cv.convert(to: ob, error: nil) { _, st in if done { st.pointee = .endOfStream; return nil }; done = true; st.pointee = .haveData; return ib }
      l = Array(UnsafeBufferPointer(start: ob.floatChannelData![0], count: Int(ob.frameLength))); r = Array(UnsafeBufferPointer(start: ob.floatChannelData![1], count: Int(ob.frameLength))) }
    L = l; R = r; p = .init(repeating: 0, count: KF / 2); x = p
    let fft = FFT(), hop = max(KF, l.count / 400); var o = 0
    while o + KF <= l.count { var a = [Double](repeating: 0, count: KF), b = a
      for i in 0..<KF { let w = 0.5 - 0.5 * cos(2 * .pi * Double(i) / Double(KF)); a[i] = Double(l[o + i]) * w; b[i] = Double(r[o + i]) * w }
      fft.run(&a, &b)   // L + jR in one go
      for k in 1..<KF / 2 { let m = KF - k, lr = (a[k] + a[m]) / 2, li = (b[k] - b[m]) / 2, rr = (b[k] + b[m]) / 2, ri = (a[m] - a[k]) / 2
        p[k] += lr * lr + li * li + rr * rr + ri * ri; x[k] += lr * rr + li * ri }
      o += hop } }
  func gain(_ d: Design) -> Float { var a = 1e-12, b = 1e-12
    for k in 1..<KF / 2 { let f = Double(k) * SR / Double(KF), kw = pow(1 / (1 + pow(60 / f, 4)), 1) * (1 + 1.51 / (1 + pow(1700 / f, 4)))
      let i2 = d.iiR[k] * d.iiR[k] + d.iiI[k] * d.iiI[k], c2 = d.ciR[k] * d.ciR[k] + d.ciI[k] * d.ciI[k], cr = d.iiR[k] * d.ciR[k] + d.iiI[k] * d.ciI[k]
      a += kw * p[k]; b += kw * ((i2 + c2) * p[k] + 4 * cr * x[k]) }
    return Float((a / b).squareRoot()) } }

let BASE: Float = 0.708   // −3 dB on both, so the bass lift has room before the limiter

final class Player: ObservableObject { static let shared = Player()
  @Published var name = ""
  @Published var playing = false
  @Published var on = true
  @Published var pos = 0.0
  @Published var len = 0.0
  @Published var note = "Drop a song on this window"
  @Published var limDb = 0.0
  var cfg = Cfg(); private var song: Song?, des: Design?
  private let eng = AVAudioEngine(), ren = Renderer(); private var node: AVAudioSourceNode!
  private var lk = os_unfair_lock(), sL = UnsafeMutablePointer<Float>.allocate(capacity: 1), sR = UnsafeMutablePointer<Float>.allocate(capacity: 1), sN = 0, p = 0, spec: Spectra?, g: Float = 1, run = false, want = true
  private let ol = UnsafeMutablePointer<Float>.allocate(capacity: B), or = UnsafeMutablePointer<Float>.allocate(capacity: B); private var fill = B
  private let q = DispatchQueue(label: "design", qos: .userInitiated); private var gen = 0
  init() {
    node = AVAudioSourceNode(format: AVAudioFormat(standardFormatWithSampleRate: SR, channels: 2)!) { [unowned self] _, _, nf, abl in
      let o = UnsafeMutableAudioBufferListPointer(abl), a = o[0].mData!.assumingMemoryBound(to: Float.self), b = o[1].mData!.assumingMemoryBound(to: Float.self), n = Int(nf)
      memset(a, 0, n * 4); memset(b, 0, n * 4)
      guard os_unfair_lock_trylock(&lk) else { return noErr }; defer { os_unfair_lock_unlock(&lk) }
      guard run, let s = spec, sN > 0 else { return noErr }
      for i in 0..<n { if fill == B { if p > sN + 4096 { p = 0; ren.reset() }; ren.block(sL, sR, sN, p, s, g, want, BASE, ol, or); p += B; fill = 0 }
        a[i] = ol[fill]; b[i] = or[fill]; fill += 1 }
      return noErr }
    eng.attach(node); eng.connect(node, to: eng.mainMixerNode, format: AVAudioFormat(standardFormatWithSampleRate: SR, channels: 2))
    NotificationCenter.default.addObserver(forName: .AVAudioEngineConfigurationChange, object: eng, queue: .main) { [weak self] _ in if self?.playing == true { try? self?.eng.start() } }
    Timer.scheduledTimer(withTimeInterval: 0.25, repeats: true) { [weak self] _ in guard let self, self.playing else { return }
      os_unfair_lock_lock(&self.lk); let v = self.p, m = self.ren.minLim; self.ren.minLim = 1; os_unfair_lock_unlock(&self.lk); self.pos = min(self.len, Double(v) / SR); self.limDb = Double(20 * log10(max(0.01, m))) } }
  func locked(_ f: () -> Void) { os_unfair_lock_lock(&lk); f(); os_unfair_lock_unlock(&lk) }
  func load(_ u: URL) { note = "Loading…"; q.async { guard let s = Song(u) else { DispatchQueue.main.async { self.note = "Could not open that file" }; return }
      let d = self.des ?? design(self.cfg), sp = Spectra(d, self.ren.fs), gg = s.gain(d), n = s.L.count
      let a = UnsafeMutablePointer<Float>.allocate(capacity: n), b = UnsafeMutablePointer<Float>.allocate(capacity: n); memcpy(a, s.L, n * 4); memcpy(b, s.R, n * 4)
      self.locked { let (x, y) = (self.sL, self.sR); self.sL = a; self.sR = b; self.sN = n; self.p = 0; self.spec = sp; self.g = gg; self.fill = B; self.ren.reset(); x.deallocate(); y.deallocate() }
      self.song = s; self.des = d
      DispatchQueue.main.async { self.name = u.deletingPathExtension().lastPathComponent; self.len = Double(n) / SR; self.pos = 0; self.note = ""; self.play(true) } } }
  func set(_ c: Cfg) { guard c != cfg || des == nil else { return }; cfg = c; gen += 1; let my = gen; UserDefaults.standard.set(c.text, forKey: "s21")
    q.async { if my != DispatchQueue.main.sync(execute: { self.gen }) { return }   // only the newest slider position
      let d = design(c), sp = Spectra(d, self.ren.fs), gg = self.song?.gain(d) ?? 1; self.des = d; var old: Spectra?; self.locked { old = self.spec; self.spec = sp; self.g = gg }; _ = old } }
  func play(_ y: Bool) { guard len > 0 else { return }; if y && !eng.isRunning { do { try eng.start() } catch { note = "No sound output: \(error.localizedDescription)"; return } }
    locked { run = y }; playing = y; if !y { eng.pause() } }
  func mute() { eng.mainMixerNode.outputVolume = 0 }
  func peak() -> Float { var m: Float = 0; locked { for i in 0..<B { m = max(m, abs(ol[i])) } }; return m }
  func ab(_ y: Bool) { on = y; locked { want = y } }
  func seek(_ s: Double) { locked { p = max(0, min(sN - 1, Int(s * SR))); fill = B; ren.reset() }; pos = s }
  func save() { guard let s = song else { return }; let c = cfg, nm = name; note = "Saving…"
    q.async { let f = DateFormatter(); f.dateFormat = "HHmmss"; let base = FileManager.default.homeDirectoryForCurrentUser.appendingPathComponent("Desktop/Spatial A-B/\(nm) - Steer 2.1 \(f.string(from: Date()))")
      let ok = renderFile(s, c, true, base.appendingPathExtension("wav")) != nil; try? c.text.write(to: base.appendingPathExtension("txt"), atomically: true, encoding: .utf8)
      DispatchQueue.main.async { self.note = ok ? "Saved in Spatial A-B: \(base.lastPathComponent).wav" : "Could not save" } } }
}

@discardableResult func renderFile(_ s: Song, _ c: Cfg, _ on: Bool, _ u: URL) -> (gainDB: Float, limDB: Float)? {
  let d = design(c), r = Renderer(), sp = Spectra(d, r.fs), g = s.gain(d), n = s.L.count
  let fmt: [String: Any] = [AVFormatIDKey: kAudioFormatLinearPCM, AVSampleRateKey: SR, AVNumberOfChannelsKey: 2, AVLinearPCMBitDepthKey: 24, AVLinearPCMIsFloatKey: false]
  guard let f = try? AVAudioFile(forWriting: u, settings: fmt), let b = AVAudioPCMBuffer(pcmFormat: f.processingFormat, frameCapacity: AVAudioFrameCount(n)) else { return nil }
  let o = b.floatChannelData!, l = UnsafeMutablePointer<Float>.allocate(capacity: B), q = UnsafeMutablePointer<Float>.allocate(capacity: B); defer { l.deallocate(); q.deallocate() }
  let lat = D0 + B; var p = 0   // the design delay + the limiter's held block
  // the original has no fade-in from the 2.1: start on the wanted side
  while p < n + lat { r.block(s.L, s.R, n, p, sp, g, on, BASE, l, q); for k in 0..<B { let t = p + k - lat; if t >= 0 && t < n { o[0][t] = l[k]; o[1][t] = q[k] } }; p += B }
  b.frameLength = AVAudioFrameCount(n); guard (try? f.write(from: b)) != nil else { return nil }
  return (20 * log10(g), 20 * log10(r.minLim)) }

struct Main: View { @ObservedObject var e = Player.shared; @State var c = Cfg(text: UserDefaults.standard.string(forKey: "s21") ?? "")
  @State var over = false
  func row(_ t: String, _ v: Binding<Double>, _ r: ClosedRange<Double>, _ s: Double, _ show: String, _ help: String) -> some View {
    VStack(alignment: .leading, spacing: 2) { HStack { Text(t).bold(); Spacer(); Text(show).monospacedDigit() }; Slider(value: v, in: r, step: s).labelsHidden(); Text(help).font(.callout).foregroundStyle(.secondary) } }
  func mm(_ s: Double) -> String { String(format: "%d:%02d", Int(s) / 60, Int(s) % 60) }
  var body: some View { VStack(alignment: .leading, spacing: 13) {
      HStack { Text(e.name.isEmpty ? "Steer 2.1" : e.name).font(.title2).bold().lineLimit(1); Spacer()
        Button("Open…") { let p = NSOpenPanel(); p.allowedContentTypes = [.audio]; if p.runModal() == .OK, let u = p.url { e.load(u) } } }
      HStack { Button(e.playing ? "Pause" : "Play") { e.play(!e.playing) }.keyboardShortcut(.space, modifiers: []).disabled(e.len == 0)
        Slider(value: Binding(get: { e.pos }, set: { e.seek($0) }), in: 0...max(1, e.len)).disabled(e.len == 0); Text("\(mm(e.pos)) / \(mm(e.len))").monospacedDigit() }
      Picker("", selection: Binding(get: { e.on }, set: { e.ab($0) })) { Text("Original").tag(false); Text("2.1").tag(true) }.pickerStyle(.segmented).labelsHidden().controlSize(.large)
      Text("Both play equally loud. The A key swaps them.").font(.callout).foregroundStyle(.secondary)
        .background(Button("") { e.ab(!e.on) }.keyboardShortcut("a", modifiers: []).opacity(0))
      Divider()
      row("Sub", $c.sub, -3...10, 0.5, String(format: "%+.1f dB", c.sub), "The oomph. Goes straight to your ears, no room.")
      row("Treble", $c.bright, -4...8, 0.5, String(format: "%+.1f dB", c.bright), "Sparkle, from about 5 kHz up.")
      row("Room", $c.room, Cfg.ROOM_OFF...(-4), 1, c.room <= Cfg.ROOM_OFF ? "off" : String(format: "%.0f dB", c.room), "Pushes it out of your head. Too much is muddy or echoey.")
      row("Speaker angle", $c.angle, 20...60, 1, String(format: "%.0f°", c.angle), "Wider is wider. Narrower keeps voices more solid.")
      DisclosureGroup("More") { VStack(alignment: .leading, spacing: 13) {
        row("Keep the mids true", $c.mids, 0...100, 5, String(format: "%.0f %%", c.mids), "Voices keep the original's tone.")
        row("Keep the room out below", $c.roomCut, 150...1200, 50, String(format: "%.0f Hz", c.roomCut), "Higher is cleaner, lower is warmer.")
        row("Sub takes over below", $c.xover, 50...140, 5, String(format: "%.0f Hz", c.xover), "")
        Picker("Head", selection: $c.head) { Text("KEMAR").tag("KEMAR"); Text("KU100").tag("KU100") }.pickerStyle(.segmented) }.padding(.top, 8) }
      Divider()
      HStack { Button("Copy settings") { NSPasteboard.general.clearContents(); NSPasteboard.general.setString("\(c.text)song \(e.name)\n", forType: .string); e.note = "Settings copied" }
        Button("Paste settings") { if let t = NSPasteboard.general.string(forType: .string), t.contains("Steer 2.1") { c = Cfg(text: t); e.note = "Settings pasted" } else { e.note = "No Steer 2.1 settings on the clipboard" } }
        Button("Start again") { c = Cfg() }; Spacer(); Button("Save this song") { e.save() }.disabled(e.len == 0) }
      Text(e.note.isEmpty ? (e.limDb < -0.5 ? String(format: "Limiter: %.1f dB", e.limDb) : " ") : e.note).font(.callout).foregroundStyle(.secondary) }
    .padding(18).frame(width: 520).background(over ? Color.accentColor.opacity(0.15) : .clear)
    .onDrop(of: [.fileURL], isTargeted: $over) { p in _ = p.first?.loadObject(ofClass: URL.self) { u, _ in if let u { DispatchQueue.main.async { e.load(u) } } }; return true }
    .onAppear { e.set(c)
      if let f = ProcessInfo.processInfo.environment["S21_PLAY"] { e.mute(); e.load(URL(fileURLWithPath: f))   // silent self-test of the live path
        for (t, w) in [(2.0, { c.sub = 6 }), (3.0, { e.ab(false) }), (4.0, { e.ab(true); c.angle = 30 }), (5.0, { e.seek(12) })] as [(Double, () -> Void)] { DispatchQueue.main.asyncAfter(deadline: .now() + t) { w() } }
        for t in 1...7 { DispatchQueue.main.asyncAfter(deadline: .now() + Double(t) - 0.1) { print(t, e.name, "playing", e.playing, "pos", e.pos, "peak", e.peak()); fflush(stdout); if t == 7 { exit(0) } } } } }.onChange(of: c) { v in e.set(v) } } }

@main struct Steer21App: App {
  init() { let v = ProcessInfo.processInfo.environment
    if let li = v["S21_IN"], let out = v["S21_OUT"] { let c = Cfg(text: v["S21_CFG"] ?? "")   // test renders: a list of files → out/<name>.wav
      for f in li.split(separator: ":").map(String.init) { let u = URL(fileURLWithPath: f), t0 = Date(); guard let s = Song(u) else { print("no", f); continue }
        let r = renderFile(s, c, v["S21_ORIG"] == nil, URL(fileURLWithPath: out).appendingPathComponent(u.deletingPathExtension().lastPathComponent + ".wav"))
        print(u.lastPathComponent, "gain", r?.gainDB ?? 99, "limiter", r?.limDB ?? 99, "took", Date().timeIntervalSince(t0)) }; exit(0) } }
  var body: some Scene { Window("Steer 2.1", id: "main") { Main() }.windowResizability(.contentSize) } }
