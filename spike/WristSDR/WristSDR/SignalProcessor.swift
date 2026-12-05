import Foundation

/// THE WORK THAT MOVES TO THE WATCH.
///
/// In the shipped companion app the PHONE does all of this and hands the watch a finished
/// row: 0–255 intensities with the noise floor found, the range auto-scaled and the
/// spatial smoothing already applied. The watch just maps it through a palette.
///
/// In JR there is no phone. The watch receives raw dBFS bins and has to do this itself,
/// every frame, forever. So this is a FAITHFUL port of `src/assets/signalProcessor.ts` —
/// not a simplified stand-in. A spike that cheats here measures nothing: the whole point
/// is to find out what this costs on a wrist.
///
/// ★★★ b101 (2026-12-05, Stuart: "Watch needs the same auto gain as the app and the web"): the auto-level is now
///   `WfAutoLevel` below — the JS processor's auto-range and waterfall row, line for line, INCLUDING the few-giants
///   waterfall top (HF only). Jr's old port was looser (no edge/no-data exclusion, no slew, no view-change adopt, a
///   10 dB CENTRED minimum window instead of the JS 30 dB anchored at the floor). Proven equal to the TS, byte for
///   byte, by spike/WristSDR/tools/watch-autorange/run.sh — see docs/v12/WATCH-AUTORANGE.md.
///   Deliberate watch differences (each in the doc): MANUAL keeps the crown's ≥10 dB window (the JS would widen it to
///   30); reset() adopts the next frame's range outright (the JS slews from the old one); no FFT averaging, no Icom
///   clip floor, no trace/peak hold here (the watch draws its trace from the row).
///
/// (Peak hold and the spectrum-trace EMA are omitted — the watch derives its trace from the row bytes.)
final class SignalProcessor {

  /// Symmetric dB squeeze on the auto-ranged window. UberSDR's web client uses 10, which
  /// crushes the noise floor to black; 5 is what VibeSDR ships.
  var autoContrast: Double = 5

  /// ★★ 12-02 (Stuart: "+5 is the sweet spot … being able to see the grain on the noise floor allows the faintest
  /// signals to be seen easier"). The phone's waterfall brightness is a dB offset added before the window
  /// (signalProcessor.ts brightDb), and its DEFAULT is now +5 dB (src/utils/wfBright.ts WF_BRIGHT_BASE). Jr had no
  /// dB brightness at all — its Brightness crown is a lift applied AFTER the clip (WaterfallBuffer.buildTone), which
  /// cannot show grain below the floor — so the port gains the phone's default here, the same maths as the phone.
  /// The auto-range is untouched by it; only the normalise line reads it.
  static let wfBrightBaseDb: Double = 5
  var brightDb: Double = SignalProcessor.wfBrightBaseDb

  /// ★★ MANUAL RANGE. Auto-contrast guesses wrong exactly when a strong signal dominates the
  /// span — which is when you most want to fix it, and until now Jr had no way to
  /// (briefs/BRIEF-jr-display-manual-range.md §2: "the one real gap is RANGE").
  /// ★ The histogram still runs while manual: the noise floor it derives feeds the SNR readout,
  ///   which must stay honest regardless of how the waterfall is being coloured.
  var manualRange = false
  var manualFloorDb: Double = -110
  var manualCeilDb:  Double = -30

  private let auto = WfAutoLevel()

  /// The live window (for anything that wants to label it).
  var actualMinDb: Double { auto.dbMin }
  var actualMaxDb: Double { auto.dbMax }
  /// The waterfall's top: == actualMaxDb except in the few-giants case (HF), where the row clips the giants.
  var waterfallTopDb: Double { auto.wfDbMax }
  /// Signal readout, near-free from the auto-range pass: passband (centre-window) peak minus
  /// the noise floor. snrDb is the SNR in dB; level is that mapped to a 0…1 bar fill.
  private(set) var snrDb: Double = 0
  private(set) var level01: Double = 0
  var level: Double { level01 }

  /// ★★★ DROP EVERY DERIVED VALUE. Nothing ever called this because it did not exist: the
  /// processor is created once per client and its state — the noise-floor and ceiling
  /// histories, the frozen floor, the smoothed frame — survived every disconnect and
  /// reconnect. So a run of corrupt frames on a marginal link could latch a range that a
  /// RECONNECT COULD NOT CLEAR, and only force-quitting the app would (Stuart, 2026-07-28:
  /// "i did try reconnecting … a full force quit and restart fixed it").
  ///
  /// ★★ Same shape as the server-side bug fixed the same morning — resumeCaptureIdle
  /// restarted the capture and never reset the DSP, so stale RDS hypotheses survived a
  /// stream discontinuity. A discontinuity in the sample stream is PRECISELY when derived
  /// state should be dropped. See [[vibeserver_idle_resume_breaks_rds]].
  /// ★ b101: and the next frame ADOPTS its range outright (the JS reset() keeps the old ceiling and slews from it —
  ///   which is exactly the latched value this reset exists to drop).
  func reset() {
    auto.reset(adoptNext: true)
    snrDb = 0; level01 = 0
  }

  /// One raw dBFS frame in, one 0–255 intensity row out.
  /// `nowMs` is for the parity harness only; live callers leave it out (monotonic uptime).
  func process(_ bins: [Float], centerHz: Double, bwHz: Double, nowMs: Double? = nil) -> [UInt8] {
    let n = bins.count
    guard n > 0 else { return [] }
    // ★ systemUptime over Date(): monotonic, immune to the clock being stepped (see WfAutoLevel's slew).
    let now = nowMs ?? ProcessInfo.processInfo.systemUptime * 1000

    auto.autoContrast = autoContrast
    auto.brightDb = brightDb
    auto.minRangeAppliesToManual = false   // deliberate: the crown's own ≥10 dB window stands (see the header)
    if manualRange {
      // The crown keeps floor ≤ ceil − 10; this guard is the same rule for a value that arrived any other way.
      auto.manualRange = (min(manualFloorDb, manualCeilDb - 10), max(manualCeilDb, manualFloorDb + 10))
    } else {
      auto.manualRange = nil
    }
    let row = auto.process(bins, centerHz: centerHz, bwHz: bwHz, nowMs: now)

    // ── SNR readout (near-free): peak of the PASSBAND — a small window around the centre,
    //    since we're VFO-locked so the tuned signal sits dead centre — minus the noise floor
    //    just found. A handful of bin reads on top of the histogram we already ran.
    let cmid = n / 2
    let cwin = max(3, n / 24)
    var pbPeak = -Double.infinity
    for i in max(0, cmid - cwin)..<min(n, cmid + cwin + 1) {
      let d = Double(bins[i]); if d.isFinite, d > pbPeak { pbPeak = d }
    }
    let snr = (pbPeak.isFinite ? pbPeak : auto.absoluteMax) - auto.floorDb
    if snr.isFinite {
      // Light EMA so the bar doesn't jitter frame to frame.
      snrDb = snrDb * 0.7 + snr * 0.3
      level01 = min(1, max(0, snrDb / 40))          // 0–40 dB SNR → 0…1 fill
    }
    return row
  }
}

// ── BEGIN WfAutoLevel ── (TWO COPIES, KEPT IDENTICAL: spike/WristSDR/WristSDR/SignalProcessor.swift and
//    ios/VibeSDR/WatchSpectrumForwarder.swift — spike/WristSDR/tools/watch-autorange/run.sh diffs them and proves both
//    equal to src/assets/signalProcessor.ts.)
/// THE PHONE'S WATERFALL AUTO-LEVEL, FOR A WATCH. `src/assets/signalProcessor.ts` steps 0–2, 4, 7, 8 (the auto-range,
/// the spatial smooth and the row), the same arithmetic in the same order so the bytes come out the same:
/// a 1 dB histogram (9 % edges, non-finite and no-data bins excluded), the 10th-percentile floor, the trimmed peak,
/// 2 s / 5 s averaged histories, a 40 dB/s slew on both ends, adopt-outright on a view change, the floor freeze under
/// 25 kHz, a 30 dB minimum window anchored at the floor — and the few-giants waterfall top (HF only: the trimmed peak
/// ≥ 98th pct + 12 dB AND ≥ 10th pct + 45 dB → the waterfall top follows the 98th pct; the giants clip to white).
/// Not here (the watch has no use for them): FFT averaging, the interacting bypass, the Icom clip floor, the spectrum
/// trace and peak hold. The why of every rule lives in signalProcessor.ts — read it before changing anything here.
final class WfAutoLevel {
  // Settings (the phone's names in signalProcessor.ts)
  var autoContrast: Double = 5
  var brightDb: Double = 5                       // wfBrightness (dB, before the window)
  var spatialSmooth = true
  var minRangeDb: Double = 30
  /// nil = auto. JS: the window is used as given, then widened to minRangeDb like the auto one.
  var manualRange: (minDb: Double, maxDb: Double)? = nil
  /// false = a manual window is honoured as given (Jr's crown allows 10 dB).
  var minRangeAppliesToManual = true

  private static let clipThreshold = 14.97
  private static let rangeMargin = 5.0
  private static let noisePercentile = 0.10
  private static let edgeExcludeFrac = 0.09
  private static let noDataDbfs: Float = -200
  private static let peakExcludeFrac = 0.004
  private static let minHistoryMs = 2000.0
  private static let maxHistoryMs = 5000.0
  private static let floorFreezeSpanHz = 25_000.0
  private static let floorClimbMax = 12.0
  private static let bandFlushFrac = 0.4
  private static let maxSlewDbPerSec = 40.0
  private static let defaultMinRangeDb = 30.0
  private static let wfGiantPct = 0.98
  private static let wfGiantGapDb = 12.0
  private static let wfGiantSpanDb = 45.0
  private static let wfGiantHfHz = 30e6
  private static let wfGiantHeadDb = 0.0

  private var hist = [UInt32](repeating: 0, count: 300)
  private var minHistory: [(v: Double, t: Double)] = []
  private var maxHistory: [(v: Double, t: Double)] = []
  private var wfMaxHistory: [(v: Double, t: Double)] = []
  private var lastMaxAt = 0.0
  private var lastMinAt = 0.0
  private var adoptRange = false
  private var lastCenterHz = 0.0
  private var lastBwHz = 0.0
  private var prevCenterHz = 0.0
  private var frozenFloorDb: Double? = nil
  private var sized = -1
  private var tmp: [Float] = []
  private var outRow: [UInt8] = []
  private struct FlushKey: Equatable {   // the JS rangeKeys this watch has (no per-frame allocation)
    var ac, br, minRange: Double; var manual: Bool; var mn, mx: Double
  }
  private var flushKey: FlushKey? = nil

  /// The live window: the floor, today's ceiling (the axis), and the waterfall's top (== dbMax unless few-giants).
  private(set) var dbMin = -120.0
  private(set) var dbMax = -20.0
  private(set) var wfDbMax = -20.0
  /// This frame's raw 10th-percentile floor and true maximum (for an SNR readout; computed in manual too).
  private(set) var floorDb = -120.0
  private(set) var absoluteMax = -Double.infinity

  /// The JS reset(), plus `adoptNext`: the next frame takes its range outright instead of slewing from the old one.
  func reset(adoptNext: Bool) {
    sized = -1
    prevCenterHz = 0
    minHistory.removeAll(); maxHistory.removeAll(); wfMaxHistory.removeAll()
    if adoptNext { lastMaxAt = 0; lastMinAt = 0 }
  }

  @inline(__always) private static func truthy(_ x: Double) -> Bool { x != 0 && !x.isNaN }
  @inline(__always) private static func sign(_ x: Double) -> Double { x > 0 ? 1 : (x < 0 ? -1 : x) }
  /// JS `x | 0` (ToInt32), fast path for the values a dB bin can take.
  @inline(__always) private static func int32(_ x: Double) -> Int {
    if x > -2147483648.0 && x < 2147483648.0 { return Int(x) }
    guard x.isFinite else { return 0 }
    var m = fmod(x.rounded(.towardZero), 4294967296.0)
    if m < 0 { m += 4294967296.0 }
    return m >= 2147483648.0 ? Int(m - 4294967296.0) : Int(m)
  }
  private static func prune(_ h: inout [(v: Double, t: Double)], _ now: Double, _ ms: Double) {
    var k = 0
    while k < h.count && (now - h[k].t > ms || h[k].t > now) { k += 1 }
    if k > 0 { h.removeFirst(k) }
  }
  private static func mean(_ h: [(v: Double, t: Double)]) -> Double {
    var s = 0.0; for e in h { s += e.v }; return s / Double(h.count)
  }

  private func slewFloor(_ want: Double, _ now: Double) -> Double {
    if !Self.truthy(lastMinAt) || !dbMin.isFinite || adoptRange { lastMinAt = now; return want }
    let dt = max(0, min(0.25, (now - lastMinAt) / 1000))
    lastMinAt = now
    let step = Self.maxSlewDbPerSec * dt
    let d = want - dbMin
    return dbMin + (abs(d) <= step ? d : Self.sign(d) * step)
  }

  func process(_ bins: [Float], centerHz: Double, bwHz: Double, nowMs now: Double) -> [UInt8] {
    let n = bins.count
    guard n > 0 else { return [] }

    // 0. View change: drop stale samples, adopt the next range outright.
    if centerHz > 0 && bwHz > 0 {
      let moved = abs(centerHz - lastCenterHz) > bwHz * 0.25 || abs(bwHz - lastBwHz) > lastBwHz * 0.05
      if moved && lastBwHz > 0 {
        maxHistory.removeAll(); wfMaxHistory.removeAll(); minHistory.removeAll()
        adoptRange = true
      }
      lastCenterHz = centerHz
      lastBwHz = bwHz
    }
    // 0a. Bin count changed (or reset).
    if sized != n {
      sized = n
      tmp = [Float](repeating: 0, count: n)
      outRow = [UInt8](repeating: 0, count: n)
      minHistory.removeAll(); maxHistory.removeAll(); wfMaxHistory.removeAll()
      frozenFloorDb = nil
    }
    // 0b. A range-affecting setting changed (the JS settingsVer flush).
    let key = FlushKey(ac: autoContrast, br: brightDb, minRange: minRangeDb, manual: manualRange != nil,
                       mn: manualRange?.minDb ?? 0, mx: manualRange?.maxDb ?? 0)
    if key != flushKey {
      if flushKey != nil {
        minHistory.removeAll(); maxHistory.removeAll(); wfMaxHistory.removeAll()
        frozenFloorDb = nil
      }
      flushKey = key
    }
    // 0c. Band change (> 40 % of the visible width).
    if Self.truthy(centerHz) && Self.truthy(prevCenterHz) && bwHz > 0
        && abs(centerHz - prevCenterHz) > bwHz * Self.bandFlushFrac {
      minHistory.removeAll(); maxHistory.removeAll(); wfMaxHistory.removeAll()
      frozenFloorDb = nil
    }
    if Self.truthy(centerHz) { prevCenterHz = centerHz }

    // 2. Histogram (always — the floor is an SNR input in manual too), then the auto-range.
    for i in 0..<300 { hist[i] = 0 }
    var absMax = -Double.infinity
    var count = 0
    var edge = Int(Double(n) * Self.edgeExcludeFrac)
    if n - 2 * edge < 16 { edge = 0 }
    for i in edge..<(n - edge) {
      let f = bins[i]
      let db = Double(f)
      if !db.isFinite { continue }
      if f <= Self.noDataDbfs { continue }
      count += 1
      if db > absMax { absMax = db }
      var b = Self.int32(db + 280)
      if b < 0 { b = 0 } else if b > 299 { b = 299 }
      hist[b] &+= 1
    }
    absoluteMax = absMax
    floorDb = -120
    if let m = manualRange {
      if count > 0 { floorDb = percentileFloor(count) }
      dbMin = m.minDb; dbMax = m.maxDb; wfDbMax = dbMax
    } else if count > 0 {
      let fl = percentileFloor(count)
      floorDb = fl
      let targetMin = (fl - Self.rangeMargin).rounded(.down)
      let drop = Int(Double(count) * Self.peakExcludeFrac)
      var peakDb = absMax
      if drop >= 1 {
        var accTop = 0
        for b in stride(from: 299, through: 0, by: -1) {
          accTop += Int(hist[b])
          if accTop > drop { peakDb = Double(b - 280); break }
        }
      }
      let targetMax = (peakDb + Self.rangeMargin).rounded(.up)
      // The few-giants test — the same histogram, walked from the top to the 98th percentile.
      var wfTargetMax = targetMax
      let above = count - Int(Double(count) * Self.wfGiantPct)
      if above >= 1 && centerHz > 0 && centerHz < Self.wfGiantHfHz {
        var accTop = 0
        var pctDb = peakDb
        for b in stride(from: 299, through: 0, by: -1) {
          accTop += Int(hist[b])
          if accTop >= above { pctDb = Double(b - 280); break }
        }
        if peakDb - pctDb >= Self.wfGiantGapDb && peakDb - fl >= Self.wfGiantSpanDb {
          wfTargetMax = min(targetMax, (pctDb + Self.wfGiantHeadDb + Self.rangeMargin).rounded(.up))
        }
      }
      maxHistory.append((targetMax, now))
      Self.prune(&maxHistory, now, Self.maxHistoryMs)
      let wantMax = Self.mean(maxHistory) - autoContrast
      wfMaxHistory.append((wfTargetMax, now))
      Self.prune(&wfMaxHistory, now, Self.maxHistoryMs)
      let wantWf = Self.mean(wfMaxHistory) - autoContrast
      if !Self.truthy(lastMaxAt) || !dbMax.isFinite || adoptRange {
        dbMax = wantMax
        wfDbMax = wantWf
      } else {
        let dt = max(0, min(0.25, (now - lastMaxAt) / 1000))
        let maxStep = Self.maxSlewDbPerSec * dt
        let delta = wantMax - dbMax
        dbMax += abs(delta) <= maxStep ? delta : Self.sign(delta) * maxStep
        if !wfDbMax.isFinite { wfDbMax = dbMax }
        let wDelta = wantWf - wfDbMax
        wfDbMax += abs(wDelta) <= maxStep ? wDelta : Self.sign(wDelta) * maxStep
      }
      lastMaxAt = now
      // Floor freeze under 25 kHz (local floor, capped 12 dB above the last wide-view floor).
      let floorTrust = !(bwHz > 0 && bwHz < Self.floorFreezeSpanHz)
      if floorTrust || frozenFloorDb == nil {
        minHistory.append((targetMin, now))
        Self.prune(&minHistory, now, Self.minHistoryMs)
        let avgMin = Self.mean(minHistory)
        dbMin = slewFloor(avgMin + autoContrast, now)
        if floorTrust { frozenFloorDb = avgMin }
      } else {
        let capped = min(targetMin, frozenFloorDb! + Self.floorClimbMax)
        dbMin = slewFloor(capped + autoContrast, now)
      }
      adoptRange = false
    }
    // Minimum window, anchored at the floor; the waterfall top takes it too and never passes today's ceiling.
    if manualRange == nil || minRangeAppliesToManual {
      let minRange = minRangeDb.isFinite && minRangeDb > 0 ? minRangeDb : Self.defaultMinRangeDb
      if dbMax - dbMin < minRange { dbMax = dbMin + minRange }
      if wfDbMax - dbMin < minRange { wfDbMax = dbMin + minRange }
    }
    if !(wfDbMax <= dbMax) { wfDbMax = dbMax }
    let wfRange = wfDbMax - dbMin

    // 4. Spatial 5-tap smooth [1,2,3,2,1]/9 — in double, stored as float (the JS Float32Array).
    bins.withUnsafeBufferPointer { a in
      tmp.withUnsafeMutableBufferPointer { t in
        if spatialSmooth && n >= 5 {
          t[0]     = Float((Double(a[0]) * 3 + Double(a[1]) * 2) / 5)
          t[1]     = Float((Double(a[0]) + Double(a[1]) * 2 + Double(a[2]) * 2) / 5)
          t[n - 1] = Float((Double(a[n - 2]) * 2 + Double(a[n - 1]) * 3) / 5)
          t[n - 2] = Float((Double(a[n - 3]) + Double(a[n - 2]) * 2 + Double(a[n - 1]) * 2) / 5)
          for k in 2..<(n - 2) {
            t[k] = Float((Double(a[k - 2]) + Double(a[k - 1]) * 2 + Double(a[k]) * 3
                          + Double(a[k + 1]) * 2 + Double(a[k + 2])) / 9)
          }
        } else {
          for k in 0..<n { t[k] = a[k] }
        }
      }
    }
    // 7/8. Normalise (+brightness) over the WATERFALL window, clip the floor, re-stretch, bytes.
    let lo = dbMin, br = brightDb, ct = Self.clipThreshold
    tmp.withUnsafeBufferPointer { t in
      outRow.withUnsafeMutableBufferPointer { o in
        for j in 0..<n {
          let x = (Double(t[j]) + br - lo) / wfRange
          if x.isNaN { o[j] = 0; continue }                // JS: NaN → Uint8Array 0
          let nrm = max(0, min(1, x))
          var mag = nrm * 255
          mag = mag < ct ? 0 : ((mag - ct) / (255 - ct)) * 255
          let norm = Double(Float(mag / 255))            // the JS normRow is a Float32Array
          o[j] = UInt8(max(0, min(255, (norm * 255).rounded(.toNearestOrAwayFromZero))))
        }
      }
    }
    return outRow
  }

  private func percentileFloor(_ count: Int) -> Double {
    let target = Int(Double(count) * Self.noisePercentile)
    var acc = 0
    for b in 0..<300 {
      acc += Int(hist[b])
      if acc > target { return Double(b - 280) }
    }
    return -120
  }
}
// ── END WfAutoLevel ──
