/* ★★★ 12-27 SOLID POSITIONS (Stuart, Daft Punk "Touch", the trumpeter: at home "genuinely in the room stood in front and to the right of the TV", in ours "almost above
 * the right side of my head between my eye and ear" — while the picture's dots stand where he expects him). A sound mixed between two speakers of the same side reaches
 * the near ear twice, a fraction of a millisecond apart: measured, −11 dB at 6.3 kHz against one speaker there, and a notch there is how an ear hears HEIGHT.
 * So what two neighbours SHARE is taken out of both and played by ONE speaker between them; what differs stays. Real surround only. */
import Foundation
import Accelerate

let XCH = 6, TCH = LCH + XCH   // the speakers between: L–Ls, R–Rs, Ls–Lb, Rs–Rb, Ltf–Ltr, Rtf–Rtr
let SOLID_PAIRS: [(a: Int, b: Int, m: Int)] = [(0, 4, 12), (1, 5, 13), (4, 6, 14), (5, 7, 15), (8, 10, 16), (9, 11, 17)]
final class Solid { static var N: Int { GAME ? 512 : 1024 }; static var H: Int { N / 4 }; static var B: Int { N / 2 }; static var late: Int { N - H }   // game mode: half the window, half the wait
  private let keep: Float = GAME ? 0.927362 : 0.86, slew: Float = GAME ? 0.116824 : 0.22, lg: vDSP_Length = GAME ? 9 : 10, wide = GAME ? 12 : 24, near = GAME ? 4 : 8   // the same times and widths at half the hop
  private let inp = buf(LCH * N), acc = buf(TCH * N), re = buf(TCH * B), im = buf(TCH * B), t = buf(N), win = buf(N), dl = buf(2 * (N + LB)), pw = buf(28 * B), out = buf(TCH * LB), ps = buf(B + 1)
  private let fs = vDSP_create_fftsetup(10, FFTRadix(kFFTRadix2))!, chs = [0, 1, 4, 5, 6, 7, 8, 9, 10, 11]
  init() { for i in 0..<Self.N { win[i] = sqrtf(0.5 - 0.5 * cosf(2 * .pi * Float(i) / Float(Self.N))) } }
  deinit { for p in [inp, acc, re, im, t, win, dl, pw, out, ps, tp, dr] { p.deallocate() }; vDSP_destroy_fftsetup(fs) }
  func reset() { memset(inp, 0, LCH * Self.N * 4); memset(acc, 0, TCH * Self.N * 4); memset(dl, 0, 2 * (Self.N + LB) * 4); memset(pw, 0, 28 * Self.B * 4) }
  /** 512 samples of the twelve channels (h, stride n) → `o`: eighteen channels, `late` samples later */
  func block(_ h: UnsafePointer<Float>, _ n: Int) -> UnsafePointer<Float> { let N = Self.N, H = Self.H
    for (q, c) in [2, 3].enumerated() { let d = dl + q * (N + LB); memmove(d, d + LB, N * 4); memcpy(d + N, h + c * n, LB * 4); memcpy(out + c * LB, d + N - Self.late, LB * 4) }   // the centre and the sub: only as late as the rest
    for s in 0..<LB / H { for c in chs { let x = inp + c * N; memmove(x, x + H, (N - H) * 4); memcpy(x + N - H, h + c * n + s * H, H * 4) }; frame()
      for c in 0..<TCH where c != 2 && c != 3 { let a = acc + c * N; memcpy(out + c * LB + s * H, a, H * 4); memmove(a, a + H, (N - H) * 4); memset(a + N - H, 0, H * 4) } }
    return UnsafePointer(out) }
  private func smooth(_ x: UnsafeMutablePointer<Float>) { let B = Self.B; ps[0] = 0; for k in 0..<B { ps[k + 1] = ps[k] + x[k] }   // over about a third of an ear's band
    for k in 0..<B { let w = 1 + k / wide, lo = max(0, k - w), hi = min(B - 1, k + w); x[k] = (ps[hi + 1] - ps[lo]) / Float(hi + 1 - lo) } }
  private let tp = buf(5 * 512)
  private func frame() { let N = Self.N, B = Self.B, n = vDSP_Length(B)
    for c in chs { vDSP_vmul(inp + c * N, 1, win, 1, t, 1, vDSP_Length(N)); var z = DSPSplitComplex(realp: re + c * B, imagp: im + c * B)
      t.withMemoryRebound(to: DSPComplex.self, capacity: B) { vDSP_ctoz($0, 2, &z, 1, n) }; vDSP_fft_zrip(fs, &z, 1, lg, FFTDirection(kFFTDirection_Forward)) }
    wall(0, 4, 6, 12, 14, pw); wall(1, 5, 7, 13, 15, pw + 11 * B); tops(8, 10, 16, pw + 22 * B); tops(9, 11, 17, pw + 25 * B)
    var sc: Float = 1 / Float(2 * N) / 2   // zrip there and back = 2N; sine² at a quarter hop sums to 2
    for c in 0..<TCH where c != 2 && c != 3 { var z = DSPSplitComplex(realp: re + c * B, imagp: im + c * B); vDSP_fft_zrip(fs, &z, 1, lg, FFTDirection(kFFTDirection_Inverse))
      t.withMemoryRebound(to: DSPComplex.self, capacity: B) { vDSP_ztoc(&z, 1, $0, 2, n) }; vDSP_vmul(t, 1, win, 1, t, 1, vDSP_Length(N)); vDSP_vsma(t, 1, &sc, acc + c * N, 1, acc + c * N, 1, vDSP_Length(N)) } }
  @inline(__always) private func soft(_ x: Float) -> Float { let v = min(1, max(0, x)); return v * v * (3 - 2 * v) }
  /** ★★★ 12-27 A WHOLE SIDE WALL AT ONCE — "Touch", recorded at the card: the trumpeter is in R, Rs AND Rb together (Rs +23 dB, Rb +13, R +5 as he plays; Rs–Rb 0.97 alike),
   *  not in C. Every neighbour on a wall shares with the SIDE speaker, so it is the reference: what F and B hold of it (a, b) is his; the rest of them is not touched.
   *  He is then played from the power-weighted PLACE of the three (his room: the picture's own rule), by ONE of five spots: 45 67 90 112 135°. */
  private func wall(_ F: Int, _ S: Int, _ K: Int, _ m1: Int, _ m2: Int, _ q: UnsafeMutablePointer<Float>) { let B = Self.B
    let fr = re + F * B, fi = im + F * B, sr = re + S * B, si = im + S * B, br = re + K * B, bi = im + K * B, xr = re + m1 * B, xi = im + m1 * B, yr = re + m2 * B, yi = im + m2 * B, r = keep, u = 1 - r
    for k in 0..<B { q[k] = r * q[k] + u * (fr[k] * fr[k] + fi[k] * fi[k]); q[B + k] = r * q[B + k] + u * (sr[k] * sr[k] + si[k] * si[k]); q[2 * B + k] = r * q[2 * B + k] + u * (br[k] * br[k] + bi[k] * bi[k])
      q[3 * B + k] = r * q[3 * B + k] + u * (fr[k] * sr[k] + fi[k] * si[k]); q[4 * B + k] = r * q[4 * B + k] + u * (br[k] * sr[k] + bi[k] * si[k]) }
    memcpy(tp, q, 5 * B * 4); for i in 0..<5 { smooth(tp + i * B) }
    let wt = q + 5 * B, G = dr, A = dr + B, Q = dr + 2 * B, U = dr + 3 * B, V = dr + 4 * B, Z = dr + 5 * B
    for k in 0..<B { let ps = tp[B + k] + 1e-20, cf = tp[3 * B + k] / sqrtf(tp[k] * ps + 1e-20), cb = tp[4 * B + k] / sqrtf(tp[2 * B + k] * ps + 1e-20)
      G[k] = max(soft((cf - 0.5) / 0.25), soft((cb - 0.5) / 0.25)); let a = min(8, max(0, tp[3 * B + k] / ps)) * soft((cf - 0.35) / 0.3), b = min(8, max(0, tp[4 * B + k] / ps)) * soft((cb - 0.35) / 0.3)
      A[k] = a; Q[k] = b; let w = G[k] * tp[B + k]; U[k] = w * a * a; V[k] = w * b * b; Z[k] = w }
    for x in [U, V, Z] { ps[0] = 0; for k in 0..<B { ps[k + 1] = ps[k] + x[k] }; for k in 0..<B { let lo = k / 2, hi = min(B - 1, k * 2 + near); x[k] = ps[hi + 1] - ps[lo] } }   // ONE place for the whole sound: an octave each way
    for k in 0..<B { let g = G[k], a = A[k], b = Q[k], t = 1 + a * a + b * b
      let x = 2.13 * U[k] + 2.0 * Z[k] + 1.34 * V[k], z = 2.15 * U[k] - 1.34 * V[k], an = atan2f(x, z) * 57.29578, d = Z[k] > 1e-12 ? min(4, max(0, (an - 45 - Self.forward * min(1, max(0, (100 - an) / 20))) / 22.5)) : 1
      let at = q + 10 * B; if abs(d - at[k]) > 0.65 { at[k] = d.rounded() }   // stays at its spot until it has clearly left it
      var n: Float = 0; for i in 0..<5 { let v = wt + i * B; v[k] += slew * ((Float(i) == at[k] ? 1 : 0) - v[k]); n += v[k] * v[k] }
      let R = sr[k], I = si[k], m = g * sqrtf(t / max(1e-6, n)) * powf((1 + a + b) / sqrtf(t), wallSum[k]), w0 = m * wt[k] - g * a, w1 = m * wt[B + k], w2 = 1 - g + m * wt[2 * B + k], w3 = m * wt[3 * B + k], w4 = m * wt[4 * B + k] - g * b
      fr[k] += w0 * R; fi[k] += w0 * I; xr[k] = w1 * R; xi[k] = w1 * I; sr[k] = w2 * R; si[k] = w2 * I; yr[k] = w3 * R; yi[k] = w3 * I; br[k] += w4 * R; bi[k] += w4 * I } }
  /** his trumpeter works out at 79°, half way between two spots; he hears him at home IN FRONT and to the right: ties go forward — in front of him only: "what goes around" was pulled from behind to the side */
  static let forward: Float = 12
  /** ★★★ 12-27 THE WEIGHT (Stuart: "kills the guitar riffs of sweet child of mine"): speakers playing the SAME sound add as amplitudes, +3 dB for two up to where the ear hears them apart
   *  (measured in his room: ~2.5 kHz along a wall, ~7 kHz overhead). One spot has to be that much louder. */
  private static func fade(_ from: Float, _ to: Float) -> [Float] { var v = [Float](repeating: 0, count: 512); for k in 0..<512 { v[k] = max(0, min(1, (to - Float(k) * (GAME ? 93.75 : 46.875)) / (to - from))) }; return v }   // one function: as two closures on one line the compiler gave both the first one's figures
  private let wallSum = Solid.fade(1400, 3600)
  private let topSum = Solid.fade(6000, 9500)
  private let dr = buf(6 * 512)
  /** the ceiling: a front and a rear top, and one between */
  private func tops(_ F: Int, _ K: Int, _ m: Int, _ q: UnsafeMutablePointer<Float>) { let B = Self.B, fr = re + F * B, fi = im + F * B, br = re + K * B, bi = im + K * B, xr = re + m * B, xi = im + m * B, r = keep, u = 1 - r
    for k in 0..<B { q[k] = r * q[k] + u * (fr[k] * fr[k] + fi[k] * fi[k]); q[B + k] = r * q[B + k] + u * (br[k] * br[k] + bi[k] * bi[k]); q[2 * B + k] = r * q[2 * B + k] + u * (fr[k] * br[k] + fi[k] * bi[k]) }
    memcpy(tp, q, 3 * B * 4); for i in 0..<3 { smooth(tp + i * B) }
    for k in 0..<B { let a = tp[k], b = tp[B + k], g = soft((tp[2 * B + k] / sqrtf(a * b + 1e-20) - 0.6) / 0.3), s = 1 / (a + b + 1e-20), c = sqrtf(a * s), d = sqrtf(b * s), R = c * fr[k] + d * br[k], I = c * fi[k] + d * bi[k]
      let e = g * (max(0, c * c - d * d) - c), h = g * (max(0, d * d - c * c) - d), w = powf(max(1, c + d), topSum[k]), n = g * 2 * c * d * w; let e2 = e + g * max(0, c * c - d * d) * (w - 1), h2 = h + g * max(0, d * d - c * c) * (w - 1); fr[k] += e2 * R; fi[k] += e2 * I; br[k] += h2 * R; bi[k] += h2 * I; xr[k] = n * R; xi[k] = n * I } }
}
/* ★★★ 12-27 DISTANCE (Stuart on 0.9: "I can hear him shift… still in my head"; Apple with head tracking the same: "right ear locked"). Measured in his room: the direct sound
 * is 14 dB over all the walls together at the near ear — a speaker at arm's length. This moves the speakers BETWEEN away from him: less direct sound, more of the walls,
 * the same power. Only what Solid positions gathers goes through them, so the centre's voices stay dry. */
extension LiveSpectra {
  /** ★★ 12-27 (Stuart: "it is moving him into the left but the left needs phasing done to it to give me the distance feel"): the far ear had next to
   *  nothing between his direct sound and one bare bounce off the far wall. A real room fills that, and from ~600 Hz up differently in each ear. So each ear's walls go through its OWN scatter: random taps over 14 ms, dying away, no bass. */
  static var cg: Float = 0.35   // the corners' level
  static let _env: Void = { if let v = ProcessInfo.processInfo.environment["VS_AIR"], let d = Double(v) { topAir = d } }()
  static func low(_ x: [Float]) -> [Float] { var o = x; for _ in 0..<2 { var z: Float = 0; for i in 0..<o.count { z += 0.064 * (o[i] - z); o[i] = z }; z = 0; for i in stride(from: o.count - 1, through: 0, by: -1) { z += 0.064 * (o[i] - z); o[i] = z } }; return o }
  static func scatter(_ x: [Float], _ ear: Int, _ ch: Int) -> [Float] { let n = x.count; var lo = x, y = [Float](repeating: 0, count: n)
    for _ in 0..<2 { var z: Float = 0; for i in 0..<n { z += 0.064 * (lo[i] - z); lo[i] = z }; z = 0; for i in stride(from: n - 1, through: 0, by: -1) { z += 0.064 * (lo[i] - z); lo[i] = z } }   // there and back: no phase of its own, ~350 Hz
    var s = UInt32(truncatingIfNeeded: 977 + ear * 7919 + (ch / 2) * 104729); func rnd() -> Float { s = s &* 1664525 &+ 1013904223; return Float(s >> 8) / 16777216 }
    let hi = zip(x, lo).map { $0 - $1 }; var e0: Float = 0, e1: Float = 0
    for k in 0..<48 { let at = Int((Float(k) + rnd()) * 14), g = (rnd() < 0.5 ? -1 : 1) * expf(-Float(at) / 240); for i in at..<n { y[i] += g * hi[i - at] } }
    for i in 0..<n { e0 += hi[i] * hi[i]; e1 += y[i] * y[i] }; let g = sqrtf(e0 / (e1 + 1e-20)); return (0..<n).map { lo[$0] + g * y[$0] } }
  /** ★★★ 12-27 THE CORNERS (Stuart: "wouldnt the rear left also get some reverb/reflection which needs to be phased and time aligned"): the room only had one bounce per wall, so
   *  nothing of a sound at the front right ever came from the rear left. Every path of two or three bounces, from its own direction (the nearest speaker's direct sound,
   *  both ears), at its own time and distance, 3 dB a bounce. `room` = width, depth, height, seat from the back wall, from the left wall, ear height. */
  static var room: [Float] = [4.5, 4.5, 2.5, 1.4, 2.25, 1.1]
  static func corners(_ D: [[Float]], _ on: [Int], _ c: Int, _ his: Bool) -> [[Float]] { let n = D[0].count; var y = [[Float]](repeating: [Float](repeating: 0, count: n), count: 2)
    func v(_ az: Float, _ el: Float) -> (Float, Float, Float) { let a = az * .pi / 180, e = el * .pi / 180; return (sin(a) * cos(e), sin(e), cos(a) * cos(e)) }
    let dirs: [(Int, (Float, Float, Float))] = [(2, v(0, 0)), (0, v(-45, 0)), (1, v(45, 0)), (4, v(-90, 0)), (5, v(90, 0)), (6, v(-135, 0)), (7, v(135, 0)), (8, v(-45, 45)), (9, v(45, 45)), (10, v(-135, 45)), (11, v(135, 45)),
      (12, v(-67.5, 0)), (13, v(67.5, 0)), (14, v(-112.5, 0)), (15, v(112.5, 0)), (16, v(-90, 45)), (17, v(90, 45))]
    guard room.count == 6, let me = dirs.first(where: { $0.0 == c })?.1 else { return y }; let lounge = his && c < 16, room: [Float] = lounge ? [6.4, 5.2, 2.5, 0.7, 3.2, 1.0] : Self.room   // the lounge's phantoms stand in the lounge (Live.swift loungeRoom)
    let sx: Float = c % 2 == 0 ? -3 : 3, d0: Float = lounge ? 5.28 : c < 14 ? 2.5 : 1.95, q = lounge ? (sx, 0, 4.35) : (me.0 * d0, me.1 * d0, me.2 * d0)
    let lo = (-room[4], -room[5], -room[3]), hi = (room[0] - room[4], room[2] - room[5], room[1] - room[3])
    func img(_ x: Float, _ a: Float, _ b: Float) -> [(Float, Int)] { [(x, 0), (2 * b - x, 1), (2 * a - x, 1), (2 * (b - a) + x, 2), (x - 2 * (b - a), 2)] }
    for X in img(q.0, lo.0, hi.0) { for Y in img(q.1, lo.1, hi.1) { for Z in img(q.2, lo.2, hi.2) { let k = X.1 + Y.1 + Z.1; guard k == 2 || k == 3 else { continue }
      let d = sqrtf(X.0 * X.0 + Y.0 * Y.0 + Z.0 * Z.0), at = Int((d - d0) / 343 * 48000), g = d0 / d * powf(10, -3 * Float(k) / 20)
      let s = dirs.max { $0.1.0 * X.0 + $0.1.1 * Y.0 + $0.1.2 * Z.0 < $1.1.0 * X.0 + $1.1.1 * Y.0 + $1.1.2 * Z.0 }!.0, o = min(on[c * 2], on[c * 2 + 1]) - min(on[s * 2], on[s * 2 + 1]) + at
      for e in 0..<2 { let h = D[s * 2 + e]; for i in max(0, -o)..<min(n, on[s * 2 + e] + 140) where i + o < n { y[e][i + o] += g * h[i] } } } } }
    return y }
  static func away(_ fd: ([[Float]], [[Float]]), _ dB: Double) -> [[Float]] { fd.0.count == TCH * 2 ? sameTone(moved(fd, dB)) : fd.0 }
  /** ★★★ 12-27 (Stuart: "solid positions kills the guitar riffs of sweet child of mine"): the bounces 1–2 ms behind cancelled 6–8 dB at 1 kHz. Each spot between now has, in every
   *  third of an octave from 250 Hz up, the energy (both ears) of the real speakers it stands in for: the place changes, the instrument does not. Minimum phase: nothing comes early. */
  static func sameTone(_ f: [[Float]]) -> [[Float]] { var o = f; let n = LNF, h = n / 2, S = vDSP_DFT_zop_CreateSetup(nil, vDSP_Length(n), .FORWARD)!, I = vDSP_DFT_zop_CreateSetup(nil, vDSP_Length(n), .INVERSE)!; defer { vDSP_DFT_DestroySetup(S); vDSP_DFT_DestroySetup(I) }
    let zero = [Float](repeating: 0, count: n); func ft(_ d: OpaquePointer, _ a: [Float], _ b: [Float]) -> ([Float], [Float]) { var x = zero, y = zero; vDSP_DFT_Execute(d, a, b, &x, &y); return (x, y) }
    func third(_ ch: Int) -> [Float] { var p = [Float](repeating: 0, count: h + 2); for e in 0..<2 { let (a, b) = ft(S, f[ch * 2 + e], zero); for k in 0...h { p[k + 1] += a[k] * a[k] + b[k] * b[k] } }; for k in 1...h + 1 { p[k] += p[k - 1] }
      return (0...h).map { k in let lo = Int(Float(k) * 0.891), hi = min(h, Int(Float(k) * 1.122) + 1); return (p[hi + 1] - p[lo]) / Float(hi + 1 - lo) } }
    for q in SOLID_PAIRS { let a = third(q.a), b = third(q.b), x = third(q.m), top = 14000 * n / 48000
      var g = (0...h).map { k -> Float in let j = min(k, top), v = 0.5 * log((0.5 * (a[j] + b[j]) + 1e-20) / (x[j] + 1e-20)), F = Float(k) * 48000 / Float(n); return max(-1.15, min(1.15, v)) * min(1, max(0, (F - 180) / 120)) }   // ±10 dB
      g += (1..<h).reversed().map { g[$0] }; var c = ft(I, g, zero).0.map { $0 / Float(n) }; for i in 1..<h { c[i] *= 2 }; for i in h + 1..<n { c[i] = 0 }   // the cepstrum folded: minimum phase
      let (lr, li) = ft(S, c, zero); for e in 0..<2 { let (a, b) = ft(S, f[q.m * 2 + e], zero); var u = zero, v = zero; for k in 0..<n { let m = exp(lr[k]), cs = m * cos(li[k]), sn = m * sin(li[k]); u[k] = a[k] * cs - b[k] * sn; v[k] = a[k] * sn + b[k] * cs }; o[q.m * 2 + e] = ft(I, u, v).0.map { $0 / Float(n) } } }
    return o }
  private static func moved(_ fd: ([[Float]], [[Float]]), _ dB: Double) -> [[Float]] { let (f0, dry) = fd; guard dB > 0, f0.count == TCH * 2 else { return f0 }; let lows = f0.map(low), f = zip(f0, lows).map { zip($0, $1).map { $0 - $1 } }; var o = f0   // only above the bass
    let m = min(1, Float(dB) / 6), k = 1 / sqrtf(m * m + (1 - m) * (1 - m)), r = powf(10, Float(dB) / 20)   // the scatter comes in over the slider's first third
    func en(_ x: [Float]) -> Float { var s: Float = 0; for i in 1..<x.count { let p = x[i] - 0.9 * x[i - 1]; s += p * p }; return s }   // weighed above the bass
    let ons = f.map { x -> Int in let pk = x.map(abs).max() ?? 0; return x.firstIndex { abs($0) > 0.25 * pk } ?? 0 }
    let dir = (0..<f.count).map { h -> [Float] in let x = f[h]; return (0..<x.count).map { x[$0] * (1 - min(1, max(0, Float($0 - ons[h] - 108) / 24))) } }
    for c in LCH..<TCH { var D = [[Float]](), E = [[Float]](), L = [[Float]]()
      for e in 0..<2 { let x = f[c * 2 + e], pk = x.map(abs).max() ?? 0, on = x.firstIndex { abs($0) > 0.25 * pk } ?? 0; var a = x, b = x, l = x
        for i in 0..<x.count { let g = min(1, max(0, Float(i - on - 108) / 24)), h = min(1, max(0, Float(i - on - 360) / 48)); a[i] *= 1 - g; b[i] *= g * (1 - h); l[i] *= h }   // 2.3 ms: before the first wall; 7.5 ms: the wall across the room
        if (c - LCH) * 2 + e < dry.count { let y = dry[(c - LCH) * 2 + e]; a = y; for i in 0..<x.count { let w = x[i] - y[i], h = min(1, max(0, Float(i - on - 360) / 48)); b[i] = w * (1 - h); l[i] = w * h } }   // exactly: with the walls less without
        D.append(a); E.append(b); L.append(l) }
      // ★ the far wall's bounce stands alone in the far ear, 12 ms late and as loud as he is there: turned up it was "him reverbing into the left". It is never turned up; what comes before it, in both ears, is
      let W = (0..<2).map { e -> [Float] in let q = scatter(zip(E[e], E[1 - e]).map { $0 + 0.5 * $1 }, e, c), m = dry.isEmpty || c >= 16 ? m : 0.5 * m, k = 1 / sqrtf(m * m + (1 - m) * (1 - m)); return zip(E[e], q).map { k * ((1 - m) * $0 + m * $1) } }   // his lounge's floor, ceiling and walls keep their own directions: half scatter
      let F = (0..<2).map { e -> [Float] in let q = scatter(L[e], e, c); return zip(L[e], q).map { k * ((1 - m) * $0 + m * $1) } }
      let X = corners(dir, ons, c, !dry.isEmpty).map { x -> [Float] in let l = low(x); return zip(x, l).map { m * cg * sqrtf(r) * ($0 - $1) } }   // no bass: the sub and the room's own have it
      let all = en(f[c * 2]) + en(f[c * 2 + 1]), ed = en(D[0]) + en(D[1]) + en(F[0]) + en(F[1]) + en(X[0]) + en(X[1]), ew = en(W[0]) + en(W[1]), gd = sqrtf(all / (ed + r * r * ew + 1e-20)), gw = gd * r
      for e in 0..<2 { o[c * 2 + e] = (0..<D[e].count).map { gd * (D[e][$0] + F[e][$0] + X[e][$0]) + gw * W[e][$0] + lows[c * 2 + e][$0] } } }
    return o } }
/* ★★★ 12-27 HIS LOUNGE'S OWN PHANTOM IN THE 7.1.4 (Stuart in "My lounge": "oh there he is, not fully out of my head but more to the just right of centre"; and "this room must
 * only be for testing"). At home a sound on the right wall is made by the front right (34°, 5.4 m) and the rear right (nearly straight behind him, 1 m up) together: both ears
 * get him. So the speakers BETWEEN play what those two make; the twelve real ones stay the tuned room. The left is the right mirrored (his left rear stands elsewhere). */
extension LiveSpectra {
  static let spots = load("Lounge", ""), spotsDry = load("LoungeDry", ".dry")   // ★ with its walls, and the direct sound alone: floor and ceiling come 1–2 ms after him, no time split can part them
  private static func load(_ name: String, _ ext: String) -> [[Float]] { let b = Bundle.main; var u = b.url(forResource: name, withExtension: "vibesurround") ?? b.bundleURL.deletingLastPathComponent().appendingPathComponent(name + ".vibesurround")   // the Settings app lives beside it
    if let e = ProcessInfo.processInfo.environment["VS_LOUNGE"] { u = URL(fileURLWithPath: e + ext) }
    guard let f = RoomFile.read(u) else { return [] }; let x = f.sur.fir.withUnsafeBytes { Array($0.bindMemory(to: Float.self)) }
    func mix(_ a: Float, _ k: Float, _ e: Int) -> [Float] { (0..<LNF).map { a * x[(2 + e) * LNF + $0] + k * x[(14 + e) * LNF + $0] } }   // R and Rb
    let p = [(1.497, 1.357), (0.707, 1.357)].map { g in [mix(Float(g.0), Float(g.1), 0), mix(Float(g.0), Float(g.1), 1)] }   // the trumpeter's own mix, folded as his receiver would; and further back
    return [p[0][1], p[0][0], p[0][0], p[0][1], p[1][1], p[1][0], p[1][0], p[1][1]] }   // L67 R67 L112 R112, left ear then right
  static var trim: Float = 1   // −2.5 dB (Stuart: "he is also louder"): as loud as the tuned room's three speakers make him
  /** `tone` = whatever the room's own filters went through */
  /** ★ 12-27 (Stuart: "it wants the highs back on what goes around"): the overhead spots stood 2–6 dB under the pairs they replace from 3 to 8 kHz */
  static var topAir: Double = 0   // 1.6 had 3: sameTone does it now
  static func phantoms(_ f: [[Float]], _ tone: ([Float]) -> [Float]) -> ([[Float]], [[Float]]) { _ = _env; guard f.count == TCH * 2, spots.count == 8 else { return (f, []) }; var o = f, dry = [[Float]]()
    func en(_ x: [Float]) -> Float { var s: Float = 0; for i in 1..<x.count { let p = x[i] - 0.9 * x[i - 1]; s += p * p }; return s }
    for h in 32..<36 where topAir != 0 { o[h] = shelf(f[h], 2600, topAir, high: true) }
    for k in 0..<4 { let h = (LCH + k) * 2, hi = { (x: [Float]) -> [Float] in zip(x, low(x)).map { $0 - $1 } }, a = hi(tone(spots[k * 2])), b = hi(tone(spots[k * 2 + 1])), g = trim * sqrtf((en(hi(f[h])) + en(hi(f[h + 1]))) / (en(a) + en(b) + 1e-20))
      o[h] = zip(low(f[h]), a).map { $0 + g * $1 }; o[h + 1] = zip(low(f[h + 1]), b).map { $0 + g * $1 }   // the bass stays the tuned room's
      if spotsDry.count == 8 { for e in 0..<2 { dry.append(hi(tone(spotsDry[k * 2 + e])).map { $0 * g }) } } }
    return (o, dry) } }
