import Foundation
import Network

/// NATIVE spectrum → watch forwarder. Exists for ONE reason: when the iPhone is
/// LOCKED IN A POCKET, iOS throttles the React-Native JS thread, and the phone's
/// spectrum WebSocket lives in JS (see UberSDRClient — "JS only manages the spectrum
/// WS for display"). So the waterfall to the watch goes ragged the instant you lock,
/// while the native audio sails through. This class reads the spectrum natively — off
/// the JS thread, at native priority — so the wrist waterfall keeps flowing locked.
///
/// BATTERY IS KING. This runs ONLY in the one broken state: phone locked AND a watch
/// attached. Foregrounded, the JS spectrum WS feeds both the phone screen and the
/// watch as before and this stays dead. On lock (with a watch), JS hands OFF: it closes
/// its spectrum WS (the phone screen is off anyway) and starts us — so there is only
/// ever ONE spectrum subscription, never two. We also ask the server to throttle frames
/// to what the wrist needs (~10fps) via `set_rate`.
///
/// ★★★ b101 (Stuart: "Watch needs the same auto gain as the app and the web"): the row is the PHONE'S OWN — the JS
/// SignalProcessor's auto-range and waterfall row (`WfAutoLevel`, bottom of this file; few-giants top included), fed
/// the phone's settings via VibeWatchModule.setWatchSpectrumLevels, then the same VFO crop as watchProvider.sendRow.
/// It used to be a min/max EMA with a linear map, so the wrist waterfall changed look the moment the phone locked.
/// Proven byte-equal to the TS by spike/WristSDR/tools/watch-autorange/run.sh (docs/v12/WATCH-AUTORANGE.md). The
/// watch still applies its own brightness/contrast/sharpness on top, on both paths alike.
///
/// A straight port of the phone's own NWConnection pattern (VibePowerModule audio WS /
/// the spike's AudioSocket): one socket, gen-guarded receive loop, autoReplyPing.
final class WatchSpectrumForwarder {

  // The row width the watch expects — MUST match WaterfallBuffer.width (watch) and
  // watchProvider WATCH_BINS (JS). 128 halves the WCSession row traffic + watch render CPU.
  static let watchBins = 128

  private var conn: NWConnection?
  private let queue = DispatchQueue(label: "com.vibesdr.watchspectrum")
  private var gen = 0

  // ── Geometry, handed over by JS at lock (it barely changes in a pocket) ──────
  private var binBandwidth: Double = 0     // Hz per raw bin
  private var tuneHz: Double = 0           // VFO centre — the row is cropped around this
  private var centerHz: Double = 0         // spectrum centre; updated from each SPEC header
  /// The converter's signed LO, or 0. See start() — added back ONLY when reporting to the watch.
  private var convOffsetHz: Double = 0
  private var filterLow: Double = 0        // passband edges (Hz offsets), for the watch VFO lines
  private var filterHigh: Double = 0
  // Kept for the bridge signature and the reopen; NOT used for the row since b101 — the row's brightness is the
  // phone's wfBrightness via setLevels, and the phone's contrast is applied on the watch, as on the JS path.
  private var brightness: Double = 0
  private var contrast: Double = 0

  // ── SPEC decode state ────────────────────────────────────────────────────────
  private var bins = [Double]()            // current full frame, dBFS, maintained across deltas
  private var floorDb = -120.0             // meter only: rolling min/max EMA (the row uses `level`)
  private var ceilDb  = -20.0
  /// The phone's waterfall auto-level (see the header). Touched only on `queue`.
  private let level = WfAutoLevel()
  private var frameF = [Float]()

  private var pingTimer: DispatchSourceTimer?
  private var watchdog: DispatchSourceTimer?
  private var lastFrameAt: Double = 0     // systemUptime of the last SPEC frame
  private var currentUrl = ""

  private(set) var running = false

  /// A finished 256-byte watch row + its metadata. VibeWatchModule wires this to its
  /// own WCSession row sender (same batching/format the JS `sendRow` path uses).
  var onRow: ((_ row: Data, _ freq: Double, _ span: Double, _ snr: Double,
               _ level: Double, _ lo: Double, _ hi: Double, _ meter: String) -> Void)?

  // ── Lifecycle ────────────────────────────────────────────────────────────────

  /// Start forwarding. `url` is the FULL spectrum WS URL JS would have used (incl. the
  /// PIN `authSuffix`/password), so we never re-implement the handshake. The geometry is
  /// whatever JS last had — good enough while locked.
  /* ★★★ THIS FORWARDER SPEAKS HARDWARE Hz, and `convOffsetHz` is the only reason it needs to
   *   know a converter exists at all.
   *
   *   It is a SECOND DOOR TO THE RADIO. The JS side routes every frequency through
   *   ConverterBackend, whose whole claim is that a frequency cannot reach the radio without
   *   being converted — and that claim was false, because this class opens its own socket to the
   *   server and sends its own `zoom`. Fed display Hz it asked the radio to tune 3 MHz when the
   *   tuner needed 128, and worse: `centerHz` comes from the server's own SPEC header in hardware
   *   Hz, so the crop maths at the bottom of this file subtracted one scale from the other and
   *   picked bins 125 MHz away from the signal.
   * ★★ SO THE RULE IS THE SAME AS EVERYWHERE ELSE — everything below the boundary is hardware Hz
   *   — and the offset is added back at exactly ONE point: the row handed to the watch, which is
   *   a display. One place in, one place out.
   * ★ 0 when there is no converter, which is every case but one and is the identity. */
  func start(url: String, binBandwidth: Double, tuneHz: Double,
             filterLow: Double, filterHigh: Double,
             brightness: Double, contrast: Double, convOffsetHz: Double = 0) {
    stop()
    self.convOffsetHz = convOffsetHz
    self.binBandwidth = binBandwidth
    self.tuneHz = tuneHz
    self.centerHz = tuneHz
    self.filterLow = filterLow
    self.filterHigh = filterHigh
    self.brightness = brightness
    self.contrast = contrast
    self.bins = []
    self.currentUrl = url
    // ★ A fresh feed adopts its first range outright rather than slewing from whatever the last lock left behind.
    queue.async { [level] in level.reset(adoptNext: true) }
    guard let u = URL(string: url) else { NSLog("[WatchSpec] bad url"); return }

    let secure = (u.scheme == "wss")
    let params: NWParameters = secure ? .tls : .tcp
    let ws = NWProtocolWebSocket.Options()
    ws.autoReplyPing = true
    params.defaultProtocolStack.applicationProtocols.insert(ws, at: 0)

    gen &+= 1
    let g = gen
    let c = NWConnection(to: .url(u), using: params)
    conn = c
    running = true
    c.stateUpdateHandler = { [weak self] state in
      guard let self, self.gen == g else { return }
      switch state {
      case .ready:
        NSLog("[WatchSpec] connected")
        self.lastFrameAt = ProcessInfo.processInfo.systemUptime   // grace before the first frame
        self.subscribe(c)
        self.receive(c, g)
        self.startPing(c, g)
        self.startWatchdog(g)
      case .failed(let e):
        NSLog("[WatchSpec] failed: \(e)")
        self.scheduleReopen(g)
      case .cancelled:
        break
      default:
        break
      }
    }
    c.start(queue: queue)
  }

  func stop() {
    gen &+= 1
    pingTimer?.cancel(); pingTimer = nil
    watchdog?.cancel(); watchdog = nil
    recenterWork?.cancel(); recenterWork = nil
    conn?.cancel(); conn = nil
    running = false
  }

  /// STARVATION WATCHDOG. A spectrum WS can go HALF-OPEN — it stops delivering frames but
  /// never fires .failed or a receive error (the "zombie socket" the JS client also guards
  /// against). Without this the waterfall just freezes and the wrist shows "iPhone not
  /// responding" while tuning still works. So: if no SPEC frame has landed for a few seconds
  /// while we believe we're connected, tear the socket down and reopen. Runs on our own queue
  /// (kept alive with the app by the audio assertion), so it fires even while locked.
  private func startWatchdog(_ g: Int) {
    let t = DispatchSource.makeTimerSource(queue: queue)
    t.schedule(deadline: .now() + 2, repeating: 2)
    t.setEventHandler { [weak self] in
      guard let self, self.gen == g, self.running, self.conn != nil else { return }
      let idle = ProcessInfo.processInfo.systemUptime - self.lastFrameAt
      if idle > 4 {
        NSLog("[WatchSpec] STALLED (%.1fs no frames) — reopening", idle)
        self.scheduleReopen(g)     // cancels the dead socket + reopens after a beat
      }
    }
    watchdog?.cancel()
    watchdog = t
    t.resume()
  }

  /// The phone's waterfall settings — the same ones watchProvider mirrors into its JS SignalProcessor
  /// (autoContrast, wfBrightness dB, spatial smooth, manual range), so the locked row matches the unlocked one.
  func setLevels(autoContrast: Double, wfBrightness: Double, spatialSmooth: Bool,
                 manual: Bool, manualMinDb: Double, manualMaxDb: Double) {
    queue.async { [level] in
      if autoContrast.isFinite { level.autoContrast = autoContrast }
      if wfBrightness.isFinite { level.brightDb = wfBrightness }
      level.spatialSmooth = spatialSmooth
      level.manualRange = manual && manualMinDb.isFinite && manualMaxDb.isFinite
        ? (manualMinDb, manualMaxDb) : nil
    }
  }

  /// The watch crown retuned while locked.
  ///
  /// The crop follows `tuneHz` LOCALLY and immediately — no server command per tune. That's
  /// the fix for the saturation: re-centering the server on every tune (a round trip + config
  /// echo + re-crop, on top of the per-tune audio retune) piled up and choked the phone on a
  /// fast spin. Instead we re-centre the server ONCE, after tuning SETTLES — the waterfall
  /// still follows (the crop is always centred on tuneHz, so no snap), but the mid-spin churn
  /// is gone.
  func retune(tuneHz: Double) {
    queue.async { [weak self] in
      guard let self else { return }
      self.tuneHz = tuneHz        // local crop follows now; server view re-centres on settle
      self.lastRetuneAt = ProcessInfo.processInfo.systemUptime
      self.armRecenter()
    }
  }

  private var lastRetuneAt: Double = 0
  private var lastRowSentAt: Double = 0

  private var recenterWork: DispatchWorkItem?
  private func armRecenter() {
    recenterWork?.cancel()
    let work = DispatchWorkItem { [weak self] in
      guard let self, let c = self.conn else { return }
      let viewSpan = Double(self.bins.count) * self.binBandwidth
      // Only worth a round trip if the VFO has drifted meaningfully off the view centre.
      if viewSpan <= 0 || abs(self.tuneHz - self.centerHz) > viewSpan * 0.15 {
        self.subscribe(c)
      }
    }
    recenterWork = work
    queue.asyncAfter(deadline: .now() + 0.35, execute: work)   // ~settle after the spin stops
  }

  // ── Server protocol ───────────────────────────────────────────────────────────

  /// Subscribe / recentre. Same `zoom` message the JS client sends on open, plus a
  /// `set_rate` so the server only polls fast enough for the wrist — battery, not frames.
  private func subscribe(_ c: NWConnection) {
    sendText(c, ["type": "zoom",
                 "frequency": Int(tuneHz.rounded()),
                 "binBandwidth": Int(binBandwidth.rounded())])
    // ~10fps is all the watch draws; ask the server to poll at a third rate.
    sendText(c, ["type": "set_rate", "divisor": 3])
  }

  private func startPing(_ c: NWConnection, _ g: Int) {
    let t = DispatchSource.makeTimerSource(queue: queue)
    t.schedule(deadline: .now() + 5, repeating: 5)
    t.setEventHandler { [weak self] in
      guard let self, self.gen == g else { return }
      self.sendText(c, ["type": "ping"])
    }
    pingTimer?.cancel()
    pingTimer = t
    t.resume()
  }

  private func sendText(_ c: NWConnection, _ dict: [String: Any]) {
    guard let d = try? JSONSerialization.data(withJSONObject: dict) else { return }
    let meta = NWProtocolWebSocket.Metadata(opcode: .text)
    let ctx = NWConnection.ContentContext(identifier: "t", metadata: [meta])
    c.send(content: d, contentContext: ctx, isComplete: true, completion: .contentProcessed { _ in })
  }

  private func scheduleReopen(_ g: Int) {
    guard gen == g, running else { return }
    conn?.cancel(); conn = nil          // cancel the (possibly half-open) socket, not just drop it
    let url = currentUrl
    let bb = binBandwidth, t = tuneHz, fl = filterLow, fh = filterHigh, br = brightness, co = contrast
    queue.asyncAfter(deadline: .now() + 1) { [weak self] in
      guard let self, self.running, self.gen == g else { return }
      self.start(url: url, binBandwidth: bb, tuneHz: t, filterLow: fl, filterHigh: fh,
                 brightness: br, contrast: co)
    }
  }

  private func receive(_ c: NWConnection, _ g: Int) {
    c.receiveMessage { [weak self] data, context, _, error in
      guard let self, self.gen == g, self.conn === c else { return }
      if error != nil { self.scheduleReopen(g); return }
      let op = (context?.protocolMetadata(definition: NWProtocolWebSocket.definition)
                as? NWProtocolWebSocket.Metadata)?.opcode
      if op == .binary, let data { self.parseSpec(data) }
      // Text = config/pong; geometry we care about (binBandwidth) is handed over by JS,
      // and centre rides the binary header, so we can ignore text here.
      self.receive(c, g)
    }
  }

  // ── SPEC frame decode (see UberSDRClient binary format) ────────────────────────
  //
  //  Header 22B: "SPEC"(4) ver(1) flags(1) ts(u64 LE) freq(u64 LE)
  //  flags: 0x01 full f32, 0x02 delta f32, 0x03 full u8, 0x04 delta u8  (we ask for u8)
  //  full:  binCount × elem ;  delta: u16 count, then count × {u16 idx, elem}
  //  u8: dBFS = value − 256
  private func parseSpec(_ d: Data) {
    guard d.count >= 22 else { return }
    let b = [UInt8](d)
    // magic "SPEC"
    guard b[0] == 0x53, b[1] == 0x50, b[2] == 0x45, b[3] == 0x43 else { return }
    lastFrameAt = ProcessInfo.processInfo.systemUptime   // fed the watchdog: we're alive
    let flags = b[5]
    // frequency (spectrum centre) is bytes 14..21, u64 LE
    var f: UInt64 = 0
    for i in 0..<8 { f |= UInt64(b[14 + i]) << (8 * i) }
    // ★★ The centre is a server claim: 0…100 GHz or the frame is refused. A wild u64 here used to
    //    flow into Int(floor(...)) in the crop below.
    let fc = Double(f)
    guard fc.isFinite, fc <= 1e11 else { return }
    centerHz = fc

    let isDelta = (flags == 0x02 || flags == 0x04)
    let isU8    = (flags == 0x03 || flags == 0x04)
    let elem    = isU8 ? 1 : 4
    let body    = 22

    func decodeElem(_ off: Int) -> Double {
      if isU8 { return Double(b[off]) - 256.0 }         // u8 → dBFS
      var u: UInt32 = 0
      for i in 0..<4 { u |= UInt32(b[off + i]) << (8 * i) }
      // ★★ A NaN/Inf bin would poison the floor/ceil EMAs below FOREVER (NaN never decays out
      //    of an average) — it becomes the quietest plausible value instead, and finite values
      //    are clamped to a sane dB range.
      let v = Double(Float(bitPattern: u))
      return v.isFinite ? max(-300, min(100, v)) : -300
    }

    if isDelta {
      guard bins.count > 0, d.count >= body + 2 else { return }   // need a full frame first
      var p = body
      let count = Int(b[p]) | (Int(b[p + 1]) << 8); p += 2
      for _ in 0..<count {
        guard p + 2 + elem <= b.count else { break }
        let idx = Int(b[p]) | (Int(b[p + 1]) << 8); p += 2
        if idx < bins.count { bins[idx] = decodeElem(p) }
        p += elem
      }
    } else {
      let n = (b.count - body) / elem
      guard n > 1 else { return }
      var out = [Double](repeating: 0, count: n)
      var p = body
      for i in 0..<n { out[i] = decodeElem(p); p += elem }
      bins = out
    }

    buildAndSendRow()
  }

  // ── The phone's auto-level + VFO crop → the watch row ───────────────────────────
  private func buildAndSendRow() {
    let n = bins.count
    guard n > 1, binBandwidth > 0 else { return }

    // WHILE ACTIVELY TUNING, get out of the way of the frequency echoes. Rows, crown commands
    // and state all share WCSession; at full row rate during a fast spin the link wedges and
    // the readout lags/snaps. You're not reading the waterfall mid-spin anyway — so throttle
    // rows hard until tuning settles, freeing the link for the frequency. Snaps back to full
    // rate the instant the crown stops.
    let now = ProcessInfo.processInfo.systemUptime
    // 10 rows/sec, matching the JS path (MIN_ROW_MS = 60) — Stuart's BT rule. 60ms clears the ~100ms
    // locked-feed interval so every frame passes (see watchProvider's tuning notes); Buddy tells its
    // WaterfallBuffer the rate (rowFps=10) so it stays smooth. NO tune throttle: backing rows off
    // during a spin STARVED the buffer and froze the waterfall while tuning.
    if now - lastRowSentAt < 0.06 { return }
    lastRowSentAt = now

    // Meter only (unchanged): EMA the per-frame min/max for the pill's rough level.
    var lo = bins[0], hi = bins[0]
    for v in bins { if v < lo { lo = v }; if v > hi { hi = v } }
    let a = 0.1
    floorDb = floorDb * (1 - a) + lo * a
    ceilDb  = ceilDb  * (1 - a) + hi * a
    let range = max(6.0, ceilDb - floorDb)          // never divide by ~0 on a flat band

    // ★★★ THE ROW: the phone's auto-level over the whole frame, exactly as watchProvider.onSpectrum runs the JS
    //   SignalProcessor (process(bins, centerHz, bwHz)) — then the same VFO crop as its sendRow. The HF gate of the
    //   few-giants rule reads the DISPLAY centre (hardware + converter offset), as the JS side sees it.
    let binHz = binBandwidth
    let bwHz = Double(n) * binHz
    if frameF.count != n { frameF = [Float](repeating: 0, count: n) }
    for i in 0..<n { frameF[i] = Float(bins[i]) }   // the JS frame is a Float32Array
    let full = level.process(frameF, centerHz: centerHz + convOffsetHz, bwHz: bwHz,
                             nowMs: ProcessInfo.processInfo.systemUptime * 1000)
    guard full.count == n else { return }

    // VFO-centred, peak-preserving crop to the watch width — ported from watchProvider.sendRow.
    let filtW = abs(filterHigh - filterLow)
    // A readable blob: ~3× the passband, but never sharper than the source bins.
    let wanted = (filtW > 0 ? filtW : 3000) * 3
    let floorSpan = Double(Self.watchBins) * binHz
    let span = min(bwHz, max(wanted, floorSpan))
    let centreBin = (tuneHz - centerHz) / binHz + Double(n) / 2
    let halfBins = span / binHz / 2
    let start = centreBin - halfBins
    let step = (halfBins * 2) / Double(Self.watchBins)
    // ★★ tuneHz/filter/binBandwidth come over the bridge and centerHz off the wire; a NaN or a
    //    huge value here would trap Int(floor(...)) or spin the inner loop for billions of bins.
    guard start.isFinite, step.isFinite, step > 0, abs(start) < 1e12 else { return }
    let lim = Double(n)

    var row = [UInt8](repeating: 0, count: Self.watchBins)
    for x in 0..<Self.watchBins {
      // Clamped to just outside the bin range: indices are clamped anyway, so this only bounds
      // the loop, it does not change what is drawn.
      let s0 = max(-1, min(lim, start + Double(x) * step))
      let s1 = max(-1, min(lim + 1, start + Double(x) * step + step))
      var i0 = Int(floor(s0))
      let i1 = max(i0 + 1, Int(ceil(s1)))
      var peak: UInt8 = 0
      while i0 < i1 {
        let v = full[i0 < 0 ? 0 : (i0 >= n ? n - 1 : i0)]
        if v > peak { peak = v }
        i0 += 1
      }
      row[x] = peak
    }

    // Signal readout for the pill/meter: peak within the passband, as a rough level.
    let peakDb = ceilDb
    let meterLevel = max(0, min(1, (peakDb - floorDb) / range))
    let meter = String(format: "%.0fdB", peakDb - floorDb)

    // ★ THE ONE PLACE THE OFFSET GOES BACK ON. Everything above is hardware Hz, matching the
    //   server's own SPEC headers; the wrist shows what the listener tuned to. See start().
    onRow?(Data(row), tuneHz + convOffsetHz, span, peakDb - floorDb, meterLevel,
           filterLow, filterHigh, meter)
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
