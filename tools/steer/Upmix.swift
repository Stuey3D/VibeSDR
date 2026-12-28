import Foundation
import Accelerate
final class VibeUpmix51 {
  static let N = 2048, H = 512, B = N / 2 + 1
  let height: Bool
  /** ★★ 12-22 5.1.2 (Stuart: "5.1.2 its what both of my home systems are and what I'd argue is the majority of home systems")
   *  — 8 channels, which HDMI carries as plain PCM, so the heights reach a receiver's ceiling / up-firing pair. */
  let top2: Bool
  var channels: Int { top2 ? 8 : (height ? 12 : 6) }
  private let log2n = vDSP_Length(11)
  private let fft: FFTSetup
  private var win = [Float](repeating: 0, count: VibeUpmix51.N)
  private var inL = [Float](repeating: 0, count: VibeUpmix51.N), inR = [Float](repeating: 0, count: VibeUpmix51.N)
  private var fill = 0
  private static let nSpec = 8           // L R C LFE Ls Rs TopL TopR (spectra)
  private var acc = [[Float]](repeating: [Float](repeating: 0, count: VibeUpmix51.N), count: VibeUpmix51.nSpec)
  private var out: [Float] = []        // interleaved, read from `rd`
  private var rd = 0
  private var pll = [Float](repeating: 0, count: B), prr = [Float](repeating: 0, count: B)
  private var plrR = [Float](repeating: 0, count: B), plrI = [Float](repeating: 0, count: B)
  private var smoothStarted = false
  /* ★★ 12-23 BAND-AVERAGED ESTIMATES (headphones / flat): as Dolby's modern upmixer, which judges ~20 bands, not each
   *  23 Hz bin — on thin, parametric-stereo DAB+ neighbouring bins disagree and the image swirls. The time-smoothed
   *  powers and cross-spectrum are averaged over bandERB × ERB(f) around each bin before coherence, similarity and the
   *  Pro Logic sign are read from them; the audio itself is still steered bin by bin. 0 = off. */
  static var bandERB: Float = 2   // ★ 12-23 Stuart, the Verve: "preserving a little more high end" (+0.8 dB at 3–10 kHz)
  private var sbLo = [Int](), sbHi = [Int](), sPL = [Float](), sPR = [Float](), sXR = [Float](), sXI = [Float](), psum = [Double]()
  /* ★★★ 12-23 THE SERVO (Stuart: "that will be the biggest change to the virtual surround") — Pro Logic II's "greatly
   *  enhanced steering … an exceptionally stable sound field" came from servo (negative-feedback) control: fast when the
   *  direction really changes, slow otherwise. Here (headphones / flat): two sets of estimates per bin, FAST (~21 ms) and
   *  SLOW (~210 ms). Each frame the band-averaged coherence and left/right balance of the two are compared; while they
   *  agree the steering reads the slow set (steady), as they part (d 0.1 → 0.3) it moves to the fast set and drags the
   *  slow one with it (a real change is followed at once). */
  static var servo = true
  /* ★★ 12-25 STEADY HEIGHTS (Steer, Stuart on Moonlapse Vertigo 5.0: the cymbals washy, "I'm hearing them moving" — "take the
   *  heights out and its a clean mix"): the heights' share followed the servo, which jumps to its ~21 ms set on every cymbal
   *  hit, so the top end slid between the fronts and the ceiling. Steady: the heights read their own slow (~0.5 s) estimates,
   *  never the fast set, and the fronts give up exactly what the heights take (they gave up amb·hp1k² whatever the strictness —
   *  in diffuse mode far more than went up, and as fast as the mask moved). */
  static var steadyHeights = false
  private var hPL = [Float](), hPR = [Float](), hXR = [Float](), hXI = [Float](), hbPL = [Float](), hbPR = [Float](), hbXR = [Float](), hbXI = [Float](), ambH = [Float]()
  private var hStarted = false
  static var heightStrict: Float = 0.5   // the heights' ambience exponent (0.5 = as the app; Steer's "Height ambience only")
  /** ★★★ 12-28 VOICES STAY OUT OF THE CEILING (Stuart: "how do we stop mono voices reverbing into the height?"): the heights' share is (1−alike)^0.35, so a voice 99 % the same
   *  on both sides still went up at a fifth of its level, 8 ms late and scrambled. On: where the two sides are nearly the same (alike 0.85 → 0.97) the heights and
   *  surrounds get only what the centre has NOT taken. Anything wider is as before. false = exactly as before. */
  static var voicesDown = false
  /** ★★ 12-28 THE WHOLE VOICE IN THE CENTRE (Stuart, centre on, VibeSDR's recordings: "the centre speaker makes the voice seem a little recessed in the mix"): with music under it a
   *  voice's bins are only partly alike, so a share of it stayed in the two fronts and took 2–3 dB off the centre's own at 1–2.5 kHz. From `lo` to `hi` alike the centre takes all of
   *  it, above 200 Hz. Only with a real centre (centreTC > 0): folded, the shares add back to the input anyway. hi 0 = as before; off with Natural voices. */
  static var whole: (lo: Float, hi: Float) = (0.6, 0.85)
  static var spreadMax: Float = 1   // ★ 12-27 the most the SURROUNDS may take of a band (1 = no limit)
  static var spreadMaxH: Float = 1  // ★ 12-27 … and the HEIGHTS (Stuart: "limit the surround spread but still allow the height spread")
  static var oneSidedFix = true
  /* ★ 12-27 A CALM CENTRE (Stuart: "it does sound very crunchy on some songs but the centre being disabled fixes that"): the centre's share of each bin
   *  jumps from frame to frame with the servo. With the centre folded into the fronts those jumps add back to the input exactly; out of its own
   *  speaker they are heard. `centreTC` = seconds the share takes to follow (C + what is left in L and R is still the input). 0 = as before. */
  static var centreTC: Float = 0
  private var gcS = [Float](), gcOn = false
  static var probe: ((UnsafePointer<Float>, UnsafePointer<Float>) -> Void)?   // tests only: the share and |L+R|² per bin
  /* ★★★ 12-27 THE DOUBLED GUITAR (Stuart, Fat Bottomed Girls' riff: "even at 50% that riff sounds spread", "[if] I turn all the
   *  spreads to 0 then that riff returns"): one riff played twice, a take each side — the waveforms differ (so it read as echo) but
   *  the same notes stand in the same places. Per group of bins (200 Hz – 2.5 kHz): how alike the fine detail of the two log
   *  spectra is, counted only where the waveforms do NOT match, ~1.4 s. Score ≥ doubledHi → surround and height spread 0 (as his
   *  sliders), ≤ doubledLo → untouched. The out-of-phase rule is left alone. false = exactly as before. */
  static var doubled = false
  static var doubledLo: Float = 0.44, doubledHi: Float = 0.50, doubledTC: Float = 1.4
  private(set) var dblScore: Float = 0, dblGate: Float = 0, dblWide: Float = 0   // dblWide: the share of the sound that differs left to right
  private var dG = [(Int, Int)](), dS = [[Float]](), dLL = [Float](), dLR = [Float](), dStarted = false
  private func doubledFrame() {
    let B = VibeUpmix51.B
    if dG.isEmpty { let hz = 48000 / Float(VibeUpmix51.N), e1 = Int(2500 / hz); var k = Int(200 / hz)
      while k < e1 { let e = min(e1, k + max(8, k / 6)); if e - k >= 5 { dG.append((k, e)) }; k = e }
      dS = [[Float]](repeating: [Float](repeating: 0, count: 7), count: dG.count); dLL = [Float](repeating: 0, count: B); dLR = dLL }
    let a: Float = dStarted ? Float(VibeUpmix51.H) / 48000 / VibeUpmix51.doubledTC : 1; dStarted = true
    var num: Float = 0, den: Float = 0, tot: Float = 0, wide: Float = 0
    for (g, (s, e)) in dG.enumerated() {
      var pl: Float = 0, pr: Float = 0, cr: Float = 0, ci: Float = 0, mu: Float = 0, mv: Float = 0
      for k in s..<e { pl += w.pl[k]; pr += w.pr[k]; cr += w.xr[k]; ci += w.xi[k] }
      let fl = (pl + pr) / Float(e - s) * 1e-3 + 1e-9   // the floor follows the sound, so a fade or silence is no likeness
      for k in s..<e { dLL[k] = logf(w.pl[k] + fl); dLR[k] = logf(w.pr[k] + fl); mu += dLL[k]; mv += dLR[k] }
      mu /= Float(e - s); mv /= Float(e - s); var A: Float = 0, X: Float = 0, Y: Float = 0
      for k in s..<e { let u = dLL[k] - mu, v = dLR[k] - mv; A += u * v; X += u * u; Y += v * v }
      let n = [pl, pr, cr, ci, A, X, Y]; for j in 0..<7 { dS[g][j] += a * (n[j] - dS[g][j]) }
      let q = dS[g], P = q[0] + q[1], coh = min(1, sqrtf(q[2] * q[2] + q[3] * q[3]) / sqrtf(q[0] * q[1] + 1e-20))
      let W = max(0, 0.6 - coh) * powf(P, 0.3); num += W * q[4] / sqrtf(q[5] * q[6] + 1e-12); den += W; tot += P; wide += (1 - coh) * P }
    dblScore = den > 1e-9 && tot > 1e-3 ? num / den : 0
    dblWide = tot > 1e-3 ? wide / tot : 0
    // mostly-mono songs are out (width), and so is anything TOO alike to be two takes: one sound through an effect (GBWW's tape-stop ending 0.7–0.9)
    let t = min(1, max(0, (dblWide - 0.42) / 0.12)) * min(1, max(0, (0.70 - dblScore) / 0.06)) * min(1, max(0, (dblScore - VibeUpmix51.doubledLo) / (VibeUpmix51.doubledHi - VibeUpmix51.doubledLo)))
    dblGate += (t - dblGate) * min(1, Float(VibeUpmix51.H) / 48000 / 0.3)   // ~0.3 s, so nothing jumps
  }
  private var qPL = [Float](), qPR = [Float](), qXR = [Float](), qXI = [Float](), bPL = [Float](), bPR = [Float](), bXR = [Float](), bXI = [Float]()
  private func bandAvg(_ x: [Float], _ y: inout [Float]) {
    let B = VibeUpmix51.B
    for k in 0..<B { psum[k + 1] = psum[k] + Double(x[k]) }
    for k in 0..<B { let lo = sbLo[k], hi = sbHi[k]; y[k] = Float((psum[hi + 1] - psum[lo]) / Double(hi - lo + 1)) }
  }
  private var lp7 = [Float](repeating: 0, count: B), lpm = [Float](repeating: 0, count: B), shelf = [Float](repeating: 0, count: B)
  private var hp1k = [Float](repeating: 0, count: B)
  private var lowC = [Float](repeating: 0, count: B)   // ★ 12-22 the bass anchor (Dolby's centre): 1 below 150 Hz → 0 at 500 Hz
  /** each output channel: which spectrum, its gain, its delay (samples) — the layout's order */
  private let outs: [(src: Int, gain: Float, delay: Int)]
  private var dly: [[Float]]
  private var dPos: [Int]
  private var tre = [Float](repeating: 0, count: VibeUpmix51.N / 2), tim = [Float](repeating: 0, count: VibeUpmix51.N / 2)
  private var tmp = [Float](repeating: 0, count: VibeUpmix51.N)
  private var lr = [Float](repeating: 0, count: B), li = [Float](repeating: 0, count: B)
  private var rr = [Float](repeating: 0, count: B), ri = [Float](repeating: 0, count: B)
  private var yr = [[Float]](repeating: [Float](repeating: 0, count: B), count: VibeUpmix51.nSpec)
  private var yi = [[Float]](repeating: [Float](repeating: 0, count: B), count: VibeUpmix51.nSpec)

  /** height false: 5.1 (MPEG_5_1_A: L R C LFE Ls Rs). true: 7.1.4 (Atmos_7_1_4: L R C LFE Ls Rs Rls Rrs Vhl Vhr Ltr Rtr). */
  /* ★★★ 12-22 THE TUNING (Stuart, our 5.1.2 through Apple's renderer on the MacBook speakers: "ooooo I knew these speakers
   *  could do bass, but wow") — from the H6 headphone work, as channels: LFE +6 dB ("the +6dB on the solo is insanely
   *  good"), +2.4 dB 80–200 Hz on L R C ("B … the bass is more of an anchor"), tops +3 dB ("the 3dB boost is good"), and −2 dB
   *  on everything for headroom ("maybe a 2dB trim"). The file used a look-ahead band; live, a peaking EQ at 126 Hz. */
  let tuned: Bool
  private var eqB = [Float](repeating: 0, count: 5), eqZ1 = [Float](repeating: 0, count: 3), eqZ2 = [Float](repeating: 0, count: 3)
  /** ★★★ 12-22 FLAT (VibeSadie's, headphones): Stuart, the Enter Sandman intro — "the upmix is adding too much of a V curve
   *  which is killing it" (measured: +3–4 dB below 100 Hz, −0.5 dB at 400–630, +1.5 dB at 2.5–4 kHz in power at the ears).
   *  No +4 dB shelf, no LFE (VibeSadie's own 80 Hz split makes the sub), centred sound wholly to the centre (gc ×1, not
   *  ×0.8), and the ambience the rears and heights take is TAKEN from the fronts, not copied — the power stays the input's.
   *  HDMI and the speaker fold keep the old voicing. */
  let flat: Bool
  init(height: Bool, top2: Bool = false, tuned: Bool = false, flat: Bool = false) {
    self.flat = flat
    self.tuned = tuned && top2
    self.height = height || top2
    self.top2 = top2
    fft = vDSP_create_fftsetup(log2n, FFTRadix(kFFTRadix2))!
    let n = VibeUpmix51.N
    for i in 0..<n { win[i] = sqrtf(0.5 - 0.5 * cosf(2 * .pi * Float(i) / Float(n))) }
    for k in 0..<VibeUpmix51.B {
      let f = Float(k) * 48000 / Float(n)
      lp7[k] = 1 / (1 + powf(f / 7000, 4))
      lpm[k] = 1 / sqrtf(1 + powf(f / 120, 8))
      shelf[k] = flat ? 1 : 1 + (powf(10, 4.0 / 20) - 1) / (1 + powf(f / 90, 2))
      let x = (f / 1000) * (f / 1000); hp1k[k] = x / (1 + x)
      // ★★ 12-23 headphones (flat): the anchor only in the sub's range, 1 below 80 Hz → 0 at 150 Hz — to 500 Hz it pulled
      //   the bass's body and the low-mids into the one centre speaker ("the bass being mono is narrowing it", Stuart)
      let (a0, a1): (Float, Float) = flat ? (80, 150) : (150, 500)
      lowC[k] = f <= a0 ? 1 : f >= a1 ? 0 : 0.5 * (1 + cosf(Float.pi * (f - a0) / (a1 - a0)))
    }
    do {
      let B = VibeUpmix51.B, binHz = 48000 / Float(n), bw: Float = flat ? VibeUpmix51.bandERB : 0
      sbLo = [Int](repeating: 0, count: B); sbHi = sbLo
      for k in 0..<B {
        let f = Float(k) * binHz, half = Int((0.5 * bw * 24.7 * (4.37 * f / 1000 + 1) / binHz).rounded())
        sbLo[k] = max(0, k - half); sbHi[k] = min(B - 1, k + half)
      }
      sPL = [Float](repeating: 0, count: B); sPR = sPL; sXR = sPL; sXI = sPL; hbPL = sPL; hbPR = sPL; hbXR = sPL; hbXI = sPL; psum = [Double](repeating: 0, count: B + 1)
      qPL = sPL; qPR = sPL; qXR = sPL; qXI = sPL; bPL = sPL; bPR = sPL; bXR = sPL; bXI = sPL
    }
    let ms = { (m: Double) in Int((m * 48).rounded(.down)) }   // as numpy's int(ms·sr/1000)
    let c: Float = sqrtf(2), lfe: Float = powf(10, -16.0 / 20)
    if top2 {     // 5.1.2 (Atmos_5_1_2: L R C LFE Ls Rs Ltm Rtm): D3's bed + E2's front tops as the one top pair
      let t: Float = self.tuned ? 0.794328 : 1                 // −2 dB headroom
      let lf: Float = self.tuned ? 1.995262 : 1, tp: Float = self.tuned ? 1.412538 : 1   // LFE +6 dB, tops +3 dB
      outs = [(0, t, 0), (1, t, 0), (2, c * t, 0), (3, flat ? 0 : lfe * lf * t, 0), (4, 0.7 * t, ms(12)), (5, 0.7 * t, ms(12)),
              (6, tp * t, ms(8)), (7, tp * t, ms(8))]
      if self.tuned {   // RBJ peaking EQ: 126 Hz, Q 0.9, +2.4 dB
        let A = powf(10, 2.4 / 40), w = 2 * Float.pi * 126 / 48000, al = sinf(w) / (2 * 0.9), a0 = 1 + al / A
        eqB = [(1 + al * A) / a0, -2 * cosf(w) / a0, (1 - al * A) / a0, -2 * cosf(w) / a0, (1 - al / A) / a0]
      }
    } else if height {   // E2
      outs = [(0, 1, 0), (1, 1, 0), (2, c, 0), (3, lfe, 0), (4, 0.56, ms(12)), (5, 0.56, ms(12)),
              (4, 0.56, ms(12) + ms(9)), (5, 0.56, ms(12) + ms(9)), (6, 1.0, ms(8)), (7, 1.0, ms(8)), (6, 0.8, ms(17)), (7, 0.8, ms(17))]
    } else {      // D3
      outs = [(0, 1, 0), (1, 1, 0), (2, c, 0), (3, lfe, 0), (4, 0.7, ms(12)), (5, 0.7, ms(12))]
    }
    dly = outs.map { [Float](repeating: 0, count: max(1, $0.delay)) }
    dPos = [Int](repeating: 0, count: outs.count)
    reset()
  }
  deinit { vDSP_destroy_fftsetup(fft) }

  /** A flush (station change): the old station's tail is dropped; the output keeps its steady ~43 ms. */
  func reset() {
    for i in 0..<VibeUpmix51.N { inL[i] = 0; inR[i] = 0 }
    fill = 0
    for c in 0..<VibeUpmix51.nSpec { for i in 0..<VibeUpmix51.N { acc[c][i] = 0 } }
    out = [Float](repeating: 0, count: VibeUpmix51.H * channels); rd = 0
    smoothStarted = false; hStarted = false; gcOn = false
    for j in 0..<dly.count { for i in 0..<dly[j].count { dly[j][i] = 0 }; dPos[j] = 0 }
    for j in 0..<3 { eqZ1[j] = 0; eqZ2[j] = 0 }
  }

  /** frames of stereo in → the same number of frames, interleaved in the layout's order, into dst. */
  func process(l: UnsafePointer<Float>, r: UnsafePointer<Float>, frames: Int, dst: UnsafeMutablePointer<Float>) {
    let N = VibeUpmix51.N, H = VibeUpmix51.H
    for i in 0..<frames {
      inL[N - H + fill] = l[i]; inR[N - H + fill] = r[i]; fill += 1
      if fill == H {
        frame()
        inL.withUnsafeMutableBufferPointer { p in memmove(p.baseAddress!, p.baseAddress! + H, (N - H) * 4) }
        inR.withUnsafeMutableBufferPointer { p in memmove(p.baseAddress!, p.baseAddress! + H, (N - H) * 4) }
        fill = 0
      }
    }
    let n = frames * channels
    out.withUnsafeBufferPointer { p in
      let take = min(p.count - rd, n)
      memcpy(dst, p.baseAddress! + rd, take * 4)
      if take < n { memset(dst + take, 0, (n - take) * 4) }
    }
    rd += min(n, out.count - rd)
    if rd > 48000 * channels { out.removeFirst(rd); rd = 0 }
  }

  // ★★ 12-22 vectorised (Stuart: "it is costing CPU though") — every per-bin step is one vDSP/vForce call over all 1025 bins;
  //    the result is the same as the scalar version (checked against D3/E2 again).
  private lazy var w = Work(B: VibeUpmix51.B, N: VibeUpmix51.N)
  private final class Work {
    let B: Int
    var pl, pr, xr, xi, m, t1, t2, coh, sim, gc, amb, cr, ci, sh, ng, sr2, si2: [Float]
    var winN: [Float]
    init(B: Int, N: Int) {
      self.B = B
      pl = .init(repeating: 0, count: B); pr = pl; xr = pl; xi = pl; m = pl; t1 = pl; t2 = pl
      coh = pl; sim = pl; gc = pl; amb = pl; cr = pl; ci = pl; sh = pl; ng = pl; sr2 = pl; si2 = pl
      winN = .init(repeating: 0, count: N)
    }
  }

  private func forward(_ x: [Float], _ re: inout [Float], _ im: inout [Float]) {
    let N = VibeUpmix51.N
    vDSP_vmul(x, 1, win, 1, &tmp, 1, vDSP_Length(N))
    tre.withUnsafeMutableBufferPointer { pr in tim.withUnsafeMutableBufferPointer { pi in
      var sc = DSPSplitComplex(realp: pr.baseAddress!, imagp: pi.baseAddress!)
      tmp.withUnsafeBytes { raw in vDSP_ctoz(raw.bindMemory(to: DSPComplex.self).baseAddress!, 2, &sc, 1, vDSP_Length(N / 2)) }
      vDSP_fft_zrip(fft, &sc, 1, log2n, FFTDirection(kFFTDirection_Forward))
    } }
    // zrip gives 2× the DFT; ×0.5 → the DFT (numpy's rfft)
    var half: Float = 0.5
    re.withUnsafeMutableBufferPointer { r in tre.withUnsafeBufferPointer { t in vDSP_vsmul(t.baseAddress!, 1, &half, r.baseAddress!, 1, vDSP_Length(N / 2)) } }
    im.withUnsafeMutableBufferPointer { r in tim.withUnsafeBufferPointer { t in vDSP_vsmul(t.baseAddress!, 1, &half, r.baseAddress!, 1, vDSP_Length(N / 2)) } }
    re[N / 2] = tim[0] * 0.5; im[0] = 0; im[N / 2] = 0
  }
  /** spectrum → windowed frame added into acc[c] (as numpy's irfft, then the synthesis window). */
  private func inverse(_ re: [Float], _ im: [Float], _ c: Int) {
    let N = VibeUpmix51.N
    re.withUnsafeBufferPointer { r in tre.withUnsafeMutableBufferPointer { t in memcpy(t.baseAddress!, r.baseAddress!, (N / 2) * 4) } }
    im.withUnsafeBufferPointer { r in tim.withUnsafeMutableBufferPointer { t in memcpy(t.baseAddress!, r.baseAddress!, (N / 2) * 4) } }
    tim[0] = re[N / 2]
    tre.withUnsafeMutableBufferPointer { pr in tim.withUnsafeMutableBufferPointer { pi in
      var sc = DSPSplitComplex(realp: pr.baseAddress!, imagp: pi.baseAddress!)
      vDSP_fft_zrip(fft, &sc, 1, log2n, FFTDirection(kFFTDirection_Inverse))
      tmp.withUnsafeMutableBytes { raw in vDSP_ztoc(&sc, 1, raw.bindMemory(to: DSPComplex.self).baseAddress!, 2, vDSP_Length(N / 2)) }
    } }
    // zrip's inverse of the packed DFT = N·x, so ×1/N is numpy's irfft; × the synthesis window → acc (winN = win/N)
    if w.winN[1] == 0 { var k = 1 / Float(N); vDSP_vsmul(win, 1, &k, &w.winN, 1, vDSP_Length(N)) }
    acc[c].withUnsafeMutableBufferPointer { a in vDSP_vma(tmp, 1, w.winN, 1, a.baseAddress!, 1, a.baseAddress!, 1, vDSP_Length(N)) }
  }

  private func frame() {
    let N = VibeUpmix51.N, H = VibeUpmix51.H, B = VibeUpmix51.B
    let n = vDSP_Length(B); var cnt = Int32(B)
    forward(inL, &lr, &li); forward(inR, &rr, &ri)
    // powers and the cross-spectrum L·conj(R)
    vDSP_vmma(lr, 1, lr, 1, li, 1, li, 1, &w.pl, 1, n)
    vDSP_vmma(rr, 1, rr, 1, ri, 1, ri, 1, &w.pr, 1, n)
    vDSP_vmma(lr, 1, rr, 1, li, 1, ri, 1, &w.xr, 1, n)
    vDSP_vmmsb(li, 1, rr, 1, lr, 1, ri, 1, &w.xi, 1, n)
    let useServo = flat && VibeUpmix51.servo
    if smoothStarted {
      var a: Float = useServo ? 0.95 : 0.8, b: Float = 1 - a     // the slow set (servo) or the one set (~48 ms)
      vDSP_vsmsma(pll, 1, &a, w.pl, 1, &b, &pll, 1, n); vDSP_vsmsma(prr, 1, &a, w.pr, 1, &b, &prr, 1, n)
      vDSP_vsmsma(plrR, 1, &a, w.xr, 1, &b, &plrR, 1, n); vDSP_vsmsma(plrI, 1, &a, w.xi, 1, &b, &plrI, 1, n)
      if useServo {
        var fa: Float = 0.6, fb: Float = 0.4                       // the fast set
        vDSP_vsmsma(qPL, 1, &fa, w.pl, 1, &fb, &qPL, 1, n); vDSP_vsmsma(qPR, 1, &fa, w.pr, 1, &fb, &qPR, 1, n)
        vDSP_vsmsma(qXR, 1, &fa, w.xr, 1, &fb, &qXR, 1, n); vDSP_vsmsma(qXI, 1, &fa, w.xi, 1, &fb, &qXI, 1, n)
      }
    } else { pll = w.pl; prr = w.pr; plrR = w.xr; plrI = w.xi; qPL = w.pl; qPR = w.pr; qXR = w.xr; qXI = w.xi }
    smoothStarted = true
    let steady = height && VibeUpmix51.steadyHeights
    if steady {
      if !hStarted || hPL.count != B { hPL = w.pl; hPR = w.pr; hXR = w.xr; hXI = w.xi; hStarted = true }
      else { var a: Float = 0.98, b: Float = 0.02
        vDSP_vsmsma(hPL, 1, &a, w.pl, 1, &b, &hPL, 1, n); vDSP_vsmsma(hPR, 1, &a, w.pr, 1, &b, &hPR, 1, n)
        vDSP_vsmsma(hXR, 1, &a, w.xr, 1, &b, &hXR, 1, n); vDSP_vsmsma(hXI, 1, &a, w.xi, 1, &b, &hXI, 1, n) }
    }
    var eps: Float = 1e-20, two: Float = 2, zero: Float = 0, one: Float = 1
    bandAvg(pll, &sPL); bandAvg(prr, &sPR); bandAvg(plrR, &sXR); bandAvg(plrI, &sXI)   // (width 0: a plain copy)
    if useServo {
      bandAvg(qPL, &bPL); bandAvg(qPR, &bPR); bandAvg(qXR, &bXR); bandAvg(qXI, &bXI)
      for k in 0..<B {
        let pS = sPL[k] + sPR[k] + 1e-20, pF = bPL[k] + bPR[k] + 1e-20
        let cS = sqrtf(sXR[k] * sXR[k] + sXI[k] * sXI[k]) / sqrtf(sPL[k] * sPR[k] + 1e-20)
        let cF = sqrtf(bXR[k] * bXR[k] + bXI[k] * bXI[k]) / sqrtf(bPL[k] * bPR[k] + 1e-20)
        let d = abs(cF - cS) + abs((bPL[k] - bPR[k]) / pF - (sPL[k] - sPR[k]) / pS)
        let g = min(1, max(0, (d - 0.1) / 0.2))
        if g > 0 {
          sPL[k] += g * (bPL[k] - sPL[k]); sPR[k] += g * (bPR[k] - sPR[k]); sXR[k] += g * (bXR[k] - sXR[k]); sXI[k] += g * (bXI[k] - sXI[k])
          pll[k] += g * (qPL[k] - pll[k]); prr[k] += g * (qPR[k] - prr[k]); plrR[k] += g * (qXR[k] - plrR[k]); plrI[k] += g * (qXI[k] - plrI[k])
        }
      }
    }
    vDSP_vdist(sXR, 1, sXI, 1, &w.m, 1, n)                                   // |PLR|
    vDSP_vmul(sPL, 1, sPR, 1, &w.t1, 1, n); vDSP_vsadd(w.t1, 1, &eps, &w.t1, 1, n); vvsqrtf(&w.t1, w.t1, &cnt)
    vDSP_vdiv(w.t1, 1, w.m, 1, &w.coh, 1, n)                                  // coh = |PLR| / √(PLL·PRR)
    vDSP_vadd(sPL, 1, sPR, 1, &w.t1, 1, n); vDSP_vsadd(w.t1, 1, &eps, &w.t1, 1, n)
    vDSP_vsmul(w.m, 1, &two, &w.t2, 1, n); vDSP_vdiv(w.t1, 1, w.t2, 1, &w.sim, 1, n)   // sim = 2|PLR| / (PLL+PRR)
    var sA: Float = 1 / 0.7, sB: Float = -0.3 / 0.7
    vDSP_vsmsa(w.sim, 1, &sA, &sB, &w.t1, 1, n); vDSP_vclip(w.t1, 1, &zero, &one, &w.t1, 1, n)
    vvsqrtf(&w.t2, w.t1, &cnt); vDSP_vmul(w.t1, 1, w.t2, 1, &w.t1, 1, n)       // ^1.5
    var k8: Float = flat ? 1 : 0.8
    vDSP_vmul(w.t1, 1, w.coh, 1, &w.gc, 1, n); vDSP_vsmul(w.gc, 1, &k8, &w.gc, 1, n)   // gc
    /* ★★★ 12-22 THE BASS IS ANCHORED IN THE CENTRE, as a Dolby decoder does (Stuart, Enter Sandman's intro: "I'd expect the
     *  bass strum to be anchored in the centre channel like Dolby does"). gc follows how ALIKE the two sides are — a bass
     *  with a little stereo spread (Jason's strum: L·R 0.69) put only 44 % in the centre and the rest in the ±75° fronts.
     *  Below 150 Hz everything common to both sides now goes to the centre, easing back to the normal steering by 500 Hz
     *  (raised-cosine); the fronts keep only the difference there. Above 500 Hz nothing changes. */
    if VibeUpmix51.voicesDown && VibeUpmix51.whole.hi > 0 && VibeUpmix51.centreTC > 0 { let (lo, hi) = VibeUpmix51.whole; for k in 9..<B where sXR[k] > 0 { let q = min(1, max(0, (w.sim[k] - lo) / (hi - lo))); w.gc[k] += (1 - w.gc[k]) * q * q * (3 - 2 * q) } }
    vDSP_vmax(w.gc, 1, lowC, 1, &w.gc, 1, n)
    if VibeUpmix51.centreTC > 0 {
      if !gcOn || gcS.count != B { gcS = w.gc; gcOn = true }
      else { var b = 1 - expf(-Float(H) / 48000 / VibeUpmix51.centreTC), a = 1 - b; vDSP_vsmsma(gcS, 1, &a, w.gc, 1, &b, &gcS, 1, n); w.gc = gcS }
    }
    var m1: Float = -1
    vDSP_vsmsa(w.coh, 1, &m1, &one, &w.t1, 1, n); vDSP_vclip(w.t1, 1, &zero, &one, &w.t1, 1, n)  // 1−coh, clipped
    var e7: Float = 0.7; vvpowsf(&w.amb, &e7, w.t1, &cnt)                      // amb = (1−coh)^0.7
    if VibeUpmix51.oneSidedFix { for k in 0..<B { let a = sPL[k], b = sPR[k]; let r = min(a, b) / (max(a, b) + 1e-20); w.amb[k] *= min(1, r / 0.3) } }
    /* ★★★ 12-27 WIDE GUITARS ARE NOT ROOM ECHO (Stuart, Fat Bottomed Girls' riff: "a weirdness … I think its being spread too much"):
     *  two different guitars left and right (alike 0.3) read as ambience — 35 % of the riff's power went to the surrounds and
     *  heights, 13 % in the verses. `spreadMax` is the most of any band they may take; the fronts keep the rest. 1 = as before. */
    if VibeUpmix51.doubled { doubledFrame() } else { dblGate = 0 }
    let spS = VibeUpmix51.spreadMax * (1 - dblGate), spH = VibeUpmix51.spreadMaxH * (1 - dblGate)
    if spS < 1 { var lo: Float = 0, hi = spS; vDSP_vclip(w.amb, 1, &lo, &hi, &w.amb, 1, n) }
    var hf: Float = 0.5
    vDSP_vadd(lr, 1, rr, 1, &w.t1, 1, n); vDSP_vsmul(w.t1, 1, &hf, &w.t1, 1, n)   // (L+R)/2 re
    vDSP_vadd(li, 1, ri, 1, &w.t2, 1, n); vDSP_vsmul(w.t2, 1, &hf, &w.t2, 1, n)   // (L+R)/2 im
    if let p = VibeUpmix51.probe { let q = zip(w.t1, w.t2).map { $0 * $0 + $1 * $1 }; p(w.gc, q) }
    vDSP_vmul(w.gc, 1, w.t1, 1, &w.cr, 1, n); vDSP_vmul(w.gc, 1, w.t2, 1, &w.ci, 1, n)   // C (before the shelf)
    // L, R: (X − C)·shelf;  C·shelf
    vDSP_vsub(w.cr, 1, lr, 1, &yr[0], 1, n); vDSP_vmul(yr[0], 1, shelf, 1, &yr[0], 1, n)
    vDSP_vsub(w.ci, 1, li, 1, &yi[0], 1, n); vDSP_vmul(yi[0], 1, shelf, 1, &yi[0], 1, n)
    vDSP_vsub(w.cr, 1, rr, 1, &yr[1], 1, n); vDSP_vmul(yr[1], 1, shelf, 1, &yr[1], 1, n)
    vDSP_vsub(w.ci, 1, ri, 1, &yi[1], 1, n); vDSP_vmul(yi[1], 1, shelf, 1, &yi[1], 1, n)
    vDSP_vmul(w.cr, 1, shelf, 1, &yr[2], 1, n); vDSP_vmul(w.ci, 1, shelf, 1, &yi[2], 1, n)
    // LFE: (L+R)/2 · lpm
    vDSP_vmul(w.t1, 1, lpm, 1, &yr[3], 1, n); vDSP_vmul(w.t2, 1, lpm, 1, &yi[3], 1, n)
    // surrounds: amb · X · lp7
    vDSP_vmul(w.amb, 1, lp7, 1, &w.sh, 1, n)
    vDSP_vmul(w.sh, 1, lr, 1, &yr[4], 1, n); vDSP_vmul(w.sh, 1, li, 1, &yi[4], 1, n)
    vDSP_vmul(w.sh, 1, rr, 1, &yr[5], 1, n); vDSP_vmul(w.sh, 1, ri, 1, &yi[5], 1, n)
    /* ★★★ 12-22 OUT-OF-PHASE SOUND GOES TO THE REARS, IN PHASE — the Pro Logic rule (Stuart, Enter Sandman: "the little boy in
     *  the prayer in the breakdown has almost gone completely … the phase trick usually pushes the kid to the rear"). `coh`
     *  is |PLR|, blind to the SIGN: L = +v, R = −v read as fully coherent, so the voice got no centre (L+R = 0), no ambience
     *  (coh = 1), and stayed in the fronts in opposite phase — where the two virtual speakers cancelled at each ear. Now the
     *  negatively correlated share, ng = clip(−Re PLR / √(PLL·PRR), 0, 1), of S = (L−R)/2 leaves L and R and goes to BOTH
     *  surrounds with the same sign (S to each: the same energy, 2|S|², as it had in the fronts). In-phase music: ng = 0,
     *  nothing changes. */
    vDSP_vmul(sPL, 1, sPR, 1, &w.t1, 1, n); vDSP_vsadd(w.t1, 1, &eps, &w.t1, 1, n); vvsqrtf(&w.t1, w.t1, &cnt)
    vDSP_vdiv(w.t1, 1, sXR, 1, &w.ng, 1, n); vDSP_vneg(w.ng, 1, &w.ng, 1, n)
    vDSP_vclip(w.ng, 1, &zero, &one, &w.ng, 1, n)
    /* ★★ 12-27 …but only when the two sides are comparable in level (Stuart, Coma White 3:25: a guitar hard LEFT with a −28 dB
     *  anti-phase trace on the right was halved into both fronts and both surrounds = dead centre; "thats much better"). */
    if VibeUpmix51.oneSidedFix { for k in 0..<B { let a = sPL[k], b = sPR[k]; w.ng[k] *= min(1, min(a, b) / (max(a, b) + 1e-20) / 0.3) } }
    vDSP_vsub(rr, 1, lr, 1, &w.sr2, 1, n); vDSP_vsmul(w.sr2, 1, &hf, &w.sr2, 1, n)   // S = (L−R)/2
    vDSP_vsub(ri, 1, li, 1, &w.si2, 1, n); vDSP_vsmul(w.si2, 1, &hf, &w.si2, 1, n)
    vDSP_vmul(w.sr2, 1, w.ng, 1, &w.sr2, 1, n); vDSP_vmul(w.si2, 1, w.ng, 1, &w.si2, 1, n)   // ng·S
    vDSP_vmul(w.sr2, 1, shelf, 1, &w.t1, 1, n); vDSP_vmul(w.si2, 1, shelf, 1, &w.t2, 1, n)  // (L and R carry the shelf)
    vDSP_vsub(w.t1, 1, yr[0], 1, &yr[0], 1, n); vDSP_vsub(w.t2, 1, yi[0], 1, &yi[0], 1, n)   // L − ng·S
    vDSP_vadd(w.t1, 1, yr[1], 1, &yr[1], 1, n); vDSP_vadd(w.t2, 1, yi[1], 1, &yi[1], 1, n)   // R + ng·S
    vDSP_vadd(w.sr2, 1, yr[4], 1, &yr[4], 1, n); vDSP_vadd(w.si2, 1, yi[4], 1, &yi[4], 1, n) // Ls + ng·S
    vDSP_vadd(w.sr2, 1, yr[5], 1, &yr[5], 1, n); vDSP_vadd(w.si2, 1, yi[5], 1, &yi[5], 1, n) // Rs + ng·S
    if steady {
      bandAvg(hPL, &hbPL); bandAvg(hPR, &hbPR); bandAvg(hXR, &hbXR); bandAvg(hXI, &hbXI)
      if ambH.count != B { ambH = [Float](repeating: 0, count: B) }
      for k in 0..<B {
        let c = sqrtf(hbXR[k] * hbXR[k] + hbXI[k] * hbXI[k]) / sqrtf(hbPL[k] * hbPR[k] + 1e-20)
        var a = powf(min(1, max(0, 1 - c)), 0.7)
        if VibeUpmix51.oneSidedFix { let r = min(hbPL[k], hbPR[k]) / (max(hbPL[k], hbPR[k]) + 1e-20); a *= min(1, r / 0.3) }
        ambH[k] = min(spH, powf(a, VibeUpmix51.heightStrict)) * hp1k[k] }
    }
    if height {   // the tops: amb^0.5 (of the shaped ambience) above ~1 kHz — where a snare's reverb lives
      /* ★ 12-25 (Steer, Stuart on To Rid the Disease: the cymbals "hollow" — "yes its the heights"): amb^0.5 put ~45 % of a
       *  90 %-coherent cymbal up there, a near-copy that combs with the fronts. heightStrict > 0.5 = only the diffuse part goes up. */
      if VibeUpmix51.heightStrict == 0.5 { vvsqrtf(&w.sh, w.amb, &cnt) } else { var e = VibeUpmix51.heightStrict; vvpowsf(&w.sh, &e, w.amb, &cnt) }
      vDSP_vmul(w.sh, 1, hp1k, 1, &w.sh, 1, n)
      if steady { w.sh = ambH }
      vDSP_vmul(w.sh, 1, lr, 1, &yr[6], 1, n); vDSP_vmul(w.sh, 1, li, 1, &yi[6], 1, n)
      vDSP_vmul(w.sh, 1, rr, 1, &yr[7], 1, n); vDSP_vmul(w.sh, 1, ri, 1, &yi[7], 1, n)
    }
    if VibeUpmix51.voicesDown { let g7: Float = 1
      for k in 0..<B { let q = min(1, max(0, (w.coh[k] - 0.85) / 0.12)), z = g7 * q * q * (3 - 2 * q); if z == 0 || sXR[k] <= 0 { continue }; let a = z * w.cr[k], b = z * w.ci[k]
        let s = w.amb[k] * lp7[k]; yr[4][k] -= s * a; yi[4][k] -= s * b; yr[5][k] -= s * a; yi[5][k] -= s * b
        if height { let h = w.sh[k]; yr[6][k] -= h * a; yi[6][k] -= h * b; yr[7][k] -= h * a; yi[7][k] -= h * b } } }
    if flat {   // ★ the fronts give up the ambience the sends took: fg = √clip(1 − s², 0.25, 1), s² = (0.7·amb·lp7)² + amb·hp1k²
      vDSP_vmul(w.amb, 1, lp7, 1, &w.t1, 1, n); var k49: Float = 0.49
      vDSP_vsq(w.t1, 1, &w.t1, 1, n); vDSP_vsmul(w.t1, 1, &k49, &w.t1, 1, n)
      if steady { vDSP_vsq(ambH, 1, &w.t2, 1, n); vDSP_vadd(w.t1, 1, w.t2, 1, &w.t1, 1, n) }
      else if height { vDSP_vsq(hp1k, 1, &w.t2, 1, n); vDSP_vmul(w.t2, 1, w.amb, 1, &w.t2, 1, n); vDSP_vadd(w.t1, 1, w.t2, 1, &w.t1, 1, n) }
      var q: Float = 0.25; vDSP_vsmsa(w.t1, 1, &m1, &one, &w.t1, 1, n); vDSP_vclip(w.t1, 1, &q, &one, &w.t1, 1, n); vvsqrtf(&w.t1, w.t1, &cnt)
      for c in 0..<2 { vDSP_vmul(yr[c], 1, w.t1, 1, &yr[c], 1, n); vDSP_vmul(yi[c], 1, w.t1, 1, &yi[c], 1, n) }
    }
    let used = height ? 8 : 6
    for c in 0..<used { inverse(yr[c], yi[c], c) }
    // the first H samples are final → out (each channel through its gain and delay), acc moves on
    let nc = outs.count
    let base = out.count
    out.append(contentsOf: repeatElement(0, count: H * nc))
    out.withUnsafeMutableBufferPointer { ob in
      let o0 = ob.baseAddress! + base
      for j in 0..<nc {
        let o = outs[j]
        acc[o.src].withUnsafeBufferPointer { src in
          dly[j].withUnsafeMutableBufferPointer { d in
            var p = dPos[j]
            for i in 0..<H {
              var v = src[i] * o.gain
              if o.delay > 0 { let x = d[p]; d[p] = v; p += 1; if p == o.delay { p = 0 }; v = x }
              if tuned, j < 3 {   // the 80–200 Hz anchor on L R C (transposed direct form II)
                let y = eqB[0] * v + eqZ1[j]; eqZ1[j] = eqB[1] * v - eqB[3] * y + eqZ2[j]; eqZ2[j] = eqB[2] * v - eqB[4] * y; v = y
              }
              // ★ a gentle knee over 0.9 — the reference's level on a hot FM station must not hard-clip
              // ★★★ 12-27 NEVER on the headphone path (flat): a mono voice is ×2.83 in the centre feed, so anything over −10 dBFS was bent here (Stuart:
              //   "distortion on voices on youtube videos", centre on or off alike). The room is float, so nothing is lost on the way.
              if !flat, v > 0.9 || v < -0.9 { let av = abs(v); v = (v < 0 ? -1 : 1) * (0.9 + 0.1 * tanhf((av - 0.9) / 0.1)) }
              o0[i * nc + j] = v
            }
            dPos[j] = p
          }
        }
      }
    }
    for c in 0..<used {
      acc[c].withUnsafeMutableBufferPointer { p in memmove(p.baseAddress!, p.baseAddress! + H, (N - H) * 4); memset(p.baseAddress! + (N - H), 0, H * 4) }
    }
  }
}
