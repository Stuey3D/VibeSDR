import Foundation
import WatchConnectivity

/// Phone end of the watch pipe.
///
/// The watch is a thin client: it draws what we send and sends back deltas. All
/// state (frequency, mode, step, gain) and all DSP stay here — the watch binary
/// contains no DSP or codec at all, which also keeps the licensing story clean.
///
/// Shaped after VibeCarPlayData: JS pushes display state down, and commands come
/// back up as a single RN event that SDRScreen routes into its existing
/// onTuneHzRef / onModeRef handlers.
@objc(VibeWatchModule)
class VibeWatchModule: RCTEventEmitter, WCSessionDelegate {

  private var session: WCSession?

  private var hasListeners = false

  /* ★★★ COMMANDS THAT ARRIVE BEFORE JAVASCRIPT IS AWAKE MUST WAIT, NOT VANISH.
   *
   *  A message from the watch WAKES the iOS app in the background — that is what makes Buddy work
   *  with the phone in a pocket. But the wake and the React Native bridge are not the same event:
   *  didReceiveMessage fires immediately, while startObserving() happens whenever JS finishes
   *  mounting. In that window `hasListeners` is false and the command was simply dropped.
   *
   *  ★★ IT LOOKED LIKE A DIRECTORY BUG BECAUSE OF WHAT SURVIVES THE RACE. Connecting works cold:
   *     the app's own boot decides what to connect to once JS is up, so the watch's command being
   *     lost costs nothing. A `browse` has no such second chance — nothing else asks for a
   *     directory — so it disappeared, the watch spun to its timeout and fell back to "open
   *     VibeSDR". Stuart, 2026-08-28: "I was only able to view the directories when another server
   *     was playing", i.e. only when the bridge happened to be up already.
   *
   *  ★ BOUNDED, OLDEST DROPPED FIRST. A handful covers a wake; keeping more would replay stale
   *    intent minutes later, which is the fault the chat replay was deleted for. */
  private var pendingCmds: [[String: Any]] = []
  private static let kMaxPendingCmds = 8

  /// When the watch last sent us anything.
  ///
  /// `WCSession.isReachable` on the PHONE goes stale — most reliably after the app
  /// is replaced under a live session — and the two directions are not symmetric:
  /// a message FROM the watch wakes the phone regardless, but the phone only sends
  /// when this flag says reachable. So one stale flag kills the entire downlink
  /// while the crown carries on tuning, which is exactly what we saw.
  ///
  /// A command arriving from the watch is PROOF the watch is there and listening —
  /// better proof than the flag. Same lesson as the lock-screen bug: recency beats
  /// flags, because recency cannot desync.
  private var lastWatchMsgAt = Date.distantPast

  /// Consecutive phone->watch send failures.
  ///
  /// WCSession's interactive messages require `isReachable`, and when it is false they
  /// are DROPPED SILENTLY — we passed no error handler, so the phone shouted into a
  /// void and never learned. That is the ONE-WAY LINK: the watch's messages still wake
  /// the phone (so the crown tunes perfectly), while nothing we send ever arrives.
  ///
  /// A transport hop can leave the session in that state. Count the failures, and once
  /// it's clearly not a blip, REBUILD the session.
  private var sendFails = 0
  private var lastReviveAt = Date.distantPast

  /// The link is one-way and it isn't recovering. Re-activate WCSession.
  ///
  /// Cheap and safe (activating an active session is a no-op), and it is the only lever
  /// we have: there is no API to force reachability, and the delegate callback that
  /// should have told us is exactly the one that lied.
  private func reviveSession() {
    guard Date().timeIntervalSince(lastReviveAt) > 5 else { return }
    lastReviveAt = Date()
    sendFails = 0
    NSLog("[VibeWatch] link one-way — re-activating WCSession")
    let s = WCSession.default
    s.delegate = self
    s.activate()
    session = s
  }

  /// Only FAILURES are observable — `sendMessageData` has no success callback, so we
  /// can't count successes. Instead the run decays: a failure long after the last one
  /// starts a fresh count, so an occasional drop never accumulates into a false alarm,
  /// while a genuinely one-way link piles up fast (we send ~16 rows a second).
  private var lastFailAt = Date.distantPast
  /// When the link is believed dead, the last time a row was sent anyway to find out. See
  /// pushWatchRow: a downlink that refuses to try can never learn that it is working again.
  private var lastDeadProbeAt = Date.distantPast

  private func noteSendFailure() {
    if Date().timeIntervalSince(lastFailAt) > 3 { sendFails = 0 }
    lastFailAt = Date()
    sendFails += 1
    if sendFails >= 15 { reviveSession() }   // ~1s of solid failure at row rate
  }

  private var linkAlive: Bool {
    if session?.isReachable == true { return true }
    return Date().timeIntervalSince(lastWatchMsgAt) < 10
  }

  private func sawWatch() {
    // A message from the watch is PROOF it is there — better proof than any flag. If
    // the phone had written the link off (a stale isReachable, a Bluetooth<->Wi-Fi
    // hop), that proof must REVIVE it IMMEDIATELY, not wait for the next poll to
    // notice. This is what turned a momentary transport blip into a permanently dead
    // downlink: the flag went false, nothing was obliged to flip it back, and the wrist
    // sat there tuning perfectly with no waterfall.
    let wasDead = !linkAlive
    lastWatchMsgAt = Date()
    if wasDead, hasListeners {
      sendEvent(withName: "VibeWatchState", body: ["reachable": true])
    }
  }

  /// BACKPRESSURE. Is a row still in flight?
  ///
  /// WCSession QUEUES what it can't deliver and drains the backlog later — it does
  /// not drop. So firing rows at 10fps into a stalled link builds a queue, and the
  /// watch then faithfully renders a view of the radio from half a minute ago: it
  /// showed 648kHz while the phone was on 4582, and "caught up" ~30s later. Nothing
  /// was stale at the source; we had simply buried the channel.
  ///
  /// So: bound the number of rows in flight and DROP the rest rather than queue
  /// them. A dropped row is invisible on a scrolling waterfall; a backed-up queue
  /// is thirty seconds of lag.
  ///
  /// A small amount of PIPELINING (not one-at-a-time): the send rate would
  /// otherwise equal the WCSession round trip exactly, leaving no headroom if a
  /// single reply is slow. Two in flight hides that without letting a queue build
  /// — the backlog we're guarding against took THIRTY seconds to drain, and two
  /// rows is 0.2s.
  /// Bytes reserved for the meter text inside each row blob.
  static let meterBytes = 12

  // ── BATCHING: WE ARE ABUSING AN RPC CHANNEL AS A DATA PIPE ─────────────────
  //
  // The bandwidth was never the problem — a row is 317 bytes, so even at 16/sec that's
  // ~5 KB/s, which Bluetooth doesn't notice. THE MESSAGE RATE is the problem.
  // `WCSession.sendMessage` is Apple's INTERACTIVE messaging channel: individually
  // framed, individually queued, meant for occasional request/response between two
  // foregrounded apps. We were making SIXTEEN separate calls a second, forever.
  //
  // That is a long way outside its design envelope, and it explains everything we kept
  // rediscovering: the 30-second backlog, the wedged sessions, the link that silently
  // goes one-way after a transport hop. We kept finding new ways for it to break
  // because we were over-driving it.
  //
  // So: send FEWER, BIGGER messages. Two rows per message at 10fps = 5 messages/sec
  // instead of 16 — a third of the calls, the same data, no rows lost. The watch's
  // jitter buffer was built to absorb bursty arrivals, so a pair landing together is
  // exactly what it already expects.
  //
  // The cost is one row of latency (~100ms). That is a real cost — we spent tonight
  // cutting lag — but a link that stays up is worth more than 100ms.
  // 2. Tried 3 to cut the WCSession message rate, but the extra row of latency read as
  // "molasses" on the wrist (Stuart 2026-07-17) — the responsiveness is worth more than the
  // message saving. Do NOT raise this without re-checking the feel.
  private static let rowsPerMessage = 2
  private var pendingRows: [Data] = []
  /// Serialises row batching/sending across the JS `sendRow` caller and the native
  /// forwarder caller (different threads) — see pushWatchRow.
  private let watchSendQueue = DispatchQueue(label: "com.vibesdr.watchsend")

  // ── NO ACK-BASED BACKPRESSURE. Rows are FIRE-AND-FORGET. ─────────────────────
  //
  // This was tried, defended for two hours, and REVERTED. Don't put it back.
  //
  // The reasoning was sound and the result was awful. Requiring an acknowledgement
  // before sending the next row makes the send rate a hostage to the WCSession
  // round trip, and every variant degraded: 1 slot gave a 1fps waterfall; 2 slots
  // healing after 2s degraded into "send 2, block, wait, send 2" — a throttle that
  // punishes a slow link by making it slower; widening it further only made the
  // connection thrash and take seconds to establish.
  //
  // It was added to cure ONE incident — a 30-second backlog after a numpad tune —
  // and the cure was permanently worse than the disease. Fire-and-forget is the
  // configuration that measured ~240ms between rows and that the user called
  // "lovely and responsive".
  //
  // If the backlog ever returns, fix it where it belongs: throttle at SOURCE
  // (MIN_ROW_MS in watchProvider), and let the watch's own jitter buffer drop what
  // it can't use. Do NOT try to make WCSession behave like a flow-controlled pipe.
  // It isn't one.

  /// The live module instance, so the app-lifecycle hooks (which run in AppDelegate/
  /// SceneDelegate, not React) can reach the WCSession to fire a goodbye.
  static weak var shared: VibeWatchModule?

  /// Persisted the instant the user swipes the app closed. On the next launch — which the
  /// watch's heartbeat can trigger HEADLESS, in the background — JS reads this and refuses to
  /// auto-connect + start audio (which is what dumped SDR audio out the speaker mid-call).
  /// Cleared when the user genuinely foregrounds the app (or taps Reopen on the wrist).
  private static let closedKey = "vibe.phoneClosedByUser"

  override init() {
    super.init()
    Self.shared = self
    guard WCSession.isSupported() else { return }
    let s = WCSession.default
    s.delegate = self
    s.activate()
    session = s
  }

  /// Called from applicationWillTerminate / sceneDidDisconnect. Sends a GOODBYE the watch can
  /// trust, and marks the deliberate close. transferUserInfo (NOT sendMessage) because the
  /// process is dying: it is queued to the WCSession daemon and delivered even after we're gone,
  /// where a fire-and-forget sendMessage would be dropped mid-flight.
  /* ★★★ A SCENE DISCONNECT IS NOT NECESSARILY A USER SWIPE, AND WE WERE TREATING IT AS ONE.
   *
   *  This is called from sceneDidDisconnect, whose comment says "the user swiped the app out of
   *  the switcher" — but iOS ALSO disconnects a scene on its own account, to reclaim UI resources
   *  from an app that is still running in the background. Ours is exactly such an app: while Buddy
   *  drives it, audio keeps the process alive with no UI on screen, which is the textbook case for
   *  the system taking the scene away.
   *  ★★ AND THE FLAG IT SETS IS LOAD-BEARING. `phoneClosedByUser` makes the next headless boot
   *     refuse to auto-connect and report "closed" to the wrist — deliberately, so a stray
   *     heartbeat cannot pour SDR audio out mid-call. Set it wrongly and Buddy is told the phone
   *     is shut when it is sitting there working, which is a candidate for "it takes two goes".
   *  ★★★ SO ASK THE ONE QUESTION THAT CANNOT LIE: ARE WE STILL HERE? A user swipe kills the
   *     process — nothing of ours runs a moment later. A system scene release does not. So set
   *     the flag now (the process may be about to die, and that write must land), then check back
   *     shortly: if this block runs at all, we were not killed, and the flag was wrong.
   *  ★ Two seconds is far longer than a termination takes and short enough to be corrected before
   *    any wake could read it. A suspended app would not run the timer either — but a suspended
   *    app is not serving audio, and the case this protects is precisely the one where we are. */
  @objc static func sceneDisconnected() {
    appWillTerminate()
    DispatchQueue.main.asyncAfter(deadline: .now() + 2) {
      guard UserDefaults.standard.bool(forKey: closedKey) else { return }
      UserDefaults.standard.set(false, forKey: closedKey)
      NSLog("[VibeWatch] scene disconnected but we are still running — not a user close")
    }
  }

  @objc static func appWillTerminate() {
    let s = WCSession.default
    /* ★★★ THE LATCH IS ONLY FOR A PHONE A WATCH CAN RELAUNCH (2026-11-03). Set on every quit, it stopped the Mac
     *  (no watch, and it opens already active, so nothing cleared it) auto-connecting to the default server on
     *  EVERY open. No paired watch with Buddy installed → nothing can relaunch us headless → no latch. */
    guard WCSession.isSupported(), s.activationState == .activated, s.isPaired, s.isWatchAppInstalled else {
      UserDefaults.standard.set(false, forKey: closedKey)
      return
    }
    UserDefaults.standard.set(true, forKey: closedKey)
    s.transferUserInfo(["k": "goodbye"])
    if s.isReachable { s.sendMessage(["k": "goodbye"], replyHandler: nil, errorHandler: nil) }
    /* ★★★ AND CORRECT THE THING THE WATCH READS WHEN NOBODY IS AWAKE. The application context
     *   OUTLIVES this process — see sendPhone — so a phone that dies holding "ready" would tell the
     *   next Buddy launch it is playing. The goodbye above needs a live link or a queue drain; this
     *   is a plain overwrite of a value the system already holds, and it is the LAST word either
     *   way. (Not throttled: there is no next time.) */
    try? s.updateApplicationContext(["k": "phone", "st": "closed",
                                     "t": Date().timeIntervalSince1970])
  }

  /// JS reads this on a headless (background) boot to decide whether to auto-connect.
  @objc(isClosedByUser:rejecter:)
  func isClosedByUser(_ resolve: RCTPromiseResolveBlock, rejecter reject: RCTPromiseRejectBlock) {
    resolve(UserDefaults.standard.bool(forKey: Self.closedKey))
  }

  /// Cleared by JS once the user has genuinely returned (foreground) or pressed Reopen.
  @objc func clearClosedByUser() {
    UserDefaults.standard.set(false, forKey: Self.closedKey)
  }

  override static func requiresMainQueueSetup() -> Bool { return false }
  override func supportedEvents() -> [String]! { return ["VibeWatchCommand", "VibeWatchState"] }
  override func startObserving() {
    hasListeners = true
    // ★ Flush what arrived while we were waking. Taken and cleared first, so a failure delivering
    //   one cannot leave the rest queued to replay later.
    let queued = pendingCmds
    pendingCmds.removeAll()
    for body in queued { sendEvent(withName: "VibeWatchCommand", body: body) }
    if !queued.isEmpty {
      NSLog("[VibeWatch] delivered %d command(s) queued before JS was ready", queued.count)
    }
  }
  override func stopObserving() { hasListeners = false }

  // MARK: - Phone -> Watch

  /// True only when the watch app is actually in the foreground with a live
  /// link. JS gates row sending on this: streaming to a backgrounded watch
  /// burns battery for pixels nobody sees, and Apple frowns on it.
  @objc(isReachable:rejecter:)
  func isReachable(_ resolve: RCTPromiseResolveBlock, rejecter reject: RCTPromiseRejectBlock) {
    resolve(linkAlive)
  }

  /// One waterfall row, already cropped to the VFO-centred window and quantised
  /// to 0-255 with the phone's brightness/contrast/gain baked in.
  /// Rows go as RAW BINARY, not as a dictionary.
  ///
  /// WCSession is an interactive-message channel, not a pipe. A dictionary message
  /// has to be plist-serialised on every send; at 10fps that cost is real, and
  /// flooding the channel makes it queue and then deliver in BURSTS — which showed
  /// up as the watch's frequency freezing while the phone tuned. sendMessageData
  /// hands over a flat blob and skips all of it.
  ///
  /// Layout (little-endian): u8 kind=1, then f64 freq, span, snr, level, lo, hi,
  /// then the row bytes.
  /// The meter text rides HERE, in the row, in a fixed 12-byte field.
  ///
  /// It had a message of its own and that wedged the downlink while the phone was
  /// LOCKED — the text changes every frame, so it became a continuous ~4/sec stream
  /// on top of the rows, and WCSession queues rather than drops. The row is already
  /// going out every frame. 12 bytes, null-padded ("S9+40", "-72dB" — they're short).
  /// VOLUME GETS ITS OWN MESSAGE, and it must.
  ///
  /// It first rode the `state` echo — and that echo carries an INVARIANT the watch
  /// depends on: only the SDR screen sends `state`, so receiving one is proof we are no
  /// longer on an FM-DX server (WatchLink `isFmdx = false`). Volume broke it. The system
  /// volume changes on EVERY screen, so a volume echo from the FM-DX screen sent a
  /// `state` message — and the watch obediently threw away the FM-DX view and jumped to
  /// the waterfall, mid-turn, while the crown was being rolled.
  ///
  /// So this message asserts NOTHING about which screen the phone is on. It is a fact
  /// about the device, not about the session. It is also transition-only (both callers
  /// early-return when the value is unchanged), so it can never become a stream.
  @objc(sendVolume:muted:)
  func sendVolume(_ vol: NSNumber, muted: Bool) {
    guard let s = session, linkAlive else { return }
    s.sendMessage(["k": "vol", "vo": vol.doubleValue, "mu": muted],
                  replyHandler: nil, errorHandler: nil)
  }

  @objc(sendRow:freq:span:snr:level:lo:hi:meter:sql:)
  func sendRow(_ rowB64: String, freq: NSNumber, span: NSNumber, snr: NSNumber,
               level: NSNumber, lo: NSNumber, hi: NSNumber, meter: String, sql: NSNumber) {
    // The FOREGROUND path (JS produces the row). When a watch is attached and the phone
    // LOCKS, JS stops and the native WatchSpectrumForwarder produces rows instead (which
    // also land in pushWatchRow) — same wire format, off the throttled JS thread.
    guard let row = Data(base64Encoded: rowB64) else { return }
    pushWatchRow(row, freq: freq.doubleValue, span: span.doubleValue, snr: snr.doubleValue,
                 level: level.doubleValue, lo: lo.doubleValue, hi: hi.doubleValue, meter: meter,
                 sql: sql.doubleValue)
  }

  /// The shared row sender — one 256-byte row + its header, batched and sent over
  /// WCSession. Called by BOTH the JS `sendRow` (foreground) and the native forwarder
  /// (locked). Serialised on its own queue so the two callers (different threads) can't
  /// race on `pendingRows`; in practice they're mutually exclusive (handoff), this is
  /// belt-and-braces.
  func pushWatchRow(_ row: Data, freq: Double, span: Double, snr: Double,
                    level: Double, lo: Double, hi: Double, meter: String, sql: Double = -1) {
    watchSendQueue.async { [weak self] in
      guard let self, let s = self.session else { return }
      /* ★★★ NO ATTEMPT MEANS NO ERROR MEANS NO RECOVERY — a stall that sustains itself.
       *  This used to `return` whenever `linkAlive` was false, and that is a trap rather than a
       *  saving: the error handler below is what feeds noteSendFailure, and fifteen failures are
       *  what call reviveSession. Refusing to send removes the only evidence the recovery runs on,
       *  so the downlink stays dead until the WATCH happens to say something (see sawWatch) — which
       *  is precisely why Stuart finds that "wrist down and up often resurrects the spectrum": a
       *  wrist-raise makes Buddy ping, and the ping is what revives the phone's opinion of a link
       *  that was fine all along.
       *  ★★ So when the link looks dead, still probe it — just not at ten frames a second. One row
       *     per second is nothing on the wire and it is the phone's own way of finding out, rather
       *     than waiting to be told. If it gets through, the waterfall simply resumes; if it does
       *     not, the failures now accumulate towards a revive that previously could not happen. */
      if !self.linkAlive {
        if Date().timeIntervalSince(self.lastDeadProbeAt) < 1.0 { return }
        self.lastDeadProbeAt = Date()
      }

      var blob = Data(capacity: 8 * 7 + Self.meterBytes + row.count)
      for v in [freq, span, snr, level, lo, hi, sql] {
        var d = v.bitPattern.littleEndian
        withUnsafeBytes(of: &d) { blob.append(contentsOf: $0) }
      }
      // Fixed-width so the watch can slice the row off without a length field.
      var mt = Array(meter.utf8.prefix(Self.meterBytes))
      mt.append(contentsOf: [UInt8](repeating: 0, count: Self.meterBytes - mt.count))
      blob.append(contentsOf: mt)
      blob.append(row)

      // Hold it back until we have a pair (see rowsPerMessage).
      self.pendingRows.append(blob)
      guard self.pendingRows.count >= Self.rowsPerMessage else { return }

      // kind 2 = a BATCH: [2][count][block][block…].
      var batch = Data(capacity: 2 + self.pendingRows.reduce(0) { $0 + $1.count })
      batch.append(2)
      batch.append(UInt8(self.pendingRows.count))
      for b in self.pendingRows { batch.append(b) }
      self.pendingRows.removeAll(keepingCapacity: true)

      // Fire-and-forget (a dropped row is invisible on a scrolling waterfall). The error
      // handler is our only signal the link has gone one-way.
      s.sendMessageData(batch, replyHandler: nil, errorHandler: { [weak self] _ in
        self?.noteSendFailure()
      })
    }
  }

  // ── Native spectrum forwarder (locked-pocket path) ──────────────────────────
  //
  // The phone's spectrum WS lives in JS, which iOS throttles the moment the phone locks
  // — so the wrist waterfall went ragged in a pocket while native audio played fine. When
  // a watch is attached and the phone locks, JS hands OFF: it closes its spectrum WS and
  // calls startWatchSpectrum, and this native forwarder feeds the watch off the JS thread.
  // On unlock JS calls stopWatchSpectrum and takes over again — so there is only ever ONE
  // spectrum subscription (battery: this runs ONLY in the broken locked+watch window).
  private let specForwarder = WatchSpectrumForwarder()

  /// `convOffsetHz` — the converter's signed LO, 0 when there is none. `tuneHz` is HARDWARE Hz:
  /// this forwarder talks to the server directly and reads the server's own SPEC headers, so it
  /// lives below the converter boundary. See WatchSpectrumForwarder.start().
  @objc(startWatchSpectrum:binBandwidth:tuneHz:filterLow:filterHigh:brightness:contrast:convOffsetHz:)
  func startWatchSpectrum(_ url: String, binBandwidth: NSNumber, tuneHz: NSNumber,
                          filterLow: NSNumber, filterHigh: NSNumber,
                          brightness: NSNumber, contrast: NSNumber,
                          convOffsetHz: NSNumber) {
    specForwarder.onRow = { [weak self] row, freq, span, snr, level, lo, hi, meter in
      self?.pushWatchRow(row, freq: freq, span: span, snr: snr, level: level,
                         lo: lo, hi: hi, meter: meter)
    }
    specForwarder.start(url: url, binBandwidth: binBandwidth.doubleValue,
                        tuneHz: tuneHz.doubleValue, filterLow: filterLow.doubleValue,
                        filterHigh: filterHigh.doubleValue, brightness: brightness.doubleValue,
                        contrast: contrast.doubleValue, convOffsetHz: convOffsetHz.doubleValue)
  }

  /// ★ b101: the phone's waterfall settings (the ones watchProvider mirrors into its JS SignalProcessor), so the
  /// locked forwarder draws the same row as the unlocked phone. Cheap; JS sends it on every settings change.
  @objc(setWatchSpectrumLevels:wfBrightness:spatialSmooth:manual:manualMinDb:manualMaxDb:)
  func setWatchSpectrumLevels(_ autoContrast: NSNumber, wfBrightness: NSNumber, spatialSmooth: NSNumber,
                              manual: NSNumber, manualMinDb: NSNumber, manualMaxDb: NSNumber) {
    specForwarder.setLevels(autoContrast: autoContrast.doubleValue, wfBrightness: wfBrightness.doubleValue,
                            spatialSmooth: spatialSmooth.boolValue, manual: manual.boolValue,
                            manualMinDb: manualMinDb.doubleValue, manualMaxDb: manualMaxDb.doubleValue)
  }

  @objc(retuneWatchSpectrum:)
  func retuneWatchSpectrum(_ tuneHz: NSNumber) {
    specForwarder.retune(tuneHz: tuneHz.doubleValue)
  }

  @objc func stopWatchSpectrum() {
    specForwarder.stop()
  }

  /// FM-DX state, as JSON. A different SCREEN on the watch, not a variant of the
  /// waterfall — FM-DX has no spectrum at all, so the station is the content.
  ///
  /// JSON rather than a dozen bridge arguments: this payload will keep growing
  /// (PTY, TA, AF...) and a blob absorbs that without touching this signature or
  /// the .m every time.
  @objc(sendFmdx:)
  func sendFmdx(_ json: String) {
    guard let s = session, linkAlive else { return }
    s.sendMessage(["k": "fmdx", "j": json], replyHandler: nil, errorHandler: nil)
  }

  /// ★★ THE SHARED DIAL — who is in the room, who moved it last, and anything said.
  /// Buddy needs this for two reasons that both matter: it is the only way the watch can know the
  /// dial is SHARED (and so must be armed before it will tune), and it carries the canned chat that
  /// is how listeners agree about a tuner none of them owns.
  @objc(sendDial:)
  func sendDial(_ json: String) {
    guard let s = session, linkAlive else { return }
    s.sendMessage(["k": "dial", "j": json], replyHandler: nil, errorHandler: nil)
  }

  /// ★★★ AN ICOM TRANSCEIVER (receive only) — the radio's mode names, FIL1/2/3, the TX / not-answering banner
  /// and the owner-lock verdict, all decided on the phone (icomRadio.icomWatchState). A DURABLE fact about the
  /// receiver, like DAB's: dropped, Buddy would draw a dongle's SQL and BW over a transceiver until something
  /// forced a full flush — so it takes the same transferUserInfo fallback as sendDab. (A late refusal notice is
  /// dropped by Buddy on its `at` stamp.)
  @objc(sendIcom:)
  func sendIcom(_ json: String) {
    guard let s = session else { return }
    let msg = ["k": "icom", "j": json]
    guard linkAlive else { s.transferUserInfo(msg); return }
    s.sendMessage(msg, replyHandler: nil, errorHandler: { _ in s.transferUserInfo(msg) })
  }

  /// OWRX ADS-B — the live aircraft table. A LIST, not a band: the profile IS the
  /// content (1090 MHz), and there is nothing to tune.
  @objc(sendAircraft:)
  func sendAircraft(_ json: String) {
    guard let s = session, linkAlive else { return }
    s.sendMessage(["k": "air", "j": json], replyHandler: nil, errorHandler: nil)
  }

  /// ★★ THE RECEIVER'S OWN POSITION — the ADS-B map's home marker on the watch. Buddy cannot work
  /// this out (it never talks to OWRX), and the phone already has it for its own map. Its OWN
  /// message kind rather than a field on the aircraft table: that table churns every few seconds
  /// and is throttled, while this changes about once a session.
  @objc(sendReceiver:lon:)
  func sendReceiver(_ lat: NSNumber, lon: NSNumber) {
    guard let s = session, linkAlive else { return }
    s.sendMessage(["k": "rx", "la": lat.doubleValue, "lo": lon.doubleValue],
                  replyHandler: nil, errorHandler: nil)
  }

  /* ★★★ THE SESSION CLOCK, ON THE WRIST. A time-limited receiver counts down and then cuts, and
   *   the phone has known how long for months while the watch did not. Stuart, 2026-08-28: someone
   *   "could theoretically cold start connect tune about whilst using headphones and never
   *   realistically take the iPhone out of the pocket" — for that person the countdown is not a
   *   nicety, it is the only warning they will get before the audio stops.
   * ★★ SECONDS, RE-BASED, NOT TICKED. The server's own figure is authoritative; the watch counts
   *   down locally between updates rather than us sending one message a second, which is the same
   *   rule the phone follows and the fix for a timer that drifts. -1 means the server is not timing
   *   this session at all (admin, loopback, unlimited) and MUST NOT read as "zero seconds left". */
  /* ★★★ ASK THE WRIST FOR THE PIN. The phone owns the PIN store and the connect; what it lacked was
   *   any way to ask when the person is not holding it. Stuart, 2026-08-28: "i think we need to be
   *   able to enter the pin without having to pull the iPhone out." An Alert.prompt on a phone in a
   *   pocket is not a prompt, it is a stall — and it is exactly where a watch-driven connect died.
   * ★★ DURABLE, because it is a QUESTION and everything stops until it is answered — the same
   *   lesson sendRadios learned tonight: logging a failed one-shot is not delivering it. */
  @objc(sendPinRequest:)
  func sendPinRequest(_ name: String) {
    guard let s = session else { return }
    let msg: [String: Any] = ["k": "pinreq", "name": name]
    guard linkAlive else { s.transferUserInfo(msg); return }
    s.sendMessage(msg, replyHandler: nil, errorHandler: { _ in s.transferUserInfo(msg) })
  }

  @objc(sendSession:limitMin:)
  func sendSession(_ secsLeft: NSNumber, limitMin: NSNumber) {
    guard let s = session, linkAlive else { return }
    s.sendMessage(["k": "sess", "left": secsLeft.intValue, "lim": limitMin.intValue],
                  replyHandler: nil, errorHandler: nil)
  }

  /// What the PHONE is doing — a boot is not a fault, and the watch should say which.
  /* ★★★ AND IT IS ALSO LEFT WHERE A WATCH CAN READ IT WITHOUT ASKING.
   *
   *  sendMessage only reaches a watch that is reachable AT THIS INSTANT, and the case that matters
   *  is the opposite one: Buddy has just been OPENED and knows nothing. Buddy cannot ask, by design
   *  — a message from the wrist can launch this app headless, which is the hijack the whole
   *  no-auto-cold-boot rule exists to prevent (WatchLink.activate(): no rows yet ⇒ Start screen, no
   *  ping, no boot). So the phone had to volunteer, on a 4 s JS timer, and a phone iOS has
   *  suspended has no timer left to volunteer with. Watch silent by design, phone suspended:
   *  nobody speaks, and Buddy sits on "Start VibeSDR" in front of a phone that is playing.
   *
   *  ★★ updateApplicationContext IS THE ONE CHANNEL THAT NEEDS NEITHER SIDE TO BE AWAKE. The system
   *     holds the latest dictionary and hands it to the watch app when it next activates — so Buddy
   *     reads it locally, sends NOTHING, and wakes NOTHING. It is evidence rather than a question,
   *     which is exactly what the anti-hijack rule leaves room for.
   *  ★★ WITH A TIMESTAMP, because a context OUTLIVES the process that set it. Without one, a phone
   *     closed hours ago would still be claiming "ready". The watch only believes a fresh one; a
   *     stale one says nothing at all and it falls back to the Start screen as before. (The pair are
   *     time-synced to the same source, so the wall clock is usable here to within a second or so.)
   *  ★ Throttled, and NOT gated on linkAlive: the whole point is the watch that is not there yet.
   *    appWillTerminate() overwrites it with "closed" so a phone the user swiped away leaves a
   *    truthful last word rather than a lie that happens to be recent. */
  @objc(sendPhone:)
  func sendPhone(_ status: String) {
    publishPhoneContext(status)
    guard let s = session, linkAlive else { return }
    s.sendMessage(["k": "phone", "st": status], replyHandler: nil, errorHandler: nil)
  }

  private var lastCtxStatus = ""
  private var lastCtxAt = Date.distantPast

  /// Leave the current status where a not-yet-running watch app can read it. See sendPhone.
  private func publishPhoneContext(_ status: String) {
    let s = session ?? WCSession.default
    guard WCSession.isSupported(), s.activationState == .activated else { return }
    // ★ The watch's freshness window is tens of seconds, so re-stating an unchanged status every
    //   5 s is ample; a CHANGE always goes straight out.
    if status == lastCtxStatus, Date().timeIntervalSince(lastCtxAt) < 5 { return }
    lastCtxStatus = status
    lastCtxAt = Date()
    try? s.updateApplicationContext(["k": "phone", "st": status,
                                     "t": Date().timeIntervalSince1970])
  }

  /// The user's FAVOURITE instances. A curated handful — not the 2,000-server
  /// directory, which would be absurd on a wrist. This is what makes the watch
  /// useful when it LAUNCHES the phone and the phone has no default instance: the
  /// wrist can pick one instead of staring at nothing.
  /* ★★★ DURABLE, FOR THE SAME REASON sendRadios IS — see the note below it. This dropped the
   *   favourites on the floor in TWO ways at once: it RETURNED EARLY when the link was not alive,
   *   and when it was, a failed sendMessage went to `errorHandler: nil`. Either way the wrist shows
   *   an empty list, which is indistinguishable from "you have no favourites" — so the one thing
   *   Buddy exists to offer when it wakes a phone with no default instance was simply missing.
   *   Stuart, 2026-09-02: "and no favourites showing."
   * ★ transferUserInfo is QUEUED and delivered when it can be, and the watch routes
   *   didReceiveUserInfo through the same apply(), so nothing on the wrist has to change. */
  @objc(sendFavourites:)
  func sendFavourites(_ json: String) {
    guard let s = session else { return }
    guard linkAlive else { s.transferUserInfo(["k": "favs", "j": json]); return }
    s.sendMessage(["k": "favs", "j": json], replyHandler: nil,
                  errorHandler: { _ in s.transferUserInfo(["k": "favs", "j": json]) })
  }

  /// A directory's servers, fetched by the PHONE on the watch's request. Buddy has no server list of
  /// its own — it mirrors the phone's and connects by referencing these (which the phone caches).
  @objc(sendDirectory:)
  func sendDirectory(_ json: String) {
    /* ★★★ THE SPINNING SERVERS LIST. This is the fault sendRadios below already fixed, left
     *   un-applied to the function its OWN comment cites as the precedent — one rule, two readers,
     *   and the second reader was three lines away.
     *  ★★ It had the error handler the note asks for, and the note is right that a one-shot send
     *     needs one. But LOGGING A FAILURE IS NOT DELIVERING IT: the handler wrote an NSLog — which
     *     on this device is not even readable — and the wrist span for ever. It also returned early
     *     whenever `linkAlive` was false, which is a second silent drop on the same path.
     *  ★★★ MEASURED, 2026-09-02: the phone answered every browse ("dir vibeserver sending 3
     *      servers, 1436B, reachable=true") while Buddy sat spinning, and `watch reachable` was
     *      flapping false→true→false→true across those same seconds. A message posted into that is
     *      a coin toss, and a lost directory has no retry anywhere — the watch asked once.
     *  ★ Same shape as sendRadios: queue it when the link is down, and fall back to the queue when
     *    an immediate send fails. transferUserInfo is delivered when it can be, and the watch
     *    already routes didReceiveUserInfo into the same apply(). */
    guard let s = session else { return }
    let msg: [String: Any] = ["k": "dir", "j": json]
    guard linkAlive else { s.transferUserInfo(msg); return }
    s.sendMessage(msg, replyHandler: nil, errorHandler: { err in
      NSLog("[VibeWatch] sendDirectory failed (%d bytes): %@ — queueing", json.utf8.count,
            err.localizedDescription)
      s.transferUserInfo(msg)
    })
  }

  /// ★ The radios behind a VibeServer front door, for the watch to choose from. See
  ///   watchProvider.sendRadios: the phone stops short of connecting and asks instead.
  @objc(sendRadios:)
  /* ★★★ DURABLE, BECAUSE THIS IS A QUESTION AND THE ANSWER STOPS WITHOUT IT. sendDirectory's note
   *   says a one-shot send needs an error handler; this one HAD the handler and still dropped the
   *   message, because logging a failure is not delivering it. The radio chooser is the phone
   *   asking "which of these?" and then STOPPING — applyInstance releases the picker and reports
   *   idle — so a lost question is a wrist that waits for ever on a phone that is waiting back.
   * ★★ Stuart, 2026-08-28: "entering a multi radio vibe server seems to get stuck at first but then
   *   entering it again the radio selection comes up." The second attempt worked because by then
   *   the link had settled — the classic shape of a message lost while it had not.
   * ★ transferUserInfo is QUEUED and delivered when it can be, and the watch already routes
   *   didReceiveUserInfo into the same apply() as a live message, so nothing else has to change. */
  func sendRadios(_ json: String) {
    guard let s = session else { return }
    guard linkAlive else { s.transferUserInfo(["k": "radios", "j": json]); return }
    s.sendMessage(["k": "radios", "j": json], replyHandler: nil, errorHandler: { err in
      NSLog("[VibeWatch] sendRadios failed (%d bytes): %@ — queued instead",
            json.utf8.count, err.localizedDescription)
      s.transferUserInfo(["k": "radios", "j": json])
    })
  }

  /// The DAB multiplex — ensemble, services, and which one is playing. DAB is a
  /// LIST, not a continuum: you switch service, you never tune.
  ///
  /// ★★★ DURABLE, NOT DROPPED — this is why Buddy's DAB button was "fully missing still" (Stuart,
  ///  2026-09-10) while Jr's worked. This used to `return` when the link was momentarily down, and
  ///  the phone had ALREADY marked the payload sent (watchProvider.flushDab stamps `sentDab`
  ///  before calling in here). So the one message that says "this receiver can do DAB" was thrown
  ///  away and never re-sent: the demodulator list is built from `dab.capable`, so with no `dab`
  ///  at all there is no DAB entry, permanently, until something else forces a full flush.
  /// ★★ A drop is only acceptable for a message the NEXT one supersedes — a spectrum row, a level.
  ///  This is a durable fact about the receiver, so it takes the same `transferUserInfo` fallback
  ///  the favourites and radio list already use: queued by the system and delivered on wake.
  /// ★ Same trap as the note above on line 510 — one rule, several readers, and this reader was
  ///  never updated.
  @objc(sendDab:)
  func sendDab(_ json: String) {
    guard let s = session else { return }
    let msg = ["k": "dab", "j": json]
    guard linkAlive else { s.transferUserInfo(msg); return }
    s.sendMessage(msg, replyHandler: nil, errorHandler: { _ in
      // ★ AND WHEN THE SEND ITSELF FAILS. `errorHandler: nil` discards the failure, which is how
      //   this hid: reachable one instant, gone the next, and nobody the wiser.
      s.transferUserInfo(msg)
    })
  }

  /// The dial's station memory — the same list the phone's dial draws.
  @objc(sendStations:)
  func sendStations(_ json: String) {
    guard let s = session, linkAlive else { return }
    s.sendMessage(["k": "stations", "j": json], replyHandler: nil, errorHandler: nil)
  }

  /// The station logo, as bytes — the phone has already resolved and drawn it, so
  /// the wrist shows the SAME image rather than fetching a URL it can't reach.
  /// Sent only on change (tens of KB, changes when the station does).
  @objc(sendLogo:)
  func sendLogo(_ b64: String) {
    guard let s = session, linkAlive else { return }
    // Empty = "no logo" — the watch falls back to the app icon, so that the glass
    // never sits on nothing (which reads as a broken grey box).
    let data = Data(base64Encoded: b64) ?? Data()
    s.sendMessage(["k": "logo", "img": data], replyHandler: nil, errorHandler: nil)
  }

  /// State: frequency, mode, step AND the meter the phone is drawing — ONE message.
  ///
  /// The meter had a stream of its own, and that was a mistake: two dictionary
  /// streams at 4/sec each, on top of the 16/sec rows, flooded WCSession — which
  /// QUEUES rather than drops — and the DOWNLINK WEDGED. The uplink kept working
  /// (a message from the watch always wakes the phone), so the wrist could still
  /// tune while having gone completely deaf. One channel, one throttle.
  /// `link` = the quality of the PHONE↔SERVER hop (0=down … 3=good). The watch can
  /// see its own hop fail (rows stop) but is blind to the far one, so its warning
  /// could only ever say "something is rough". It rides THIS message rather than
  /// getting one of its own — see the wedge above.
  /// `vol` = the iPhone's SYSTEM volume (0…1) — the real one, as the phone is actually
  /// set, including changes the watch did not make (hardware buttons, Control Centre, a
  /// headset's own rocker). The wrist mirrors it rather than tracking a knob of its own,
  /// which is precisely what the first attempt got wrong: it drove an app-level gain, so
  /// with the phone at 50% the meter read FULL and delivered half.
  /// `band` / `bandCol` = the ITU band plan's name and colour for wherever the VFO is
  /// sitting ("20m Ham Band", red). Computed on the PHONE from the same band plan the
  /// waterfall draws, because the wrist must never hold a second opinion about what band
  /// it is on — same rule as the meter string and the palette LUT.
  ///
  /// Volume is NOT here. It has its own message: it changes on every screen, and a `state`
  /// message asserts that the SDR screen is up (see the isFmdx note in WatchLink).
  /// `bandLo` / `bandHi` = the band's EDGES in Hz. The watch draws them as boundary marks
  /// on the ticker, which is worth far more than tinting the whole strip: a wash tells you
  /// what band you're in (the label already does that), whereas a mark tells you HOW FAR
  /// you are from leaving it — which is the thing you actually want while turning a crown.
  @objc(sendState:mode:step:meter:level:why:link:band:bandCol:bandLo:bandHi:)
  func sendState(_ freq: NSNumber, mode: String, step: NSNumber,
                 meter: String, level: NSNumber, why: String, link: NSNumber,
                 band: String, bandCol: String,
                 bandLo: NSNumber, bandHi: NSNumber) {
    guard let s = session, linkAlive else { return }
    s.sendMessage(
      ["k": "state", "f": freq.doubleValue, "m": mode, "st": step.doubleValue,
       "mt": meter, "lv": level.doubleValue, "wy": why, "lk": link.intValue,
       "bn": band, "bc": bandCol,
       "bl": bandLo.doubleValue, "bh": bandHi.doubleValue],
      replyHandler: nil,
      errorHandler: nil
    )
  }

  /// Palette + temporal smoothing. We ship the phone's own 256-entry RGBA LUT
  /// (1KB) rather than reimplementing 26 colour maps in Swift — the wrist can
  /// never drift from the phone, and new palettes work for free.
  @objc(sendSettings:smoothing:needle:needleIntensity:sharpness:peakHold:)
  func sendSettings(_ lutB64: String, smoothing: NSNumber,
                    needle: String, needleIntensity: NSNumber, sharpness: NSNumber,
                    peakHold: Bool) {
    guard let s = session, linkAlive,
          let lut = Data(base64Encoded: lutB64) else { return }
    s.sendMessage(
      ["k": "settings", "l": lut, "sm": smoothing.doubleValue,
       "nc": needle, "ni": needleIntensity.doubleValue, "sh": sharpness.doubleValue,
       "pk": peakHold],
      replyHandler: nil,
      errorHandler: nil
    )
  }

  // MARK: - Watch -> Phone

  /* ★★★ ANSWER THE PING. THE REPLY IS THE POINT OF IT.
   *
   *  Buddy's watchdog asks one question — "is the phone still there" — and its heartbeat is how it
   *  asks. Until now nothing was sent back, so the answer had to be inferred from whatever traffic
   *  happened to be flowing for other reasons: rows, a state echo, a changed payload. That holds
   *  right up to the moment a session goes quiet for a legitimate reason, and a settled DAB
   *  ensemble is precisely that — watchProvider.flushDab() returns early when the JSON has not
   *  changed, so with the multiplex acquired and nothing altering, this app had nothing to say and
   *  the wrist declared it dead five seconds later (Stuart, 2026-09-11).
   *
   *  ★★ THE REPLY COMES FIRST, AND FROM NATIVE. First, because answering must not wait on the work
   *     — the same rule the row handler already follows. From native, because the question is "is
   *     this process alive", and this delegate running IS the answer; routing it through the JS
   *     bridge would make a busy bundle look like a closed app, which is the very confusion being
   *     fixed.
   *  ★ Only the ping needs this. Everything else Buddy sends uses replyHandler: nil and lands in the
   *    plain handler below, so adding this variant changes nothing else — but it must forward, or a
   *    future command sent WITH a reply would be silently dropped by the delegate that answered it. */
  func session(_ s: WCSession, didReceiveMessage message: [String: Any],
               replyHandler: @escaping ([String: Any]) -> Void) {
    replyHandler(["k": "pong"])
    session(s, didReceiveMessage: message)
  }

  func session(_ s: WCSession, didReceiveMessage message: [String: Any]) {
    sawWatch()
    /* ★★★ PRODUCE AUDIO BEFORE DOING ANYTHING ELSE — THIS LINE IS THE COLD-START FIX.
     *
     *  This callback IS the wake: iOS has started the process for us and will suspend it again
     *  within seconds unless we are an audio app that is actually playing. Everything that used
     *  to start the silent loop ran downstream of the RN bridge — the command below is QUEUED
     *  until `hasListeners`, JS routes it to watchProvider.noteWatchAwake(), and only then does
     *  the phone make a sound. The whole cold launch therefore ran unprotected, and the phone was
     *  killed part-way through the connect: pick a server on Buddy from cold and it hangs, go
     *  back and pick it again and it works, because the second attempt is on a warm app.
     *  Stuart, 2026-09-01: "using buddy to wake the app up isnt unlocking the background audio
     *  mode until you actually start playing something".
     *  ★★ BEFORE THE `cmd` GUARD, deliberately. Any message from the watch means Buddy is up and
     *     about to ask for something; waiting to see WHICH command it is spends the very seconds
     *     we are trying to buy, and a message we do not route is still proof we are needed.
     *  ★ Self-releasing after 45 s, so a wake that leads nowhere does not hold the audio focus for
     *    ever, and JS takes its own hold as soon as the bridge is up. */
    /* ★★★ BUT NOT ON THE HEARTBEAT — taking the focus for a ping STEALS THE USER'S AUDIO.
     *   Buddy pings every 4 s while it is on the wrist, and holding for those meant that merely
     *   raising your wrist made VibeSDR an audio app: Stuart, 2026-09-01, cold-booting from the
     *   watch — "the airpods got pulled from my mac to the iPhone" before a radio had even been
     *   chosen. That is precisely the harm vibeStopSilentAudio() was written to prevent, arriving
     *   through a door I opened.
     * ★★ A ping is also the ONE command that needs nothing: it asks "are you there", the reply is
     *   free, and nothing follows it. Every other command means work is coming — picking a server,
     *   opening a directory, reopening after a close — and work is what needs the app kept alive.
     *   So the hold follows the WORK, not the wrist.
     * ★ Still ahead of the `cmd` guard's return for everything else: by the time we know it is an
     *   `inst` we have spent nothing, and a message with no cmd at all is not work either. */
    if (message["cmd"] as? String) != "ping" {
      vibeWakeHoldSilentAudio()
    } else {
      // ★ A ping never STARTS a hold (that stole the audio route on every wrist-raise) but it does
      //   keep one alive — see vibeRefreshWakeHoldSilentAudio. Buddy's 4 s heartbeat is what
      //   carries a cold start through the bundle load.
      vibeRefreshWakeHoldSilentAudio()
    }
    // Clear the deliberate-close flag NATIVELY the moment a reopen arrives — before anything
    // that depends on JS being up, so a headless boot reads it as false even if the bridge has
    // not mounted. Otherwise a lost 'reopen' would strand us on 'closed'.
    // ★ Commands are QUEUED now rather than dropped (see pendingCmds), so this is no longer the
    //   only thing that survives a cold wake. It stays anyway: this is a fact the app needs
    //   BEFORE it boots, and reading it from a UserDefault is not the same as replaying an
    //   event afterwards.
    if (message["cmd"] as? String) == "reopen" {
      UserDefaults.standard.set(false, forKey: Self.closedKey)
    }
    guard let cmd = message["cmd"] as? String else { return }
    // ★★★ FORWARD THE WHOLE MESSAGE — DO NOT WHITELIST FIELDS.
    //   This was a hand-maintained list of keys to copy, and it has now silently eaten a
    //   field THREE times. `armed` was dropped, so every armed tune arrived looking unarmed
    //   and the crown did nothing. Then `dir` was dropped, so every `browse` reached
    //   browseForWatch() as the EMPTY STRING: the phone fetched nothing, replied keyed
    //   `dir: ""`, and the watch — waiting on directories["ubersdr"] — spun until its 20s
    //   timeout. EVERY directory, which is exactly how it presented. `type` and `name`
    //   (read by `inst`) were being dropped too, unnoticed.
    // ★★ The failure mode is what makes a whitelist wrong here, not the effort of keeping
    //   it: a dropped field is INVISIBLE at the boundary and surfaces as a logic bug three
    //   layers away, in code that is reading a value it was simply never given. Adding a
    //   field on the watch must not require an edit in a file the author never opens.
    // ★ WCSession messages carry plist types only, and every key the watch sends is a
    //   scalar, so a blanket copy is bridge-safe. `cmd` is re-asserted as a String below
    //   because the JS side types it as one.
    var body: [String: Any] = message
    body["cmd"] = cmd
    // ★★ QUEUED, NOT DROPPED, when JS has not mounted yet — see pendingCmds.
    guard hasListeners else {
      pendingCmds.append(body)
      if pendingCmds.count > Self.kMaxPendingCmds { pendingCmds.removeFirst() }
      return
    }
    sendEvent(withName: "VibeWatchCommand", body: body)
  }

  /* ★★★ A QUEUED COMMAND ARRIVES SOMEWHERE ELSE ENTIRELY. transferUserInfo does NOT call
   *   didReceiveMessage — it calls this. Without it the watch's durable sends (browse, inst,
   *   the ones that wake us) would be delivered by the system to a delegate method nobody
   *   implemented, and vanish exactly as silently as the reachability guard they were added to
   *   get past.
   * ★ Routed into the SAME handler rather than duplicating the forwarding, the queueing and the
   *   reopen flag — one path, two doors. */
  func session(_ s: WCSession, didReceiveUserInfo userInfo: [String: Any] = [:]) {
    session(s, didReceiveMessage: userInfo)
  }

  // MARK: - WCSessionDelegate

  func session(_ s: WCSession, activationDidCompleteWith state: WCSessionActivationState, error: Error?) {}
  func sessionDidBecomeInactive(_ s: WCSession) {}

  /// Re-activate so a watch switch doesn't silently leave us with a dead session.
  func sessionDidDeactivate(_ s: WCSession) { WCSession.default.activate() }

  func sessionReachabilityDidChange(_ s: WCSession) {
    guard hasListeners else { return }
    // linkAlive, NOT the raw `s.isReachable`.
    //
    // WE FIXED THE STALE-FLAG PROBLEM IN SWIFT AND THEN LEFT THE RAW FLAG AS THE
    // MASTER SWITCH IN JAVASCRIPT. `isReachable` drops out for a moment whenever
    // WCSession hops transport (Bluetooth <-> Wi-Fi), and this event pushed that blip
    // straight up to JS — where `watchProvider.isActive` gates EVERYTHING on it. The
    // phone then stops sending rows entirely, while the UPLINK keeps working (a message
    // from the watch wakes the phone regardless), which is exactly the symptom we kept
    // chasing: the crown tunes perfectly and the waterfall is dead.
    //
    // `linkAlive` is recency-based (reachable OR we heard from the watch < 10s ago), so
    // it rides straight over a transport hop. The wrist is demonstrably there; a flag
    // that says otherwise is wrong, not authoritative.
    sendEvent(withName: "VibeWatchState", body: ["reachable": linkAlive])
  }

}
