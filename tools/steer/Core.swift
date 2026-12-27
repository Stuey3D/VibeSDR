/* ★★★ 12-27 LIVE INPUT (Stuart: "add the live input to steer make it a virtual soundcard") — the Mac plays into "Steer Surround" (our own
 * 12-channel device, 7.1.4), Steer takes the channels, plays them through the room as it is set, and out to the headphones.
 *   device IO (its clock) → 512-sample blocks → one 4096-tap filter per channel and ear (bake2 + the sub, all in) → ring
 *   → the headphones' IO (THEIR clock): a sinc resampler steered by how full the ring is, so the two clocks never drift apart.
 * Real channels only: no upmix, no height scramble. A stereo song = the front pair. */
import Foundation
import AVFoundation
import CoreAudio
import Accelerate

let LIVE_UID = "SteerSurround_UID", LB = 512, LNF = 4096, LCH = 12
let LIVE_NAMES = ["L", "R", "C", "LFE", "Ls", "Rs", "Lb", "Rb", "Ltf", "Rtf", "Ltr", "Rtr"]

// ── CoreAudio, the few calls needed
enum CA {
  static func addr(_ s: AudioObjectPropertySelector, _ sc: AudioObjectPropertyScope = kAudioObjectPropertyScopeGlobal) -> AudioObjectPropertyAddress { .init(mSelector: s, mScope: sc, mElement: kAudioObjectPropertyElementMain) }
  static func get<T>(_ o: AudioObjectID, _ s: AudioObjectPropertySelector, _ v: T, _ sc: AudioObjectPropertyScope = kAudioObjectPropertyScopeGlobal) -> T? {
    var a = addr(s, sc), x = v, n = UInt32(MemoryLayout<T>.size); return withUnsafeMutablePointer(to: &x) { AudioObjectGetPropertyData(o, &a, 0, nil, &n, $0) } == noErr ? x : nil }
  @discardableResult static func set<T>(_ o: AudioObjectID, _ s: AudioObjectPropertySelector, _ v: T, _ sc: AudioObjectPropertyScope = kAudioObjectPropertyScopeGlobal) -> Bool {
    var a = addr(s, sc), x = v; return withUnsafePointer(to: &x) { AudioObjectSetPropertyData(o, &a, 0, nil, UInt32(MemoryLayout<T>.size), $0) } == noErr }
  static func str(_ o: AudioObjectID, _ s: AudioObjectPropertySelector) -> String { var a = addr(s), n = UInt32(MemoryLayout<CFString?>.size); var r: Unmanaged<CFString>?
    return AudioObjectGetPropertyData(o, &a, 0, nil, &n, &r) == noErr ? (r?.takeRetainedValue() as String? ?? "") : "" }
  static func all() -> [AudioObjectID] { var a = addr(kAudioHardwarePropertyDevices), n: UInt32 = 0; let sys = AudioObjectID(kAudioObjectSystemObject)
    guard AudioObjectGetPropertyDataSize(sys, &a, 0, nil, &n) == noErr else { return [] }
    var v = [AudioObjectID](repeating: 0, count: Int(n) / 4); return AudioObjectGetPropertyData(sys, &a, 0, nil, &n, &v) == noErr ? v : [] }
  static func channels(_ o: AudioObjectID, _ sc: AudioObjectPropertyScope) -> Int { var a = addr(kAudioDevicePropertyStreamConfiguration, sc), n: UInt32 = 0
    guard AudioObjectGetPropertyDataSize(o, &a, 0, nil, &n) == noErr, n > 0 else { return 0 }
    let p = UnsafeMutableRawPointer.allocate(byteCount: Int(n), alignment: 16); defer { p.deallocate() }
    guard AudioObjectGetPropertyData(o, &a, 0, nil, &n, p) == noErr else { return 0 }
    return UnsafeMutableAudioBufferListPointer(p.assumingMemoryBound(to: AudioBufferList.self)).reduce(0) { $0 + Int($1.mNumberChannels) } }
  static func settable(_ o: AudioObjectID, _ s: AudioObjectPropertySelector, _ sc: AudioObjectPropertyScope) -> Bool { var a = addr(s, sc), b = DarwinBoolean(false); return AudioObjectIsPropertySettable(o, &a, &b) == noErr && b.boolValue }
  /** ★★ 12-27 HOW LATE THE CARD SAYS IT IS (Stuart: "the audio sync is out on vibesurround"): macOS refuses a set of the latency itself, so nothing was ever told.
   *  Card 1.2 takes it as text and changes it the way macOS allows (a short break in the sound, so: before it starts, or in a quiet moment). */
  static func canTell(_ o: AudioObjectID) -> Bool { var a = addr(0x534C_6174, kAudioObjectPropertyScopeGlobal); return o != 0 && AudioObjectHasProperty(o, &a) }   // 'SLat'
  static func tell(_ o: AudioObjectID, _ frames: Double) -> Bool { var a = addr(0x534C_6174, kAudioObjectPropertyScopeGlobal); guard AudioObjectHasProperty(o, &a) else { return false }
    var v = "\(Int(max(0, min(96000, frames))))" as CFString; return AudioObjectSetPropertyData(o, &a, 0, nil, UInt32(MemoryLayout<CFString>.size), &v) == noErr }
  /** how late an output says it is heard, in its own frames */
  static func late(_ o: AudioObjectID) -> UInt32 { let sc = kAudioObjectPropertyScopeOutput; var a = addr(kAudioDevicePropertyStreams, sc), st = AudioObjectID(0), n = UInt32(4)
    let ok = AudioObjectGetPropertyData(o, &a, 0, nil, &n, &st) == noErr && st != 0
    return (get(o, kAudioDevicePropertyLatency, UInt32(0), sc) ?? 0) + (get(o, kAudioDevicePropertySafetyOffset, UInt32(0), sc) ?? 0) + (ok ? get(st, kAudioStreamPropertyLatency, UInt32(0)) ?? 0 : 0) + (get(o, kAudioDevicePropertyBufferFrameSize, UInt32(0)) ?? 512) }
  static func uid(_ o: AudioObjectID) -> String { str(o, kAudioDevicePropertyDeviceUID) }
  static func name(_ o: AudioObjectID) -> String { str(o, kAudioObjectPropertyName) }
  static func find(_ u: String) -> AudioObjectID? { all().first { uid($0) == u } }
  static var defOut: AudioObjectID { get { get(AudioObjectID(kAudioObjectSystemObject), kAudioHardwarePropertyDefaultOutputDevice, AudioObjectID(0)) ?? 0 }
    set { set(AudioObjectID(kAudioObjectSystemObject), kAudioHardwarePropertyDefaultOutputDevice, newValue) } }
  static func rate(_ o: AudioObjectID) -> Double { get(o, kAudioDevicePropertyNominalSampleRate, Double(0)) ?? 0 }
}

/** ★ 12-27 THE ROOM TAIL, LIVE (Stuart, slider at +10: "none of the adjustments … are taking effect when its live" · "I wanted to see what the room tail does"):
 *  Steer's own 8-line network (setupTail/tail) fed by every speaker, behind the same tone filter as the fronts; it had been left out of the live path. */
struct TailSet: Codable { var ex: [Float], hp: [Double], len: [Int], fb: [Float], pre: Int, g: Float, gain: [Float] }   // gain: per device channel, the filters' trim inside
final class LiveTail { static let XN = 4096
  private let x = buf(LiveTail.XN + LB), y = buf(LB), d = buf(8 * 8192), pre = buf(4096), lp = buf(8), o = buf(8); private var pos = 0, pp = 0, g: Float = 0, hp: (Float, Float, Float) = (0, 0, 0), bq = (0.0, 0.0, 0.0, 0.0, 0.0, 0.0)   // bq: the crossover's high-pass, twice
  let out = buf(2 * LB); private var idle = true
  deinit { for p in [x, y, d, pre, lp, o, out] { p.deallocate() } }
  /** the block's twelve channels (stride n) → out, both ears; false = nothing to add */
  func block(_ h: UnsafePointer<Float>, _ n: Int, _ t: TailSet?) -> Bool { let to = t?.g ?? 0; if to == 0 && g == 0 { if !idle { memset(d, 0, 8 * 8192 * 4); memset(pre, 0, 4096 * 4); memset(x, 0, (Self.XN + LB) * 4); idle = true }; return false }
    guard let t else { g = 0; return false }; idle = false
    let q = x + Self.XN; memset(q, 0, LB * 4); for c in 0..<t.gain.count where t.gain[c] != 0 { var k = t.gain[c]; vDSP_vsma(h + c * n, 1, &k, q, 1, q, 1, vDSP_Length(LB)) }
    let L = t.ex.count; t.ex.withUnsafeBufferPointer { vDSP_conv(q - (L - 1), 1, $0.baseAddress! + L - 1, -1, y, 1, vDSP_Length(LB), vDSP_Length(L)) }
    memmove(x, x + LB, Self.XN * 4)
    if t.hp.count == 4 { let b0 = t.hp[0], b1 = t.hp[1], a1 = t.hp[2], a2 = t.hp[3]
      for i in 0..<LB { let v = Double(y[i]), p = b0 * v + b1 * bq.0 + b0 * bq.1 - a1 * bq.2 - a2 * bq.3, z = b0 * p + b1 * bq.2 + b0 * bq.3 - a1 * bq.4 - a2 * bq.5; bq = (v, bq.0, p, bq.2, z, bq.4); y[i] = Float(z) } }
    let a: Float = 0.9806
    t.len.withUnsafeBufferPointer { ln in t.fb.withUnsafeBufferPointer { fb in
      for i in 0..<LB { let v = y[i], y1 = a * (hp.1 + v - hp.0), y2 = a * (hp.2 + y1 - hp.1); hp = (v, y1, y2)
        pre[pp] = y2; let xin = pre[(pp - t.pre + 4096) & 4095]; pp = (pp + 1) & 4095
        var sum: Float = 0, l: Float = 0, rr: Float = 0
        for j in 0..<8 { let w = d[j * 8192 + ((pos - ln[j] + 8192) & 8191)]; o[j] = w; sum += w }
        for j in 0..<8 { lp[j] += 0.55 * ((o[j] - 0.25 * sum) * fb[j] - lp[j]); d[j * 8192 + pos] = lp[j] + xin; l += j & 1 == 0 ? o[j] : -o[j]; rr += j & 2 == 0 ? o[j] : -o[j] }
        pos = (pos + 1) & 8191; let gg = g + (to - g) * Float(i) / Float(LB); out[i] = l * gg; out[LB + i] = rr * gg } } }
    g = to; return true } }
/** the room as one filter per channel and ear, in 8 partitions of 512 */
final class LiveSpectra { static var keep: [[Float]]?; var tail: TailSet?, lv = [Float](repeating: 1, count: LCH)   // lv: each speaker's level, for the meters
  static let P = LNF / LB, N = 2 * LB; static let fs = vDSP_create_fftsetup(10, FFTRadix(kFFTRadix2))!
  let n: Int   // 12 channels, or 18 with the speakers between (Solid.swift)
  let r = UnsafeMutablePointer<Float>.allocate(capacity: TCH * 2 * P * LB), i = UnsafeMutablePointer<Float>.allocate(capacity: TCH * 2 * P * LB)
  init(_ f: [[Float]]) { n = f.count / 2; let P = Self.P, N = Self.N; var t = [Float](repeating: 0, count: N)
    for h in 0..<n * 2 { for p in 0..<P { for k in 0..<N { t[k] = k < LB ? f[h][p * LB + k] / Float(4 * N) : 0 }
      var z = DSPSplitComplex(realp: r + (h * P + p) * LB, imagp: i + (h * P + p) * LB)
      t.withUnsafeBytes { vDSP_ctoz($0.bindMemory(to: DSPComplex.self).baseAddress!, 2, &z, 1, vDSP_Length(LB)) }
      vDSP_fft_zrip(Self.fs, &z, 1, 10, FFTDirection(kFFTDirection_Forward)) } } }
  deinit { r.deallocate(); i.deallocate() }
  /** ★★★ 12-27 CLEAR (Stuart, Atmos v Apple: "ours also needs the full +8 to sound as clean as apples" — Highs at 8, bass at 0): our render against Apple's own of
   *  three Atmos demos was −4…−6 dB at 2.8–5.6 kHz and −4 above 11 kHz, level at 8 kHz; the +8 shelf filled the hole and overshot 8 kHz by 6–9 dB. This is the
   *  measured difference, so Highs 0 = Apple's tone. Real surround only: stereo music was voiced by ear. */
  static func clear(_ x: [Float]) -> [Float] { bell(shelf(bell(x, 3436, 5.69, 1.49), 6000, 4.23, high: true), 8000, -3.55, 3) }
  /** ★★ 12-27 THE STEREO UPMIX'S TOP (Stuart: "the 7.1.4 upmix seems a bit muffled at the top end"): against the stereo it came from, five pieces of music: −2…−4 dB at 2–4 kHz, −3.5 at the very top */
  static func clearUp(_ x: [Float]) -> [Float] { ProcessInfo.processInfo.environment["VS_OLDUP"] != nil ? x : shelf(bell(x, 2750, 3.2, 1.3), 12500, 2.5, high: true) }
  static func bell(_ x: [Float], _ f: Double, _ db: Double, _ q: Double) -> [Float] {
    let A = pow(10, db / 40), w = 2 * Double.pi * f / 48000, al = sin(w) / 2 / q, c = -2 * cos(w), a0 = 1 + al / A, b0 = (1 + al * A) / a0, b2 = (1 - al * A) / a0, c1 = c / a0, a2 = (1 - al / A) / a0
    var x1 = 0.0, x2 = 0.0, y1 = 0.0, y2 = 0.0; return x.map { let v = Double($0), o = b0 * v + c1 * x1 + b2 * x2 - c1 * y1 - a2 * y2; x2 = x1; x1 = v; y2 = y1; y1 = o; return Float(o) } }
  static func shelf(_ x: [Float], _ f: Double, _ db: Double, high: Bool) -> [Float] { if db == 0 { return x }
    let A = pow(10, db / 40), w = 2 * Double.pi * f / 48000, c = cos(w), al = sin(w) / 2 * 2.0.squareRoot(), q = 2 * A.squareRoot() * al, s: Double = high ? 1 : -1
    let b0 = A * ((A + 1) + s * (A - 1) * c + q), b1 = -2 * s * A * ((A - 1) + s * (A + 1) * c), b2 = A * ((A + 1) + s * (A - 1) * c - q)
    let a0 = (A + 1) - s * (A - 1) * c + q, a1 = 2 * s * ((A - 1) - s * (A + 1) * c), a2 = (A + 1) - s * (A - 1) * c - q
    var x1 = 0.0, x2 = 0.0, y1 = 0.0, y2 = 0.0; return x.map { let v = Double($0), o = (b0 * v + b1 * x1 + b2 * x2 - a1 * y1 - a2 * y2) / a0; x2 = x1; x1 = v; y2 = y1; y1 = o; return Float(o) } }
  /** Steer's bake (11 speakers × 2 ears × nf) + its bass management → the twelve channels' whole paths */
  static func paths(fir: [Float], nf: Int, subW: [Float], subDelay: Int, ex: [Float], managed: Bool, xover: Double, lfe: Bool, bass: Double = 0, highs: Double = 0, clear cl: Bool = false) -> [[Float]] {
    func lr4(_ x: [Float], high: Bool) -> [Float] {   // two identical 2nd-order Butterworths, as manage()
      let w = 2 * Double.pi * xover / 48000, a = sin(w) / (2 * 0.70710678), c = cos(w), a0 = 1 + a, b1 = (high ? -(1 + c) : 1 - c) / a0, b0 = (high ? (1 + c) / 2 : (1 - c) / 2) / a0, a1 = -2 * c / a0, a2 = (1 - a) / a0
      var y = x.map(Double.init); for _ in 0..<2 { var x1 = 0.0, x2 = 0.0, y1 = 0.0, y2 = 0.0; for k in 0..<y.count { let v = y[k], o = b0 * v + b1 * x1 + b0 * x2 - a1 * y1 - a2 * y2; x2 = x1; x1 = v; y2 = y1; y1 = o; y[k] = o } }
      return y.map { Float($0) } }
    var h = [[Float]](repeating: [Float](repeating: 0, count: LNF), count: 22), sub = [Float](repeating: 0, count: LNF)
    for f in 0..<22 { for k in 0..<min(nf, LNF) { h[f][k] = fir[f * nf + k] }; if managed { h[f] = lr4(h[f], high: true) } }
    if managed { for k in 0..<ex.count where subDelay + k < LNF { sub[subDelay + k] = ex[k] }; sub = lr4(sub, high: false)
      for s in 0..<11 { for e in 0..<2 { for k in 0..<LNF { h[s * 2 + e][k] += subW[s] * sub[k] } } } }
    /* ★★ 12-27 "BIGGER" for films and Atmos (Stuart: Apple's "far more dramatic bigger more pounding bass and sparkly highs, but … a room like reverb on
     *  the voices"): measured on three Atmos demos, mids matched, Apple's renderer is +3…+5 dB from 2 kHz up and +1…+2 under 40 Hz; no reverb is added. */
    if cl { for f in 0..<22 { h[f] = clear(h[f]) } }
    if bass != 0 || highs != 0 { for f in 0..<22 { h[f] = shelf(shelf(h[f], 100, bass, high: false), 2400, highs, high: true) } }
    for f in 0..<22 { for k in 0..<256 { h[f][LNF - 1 - k] *= Float(k) / 256 } }
    let t: Float = 0.447, l: Float = lfe ? 3.1622777 * 0.5 : 0   // Steer's surround trim; the LFE +10 dB, half to each front
    // the device: L R C LFE Ls Rs Lb Rb Ltf Rtf Ltr Rtr → the bake: L R C Ls Rs Lb Rb Ltf Rtf Ltr Rtr
    let all: [[Float]] = (0..<24).map { q in let c = q / 2, e = q % 2
      return c == 3 ? (0..<LNF).map { t * l * (h[e][$0] + h[2 + e][$0]) } : h[(c < 3 ? c : c - 1) * 2 + e].map { $0 * t } }; return all }
}

func buf(_ n: Int) -> UnsafeMutablePointer<Float> { let p = UnsafeMutablePointer<Float>.allocate(capacity: n); p.initialize(repeating: 0, count: n); return p }

/* ★★★ 12-27 NO LIMITER (Stuart: "limiter is pissing me off" · "the limiter killed all the dynamics" · "the limiter is still hitting remove it fully please"):
 *  nothing here turns the sound down by itself. The Volume is the headroom (−6 clears the loudest Atmos demo); `over` says when it is not enough. */
/** the panel's Volume: 0 dB = as loud as a plain stereo mix of the same channels (measured 12-27: the room's trim leaves it 10.4 dB under) */
let LIVE_STEREO = -6.0, LIVE_UP = 0.5   // stereo sits this far under the slider (Atmos albums are mastered far quieter); the upmix's own level v the stereo
func liveGain(_ db: Double) -> Float { Float(pow(10, (db + 10.4) / 20)) }
/** ★★ 12-27 STEREO MUSIC THROUGH THE UPMIXER, LIVE (Stuart: "stereo music would get the full 7.1.4 upmix we spent ages working on"): the same
 *  VibeUpmix51, shares and scrambles as a file in Steer, block by block; its eleven speakers go in as the card's channels */
/** one speaker of the upmix: the upmixer's channel, its share, the card's channel, its scramble */
struct UpFeed: Codable { var feed: Int, g: Float, dev: Int, ap: [Int] }
final class LiveUp { let up = VibeUpmix51(height: false, top2: true, flat: true)
  final class AP { let D: Int, x = buf(512), y = buf(512); init(_ d: Int) { D = d }; deinit { x.deallocate(); y.deallocate() } }
  private let ch: [(feed: Int, g: Float, dev: Int, ap: [AP])], u = buf(LB * 8), v = buf(LB); let o = buf(LCH * LB); private var n = 0
  init(_ s: [UpFeed]) { ch = s.map { ($0.feed, $0.g, $0.dev, $0.ap.map { AP($0) }) } }
  deinit { u.deallocate(); v.deallocate(); o.deallocate() }
  func block(_ l: UnsafePointer<Float>, _ r: UnsafePointer<Float>) { up.process(l: l, r: r, frames: LB, dst: u)
    for c in ch { let q = o + c.dev * LB; for k in 0..<LB { q[k] = u[k * 8 + c.feed] * c.g }
      for a in c.ap { let x = a.x, y = a.y, D = a.D; for k in 0..<LB { let j = (n + k) & 511, d = (n + k - D) & 511, z = -0.5 * q[k] + x[d] + 0.5 * y[d]; x[j] = q[k]; y[j] = z; q[k] = z } } }
    n += LB } }
final class LiveCore {   // no allocation, no lock held while computing: called by the two devices' own threads
  static let P = LiveSpectra.P, N = LiveSpectra.N, RN = 1 << 16
  private let hist = buf(TCH * LiveCore.N), xr = buf(TCH * LiveCore.P * LB), xi = buf(TCH * LiveCore.P * LB), ar = buf(LB), ai = buf(LB), t = buf(LiveCore.N), w = buf(4 * LB), held = buf(2 * LB)
  private let ring = buf(2 * LiveCore.RN), tab = buf(257 * 32)
  let inPk = buf(LCH), outPk = buf(2)
  let seenRing = buf(LCH * 32768); private(set) var seenPos = 0   // the raw channels, for the room picture
  /** the highest peak since last asked, before the headphones: over 1 = it clips, the Volume must come down */
  private(set) var peak: Float = 0; func peakReset() { peak = 0 }
  private var slot = 0, fill = 0, cur: LiveSpectra?; private let tail = LiveTail(); var now: LiveSpectra? { cur }
  private var lk = os_unfair_lock(), next: LiveSpectra?, wr = 0   // shared: the newest filters, how much is in the ring (total frames)
  private var rd = 0.0, primed = false, avg = 0.0, adj = 0.0
  private(set) var dry = 0, jumps = 0, fillMs = 0.0
  /* ★★ 12-27 THE CUSHION GROWS (Stuart: "when I put my airpods back on and resumed the youtube video it was breaking up until i had to quit vibesurround", a
   *  compile running): it ran dry, started again with the same ~48 ms and ran dry again, for good. Each time dry now adds 21 ms (150 at most); two clean
   *  minutes give 5 ms back, so a quiet Mac returns to the short delay. */
  private(set) var extra = 0.0; private var clean = 0.0; var fixedCushion = false
  private func ranDry() { dry += 1; clean = 0; if !fixedCushion { extra = min(7200, extra + 1024) } }
  deinit { for p in [hist, xr, xi, ar, ai, t, w, held, ring, tab, inPk, outPk, seenRing, dryL, dryR, roomPk] { p.deallocate() } }
  init() {   // a Kaiser-windowed sinc, 32 taps, 256 steps between samples
    func i0(_ x: Double) -> Double { var s = 1.0, u = 1.0; for k in 1..<30 { u *= (x / 2 / Double(k)) * (x / 2 / Double(k)); s += u }; return s }
    for p in 0...256 { var sum = 0.0, v = [Double](repeating: 0, count: 32)
      for k in 0..<32 { let x = Double(k - 15) - Double(p) / 256, u = x / 16, c = 0.96; v[k] = abs(u) >= 1 ? 0 : (x == 0 ? c : sin(.pi * c * x) / (.pi * x)) * i0(9 * (1 - u * u).squareRoot()) / i0(9); sum += v[k] }
      for k in 0..<32 { tab[p * 32 + k] = Float(v[k] / sum) } } }
  private var nextS: LiveSpectra?, nextU: LiveUp?, u: LiveUp?, wt: (Float, Float, Float) = (0, 0, 0), run = 0, dryRun = 0; private(set) var quiet = 1000; private let dryL = buf(LB), dryR = buf(LB)
  func level(_ db: Double) { vol = liveGain(db); volD = Float(pow(10, (db + LIVE_STEREO) / 20)); volS = Float(pow(10, (db + LIVE_STEREO + LIVE_UP) / 20)) }
  /** ★★★ 12-27 Solid.swift: on = what two neighbours share comes from one speaker between them */
  var solid = false; private let sol = Solid(); private var solW: Float = 0, solRun = 0; var solidLate: Double { mode == 0 && solid && (cur?.n ?? 0) == TCH ? Double(Solid.late) : 0 }
  var canSolid: Bool { (cur?.n ?? TCH) == TCH }   // an older room file has no speakers between
  private func solidBlock(_ s: LiveSpectra?) { let want: Float = solid && mode == 0 && s?.n == TCH ? 1 : 0; if want == 0 && solW == 0 { solRun = 0; return }
    if solRun == 0 { sol.reset() }; solRun += 1; let o = sol.block(hist + LB, Self.N), to: Float = want == 1 && solRun < 4 ? 0 : want, f = solW; solW = to   // its first blocks are not whole yet
    for c in 0..<TCH { let h = hist + c * Self.N + LB, q = o + c * LB; for k in 0..<LB { let g = f + (to - f) * Float(k) / Float(LB); h[k] = (c < LCH ? h[k] * (1 - g) : 0) + q[k] * g } }
    if to == 0 && want == 0 { solFlush = Self.P + 1 } }
  private var solFlush = 0
  var stereoUp = true; private(set) var mode = 0        // 0 the source's own channels · 1 stereo upmixed · 2 stereo as it is
  var volS: Float = 1, volD: Float = 1
  func set(_ s: LiveSpectra, _ st: LiveSpectra? = nil, _ up: LiveUp? = nil) { os_unfair_lock_lock(&lk); let old = (next, nextS, nextU); next = s; nextS = st; if let up { nextU = up }; os_unfair_lock_unlock(&lk); _ = old }
  /** what is arriving (12 channels, or only two?) and the block for the room, faded from one kind to the other over one block */
  /* ★ 12-27 THE SECOND METERS (Stuart: "could put a 2nd set of VU meters to show the output too"): each speaker of the room after the upmix, the sub, and what
   *  leaves for the headphones. A centre folded into the fronts is shown there (the room picture too: it lit a silent centre). */
  let roomPk = buf(LCH); var foldC = false { didSet { VibeUpmix51.centreTC = foldC || ProcessInfo.processInfo.environment["VS_OLDC"] != nil ? 0 : 0.05 } }; private var subZ: (Float, Float) = (0, 0)
  private func meters(_ s: LiveSpectra?) { let N = Self.N, up = mode == 1 && wt.1 > 0, g: Float = up ? 0.447 : 1; var a: Float = 0
    if mode == 2 { return }
    for k in 0..<LB { var m: Float = 0; for c in 0..<LCH { m += hist[c * N + LB + k] * (c == 3 ? 3.16 : 1) }; subZ.0 += 0.0104 * (m * g - subZ.0); subZ.1 += 0.0104 * (subZ.0 - subZ.1); a = max(a, abs(subZ.1)) }
    let lv = s?.lv ?? [Float](repeating: 1, count: LCH); a *= 0.5 * lv[3]; if a > roomPk[3] { roomPk[3] = a }   // two fronts' bass in one box: 6 dB under their sum
    for c in 0..<LCH where c != 3 { let h = hist + c * N + LB; a = 0
      if up && foldC && c < 3 { let q = hist + 2 * N + LB; if c == 2 { continue }; for k in 0..<LB { a = max(a, abs(h[k] + 0.7071 * q[k])) } } else { vDSP_maxmgv(h, 1, &a, vDSP_Length(LB)) }
      if a * g * lv[c] > roomPk[c] { roomPk[c] = a * g * lv[c] } }
    if up && foldC { for k in 0..<LB { let j = (seenPos - LB + k) & 32767, q = 0.7071 * seenRing[2 * 32768 + j]; seenRing[j] += q; seenRing[32768 + j] += q; seenRing[2 * 32768 + j] = 0 } } }
  private func source() { let N = Self.N; var f: Float = 0, m: Float = 0, a: Float = 0
    for c in 0..<LCH { vDSP_maxmgv(hist + c * N + LB, 1, &a, vDSP_Length(LB)); if c < 2 { f = max(f, a) } else { m = max(m, a) } }
    let was = mode
    if m > 1e-5 { mode = 0; run = 0 } else if f > 1e-5 { run += 1; if mode != 0 || quiet >= 20 || run > 280 { mode = stereoUp && u != nil ? 1 : 2 } }   // surround → stereo only after a pause between songs, or 3 s of nothing but L and R
    if m > 1e-5 || f > 1e-5 { quiet = 0 } else { quiet += 1 }
    if mode == 1 && was != 1 && wt.1 == 0 { u?.up.reset() }
    let to: (Float, Float, Float) = (mode == 0 ? 1 : 0, mode == 1 ? 1 : 0, mode == 2 ? 1 : 0), w = wt; wt = to; dryRun = mode == 2 ? dryRun + 1 : 0
    let l = hist + LB, r = hist + N + LB, st = Float(1) / Float(LB)
    for k in 0..<LB { let g = w.2 + (to.2 - w.2) * Float(k) * st; dryL[k] = l[k] * g; dryR[k] = r[k] * g }
    if w.1 > 0 || to.1 > 0, let u { u.block(l, r)
      for c in 0..<LCH { let h = hist + c * N + LB, q = u.o + c * LB; for k in 0..<LB { let t = Float(k) * st; h[k] = h[k] * (w.0 + (to.0 - w.0) * t) + q[k] * (w.1 + (to.1 - w.1) * t); seenRing[c * 32768 + ((seenPos - LB + k) & 32767)] = h[k] * (to.1 > 0 ? 0.447 : 1) } } }
    else if w.0 != 1 || to.0 != 1 { for c in 0..<LCH { let h = hist + c * N + LB; for k in 0..<LB { h[k] *= w.0 + (to.0 - w.0) * Float(k) * st } } } }
  private func conv(_ s: LiveSpectra, _ e: Int, _ out: UnsafeMutablePointer<Float>) { let P = Self.P, n = vDSP_Length(LB), nc = min(s.n, wide)
    memset(ar, 0, LB * 4); memset(ai, 0, LB * 4); var acc = DSPSplitComplex(realp: ar, imagp: ai), dc: Float = 0, ny: Float = 0
    for c in 0..<nc { for p in 0..<P { let xo = (c * P + (slot + p) % P) * LB, ho = ((c * 2 + e) * P + p) * LB
      dc += xr[xo] * s.r[ho]; ny += xi[xo] * s.i[ho]
      var X = DSPSplitComplex(realp: xr + xo, imagp: xi + xo), H = DSPSplitComplex(realp: s.r + ho, imagp: s.i + ho); vDSP_zvma(&X, 1, &H, 1, &acc, 1, &acc, 1, n) } }
    ar[0] = dc; ai[0] = ny; vDSP_fft_zrip(LiveSpectra.fs, &acc, 1, 10, FFTDirection(kFFTDirection_Inverse))
    t.withMemoryRebound(to: DSPComplex.self, capacity: LB) { vDSP_ztoc(&acc, 1, $0, 2, n) }; memcpy(out, t + LB, LB * 4) }
  /** interleaved frames from the sound card (ch channels) */
  var inGain: Float = 1   // VolumeLink: puts back what the card's volume took off
  func feed(_ x: UnsafePointer<Float>, _ ch: Int, _ frames: Int) { let ig = inGain
    for i in 0..<frames { for c in 0..<LCH { let v = c < ch ? (ig == 1 ? x[i * ch + c] : max(-1.5, min(1.5, x[i * ch + c] * ig))) : 0; hist[c * Self.N + LB + fill] = v; seenRing[c * 32768 + (seenPos & 32767)] = v; if abs(v) > inPk[c] { inPk[c] = abs(v) } }
      seenPos += 1; fill += 1; if fill == LB { fill = 0; block() } } }
  private var wide = LCH   // how many channels are worked out now
  private func block() { let P = Self.P, N = Self.N
    os_unfair_lock_lock(&lk); let sM = next, sS = nextS, w0 = wr; if nextU !== u { swap(&u, &nextU); nextU = u }; os_unfair_lock_unlock(&lk)
    source(); let s = mode == 1 ? sS ?? sM : sM; meters(s); solidBlock(s)
    if solW > 0 || solRun > 0 { wide = TCH } else if solFlush > 0 { solFlush -= 1; for c in LCH..<TCH { memset(hist + c * N + LB, 0, LB * 4) } } else { wide = LCH }
    let wet = quiet <= 200 && tail.block(hist + LB, N, s?.tail)
    if quiet > 200 { for k in 0..<LB { let q = ((w0 + k) & (Self.RN - 1)) * 2; ring[q] = 0; ring[q + 1] = 0 }; if let s { cur = s }; os_unfair_lock_lock(&lk); wr = w0 + LB; os_unfair_lock_unlock(&lk); return }   // 2 s of silence: nothing to work out
    slot = (slot + P - 1) % P
    for c in 0..<wide { let h = hist + c * N; var z = DSPSplitComplex(realp: xr + (c * P + slot) * LB, imagp: xi + (c * P + slot) * LB)
      h.withMemoryRebound(to: DSPComplex.self, capacity: LB) { vDSP_ctoz($0, 2, &z, 1, vDSP_Length(LB)) }; vDSP_fft_zrip(LiveSpectra.fs, &z, 1, 10, FFTDirection(kFFTDirection_Forward)); memcpy(h, h + LB, LB * 4) }
    guard let s else { return }
    let old = cur ?? s; var pk: Float = 0
    let vt = mode == 0 ? vol : mode == 1 ? volS : volNow, vdt = volD, skip = dryRun > 12
    for e in 0..<2 { if skip { memset(w + e * LB, 0, LB * 4) } else { conv(s, e, w + e * LB) }; if old !== s && !skip { conv(old, e, w + (2 + e) * LB); for k in 0..<LB { let f = Float(k) / Float(LB); w[e * LB + k] = w[e * LB + k] * f + w[(2 + e) * LB + k] * (1 - f) } }
      if wet { vDSP_vadd(w + e * LB, 1, tail.out + e * LB, 1, w + e * LB, 1, vDSP_Length(LB)) }
      for k in 0..<LB { w[e * LB + k] = w[e * LB + k] * (volNow + (vt - volNow) * Float(k) / Float(LB)) + (e == 0 ? dryL : dryR)[k] * (volDNow + (vdt - volDNow) * Float(k) / Float(LB)) }
      var m: Float = 0; vDSP_maxmgv(w + e * LB, 1, &m, vDSP_Length(LB)); pk = max(pk, m) }
    volNow = vt; volDNow = vdt
    peak = max(peak, pk); for k in 0..<LB { let q = ((w0 + k) & (Self.RN - 1)) * 2; ring[q] = w[k]; ring[q + 1] = w[LB + k] }
    cur = s
    os_unfair_lock_lock(&lk); wr = w0 + LB; os_unfair_lock_unlock(&lk) }
  /** frames for the headphones, at THEIR rate; l/r written every `stride` */
  func pull(_ l: UnsafeMutablePointer<Float>, _ r: UnsafeMutablePointer<Float>, _ stride: Int, _ frames: Int, _ outRate: Double) {
    os_unfair_lock_lock(&lk); let have = wr; os_unfair_lock_unlock(&lk)
    let base = 48000 / outRate, target = 1536 + 1.5 * Double(frames) * base + extra, full = Double(have) - rd
    if primed && full > target + 9600 { primed = false; jumps += 1 }
    if !primed { if Double(have) < target + 64 || (have == lastHave) { for i in 0..<frames { l[i * stride] = 0; r[i * stride] = 0 }; lastHave = have; return }
      primed = true; rd = Double(have) - target; avg = target }
    lastHave = have; clean += Double(frames) / outRate; if extra > 0 && clean > 120 { clean = 0; extra = max(0, extra - 240) }
    avg += ((Double(have) - rd) - avg) * 0.02; adj = max(-0.0015, min(0.0015, (avg - target) / target * 0.002)); fillMs = avg / 48
    let step = still ? base : base * (1 + adj)
    for i in 0..<frames { let ip = Int(rd)
      if ip + 17 >= have { primed = false; ranDry(); for j in i..<frames { l[j * stride] = 0; r[j * stride] = 0 }; return }
      let f = Float((rd - Double(ip)) * 256), p = Int(f), u = f - Float(p), a = tab + p * 32, b = a + 32; var x: Float = 0, y: Float = 0
      for k in 0..<32 { let c = a[k] + u * (b[k] - a[k]), q = ((ip + k - 15) & (Self.RN - 1)) * 2; x += c * ring[q]; y += c * ring[q + 1] }
      l[i * stride] = x; r[i * stride] = y; if abs(x) > outPk[0] { outPk[0] = abs(x) }; if abs(y) > outPk[1] { outPk[1] = abs(y) }
      rd += step } }
  var vol: Float = 1; private var volNow: Float = 1, volDNow: Float = 1   // ★ the panel's Volume
  private var lastHave = 0; var still = false   // still: the test's fixed resampler
}

/** ★ 12-27 THE ROOM FILE (Stuart: "get that running in the menu bar"): what Steer's "Send to VibeSurround" writes and VibeSurround plays — the filters BEFORE
 *  the bass and highs sliders, which the player adds itself. */
struct RoomFile: Codable {
  struct Side: Codable { var fir: Data, tail: TailSet?, lv: [Float]
    func spectra(_ bass: Double, _ highs: Double, clear cl: Bool, away: Double = 0, up: Bool = false) -> LiveSpectra {
      let f = fir.withUnsafeBytes { Array($0.bindMemory(to: Float.self)) }, sh = { (x: [Float]) in LiveSpectra.shelf(LiveSpectra.shelf(cl ? LiveSpectra.clear(x) : up ? LiveSpectra.clearUp(x) : x, 100, bass, high: false), 2400, highs, high: true) }
      let s = LiveSpectra(LiveSpectra.away(LiveSpectra.phantoms((0..<f.count / LNF).map { sh(Array(f[$0 * LNF..<($0 + 1) * LNF])) }, sh), away)); s.lv = lv
      if var t = tail { if t.g != 0 && (cl || bass != 0 || highs != 0) { t.ex = sh(t.ex + [Float](repeating: 0, count: max(0, min(512, LiveTail.XN - t.ex.count)))) }; s.tail = t }; return s } }
  var v = 1, made: Date, about: String, sur: Side, st: Side, up: [UpFeed], foldC: Bool
  var steady: Bool, strict: Float, spread: Float, spreadH: Float, doubled: Bool
  var vol: Double, stereoUp: Bool, big: Bool, bass: Double, highs: Double, sbass: Double, solid: Bool?, away: Double?, room: [Float]?, shighs: Double?
  func statics() { if let r = room { LiveSpectra.room = r }; VibeUpmix51.steadyHeights = steady; VibeUpmix51.heightStrict = strict; VibeUpmix51.spreadMax = spread; VibeUpmix51.spreadMaxH = spreadH; VibeUpmix51.doubled = doubled }
  static var url: URL { FileManager.default.homeDirectoryForCurrentUser.appendingPathComponent("Library/Application Support/VibeSurround/Room.vibesurround") }
  static func read(_ u: URL) -> RoomFile? { (try? Data(contentsOf: u)).flatMap { try? PropertyListDecoder().decode(RoomFile.self, from: $0) } }
  func write(_ u: URL) throws { try FileManager.default.createDirectory(at: u.deletingLastPathComponent(), withIntermediateDirectories: true); let e = PropertyListEncoder(); e.outputFormat = .binary; try e.encode(self).write(to: u, options: .atomic) }
}
let VS_ROOM = Notification.Name("net.vibesdr.vibesurround.room"), VS_YIELD = Notification.Name("net.vibesdr.vibesurround.yield"), VS_BACK = Notification.Name("net.vibesdr.vibesurround.back")

/* ★★★ 12-27 THE MAC'S VOLUME = THE HEADPHONES' (Stuart: "the volume control on the mac controls an intermediate volume not the airpods"): the keys move our card's volume, which the
 * driver multiplies in; the headphones stood at 64 % underneath. Now the two follow each other, and what the card took off is put back (32-bit float: nothing is lost), so the
 * sound reaches the headphones whole. Only when the headphones HAVE a volume the Mac can set; else the card's own works as before. */
final class VolumeLink { private var card = AudioObjectID(0), out = AudioObjectID(0), core: LiveCore?, blocks = [(AudioObjectID, AudioObjectPropertyAddress, AudioObjectPropertyListenerBlock)](), last: Float = -1; private(set) var linked = false
  static let VOL = AudioObjectPropertySelector(0x766d_7663)   // 'vmvc': the one the sound menu moves
  private func vol(_ o: AudioObjectID) -> Float? { CA.get(o, Self.VOL, Float32(0), kAudioObjectPropertyScopeOutput) }
  private func mute(_ o: AudioObjectID) -> UInt32 { CA.get(o, kAudioDevicePropertyMute, UInt32(0), kAudioObjectPropertyScopeOutput) ?? 0 }
  func start(_ c: AudioObjectID, _ o: AudioObjectID, _ k: LiveCore) { stop(); card = c; out = o; core = k; let sc = kAudioObjectPropertyScopeOutput
    guard UserDefaults.standard.object(forKey: "volLink") as? Bool ?? true else { return }   // tried on the real card 12-27: keys, crown, mute, zero
    guard CA.settable(o, Self.VOL, sc), CA.settable(c, Self.VOL, sc), let v = vol(o) else { return }
    linked = true; CA.set(c, Self.VOL, v, sc); CA.set(c, kAudioDevicePropertyMute, mute(o), sc); last = v; whole()   // the card takes the headphones' volume, never the other way: no jump
    for x in [c, o] { for s in [Self.VOL, kAudioDevicePropertyMute] { var a = CA.addr(s, sc); let b: AudioObjectPropertyListenerBlock = { [weak self] _, _ in self?.moved(x, s) }
      if AudioObjectAddPropertyListenerBlock(x, &a, DispatchQueue.main, b) == noErr { blocks.append((x, a, b)) } } } }
  private func moved(_ x: AudioObjectID, _ s: AudioObjectPropertySelector) { guard linked else { return }; let y = x == card ? out : card, sc = kAudioObjectPropertyScopeOutput
    if s == Self.VOL { guard let v = vol(x) else { return }; if abs(v - last) > 0.004 { last = v; if let w = vol(y), abs(w - v) > 0.004 { CA.set(y, Self.VOL, v, sc) } }; whole() }
    else if mute(x) != mute(y) { CA.set(y, kAudioDevicePropertyMute, mute(x), sc) } }
  private func whole() { let dB = CA.get(card, kAudioDevicePropertyVolumeDecibels, Float32(0), kAudioObjectPropertyScopeOutput) ?? 0; core?.inGain = dB <= -63.9 ? 0 : powf(10, -min(0, dB) / 20) }
  func stop() { for (o, a, b) in blocks { var a = a; AudioObjectRemovePropertyListenerBlock(o, &a, DispatchQueue.main, b) }; blocks = []; linked = false; core?.inGain = 1 } }
