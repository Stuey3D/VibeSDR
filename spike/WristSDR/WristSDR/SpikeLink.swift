import Foundation
import SwiftUI
import WatchKit
import Combine
import Network

/// How the watch is reaching the internet. `.iphone` = the paired-iPhone Bluetooth relay, which
/// on watchOS surfaces as `NWInterface.InterfaceType.other` (Apple TN3135 — a well-supported
/// heuristic, not a documented contract; the mapping lives in ONE place, UberClient.transportFor).
enum Transport { case iphone, wifi, cellular, none }

/// A `WatchLink`-shaped adapter for the STANDALONE spike.
///
/// The ported companion views (ContentView / ControlMenu / NumpadView) were written against
/// the phone-fed `WatchLink` — an `@EnvironmentObject` exposing frequency, span, the
/// waterfall buffer, the VFO colour, band-plan fields and so on. This class presents the SAME
/// published surface, but backs it with the spike's own direct-to-UberSDR `UberClient`
/// instead of a WCSession pipe to a phone.
///
/// Everything the phone used to compute and mirror (band plan, S-meter text, the two-hop
/// link diagnostics) either derives from the spike's own socket health or is stubbed blank
/// with a NOTE — there is no phone in this chain, and there is no band plan in the spike yet.
@MainActor
final class SpikeLink: ObservableObject {

  /// The direct backend client — sockets, DSP, audio. Built when the picker chooses a server
  /// (UberClient or KiwiClient), so it's nil until then. Draws into the buffer WE own.
  var client: (any SDRClient)?

  /// The waterfall buffer, OWNED here and injected into the client so its processed 0-255
  /// rows land in the exact buffer the ported views draw from.
  ///
  /// `nonisolated(unsafe)` for the same reason `UberClient.waterfall` was: SwiftUI's `Canvas`
  /// draw closure is not main-actor-isolated, and the ported `ContentView` reads
  /// `link.waterfall` from inside it. The buffer itself is built for cross-thread use — rows
  /// in from the data path, pixels out on the render clock.
  nonisolated(unsafe) let waterfall = WaterfallBuffer()

  // ── Mirrored / derived state the ported views consume ──────────────────────
  // Band label + colour follow the tuned frequency automatically — several update paths set
  // `frequency` and only some remembered to call updateBand(), so the ticker wash could stay
  // stuck on the boot band's colour (looked "always blue"). A didSet can't miss a path.
  // ★ The same didSet also feeds the system's Now Playing card, which used to be a hardcoded
  //   "648 kHz · AM" — see WatchAudio.setNowPlaying. Hooked HERE, on the shared façade, so every
  //   backend gets it: the four clients each own their own WatchAudio, but they all publish the
  //   dial through SpikeLink.
  @Published var frequency = 0.0 { didSet { if frequency != oldValue { updateBand(); WatchAudio.setNowPlaying(freqHz: frequency, mode: mode) } } }
  @Published var span = 0.0
  /// ★★ AN ICOM IN FIXED SCOPE MODE: the sweep's REAL window as the server's last config gave it — `centerFreq` (the
  ///   middle of the fixed edges) and binBandwidth × binCount. The carrier line and the band ticker are placed from
  ///   these (IcomRadio.vfoFraction / edges); every other radio's view is VFO-centred and never reads them.
  @Published var scopeCentre = 0.0
  @Published var scopeSpan = 0.0
  /// Bookmark gating (all Hz), mirrored from the client each tick. `tuneMin/Max` is the window
  /// reachable RIGHT NOW (OWRX = current profile only); `coverMin/Max` is the server's broad
  /// coverage, used to filter which bookmarks are even shown. See BookmarkStore / BookmarksView.
  @Published var tuneMin = 0.0
  @Published var tuneMax = 0.0
  @Published var coverMin = 0.0
  @Published var coverMax = 0.0
  /// True when `hz` can be tuned on the current server/profile without a profile change.
  func canTune(_ hz: Double) -> Bool { tuneMax > tuneMin && hz >= tuneMin && hz <= tuneMax }
  /// True when a bookmark at `hz` belongs on the current server at all (broad coverage).
  func inCoverage(_ hz: Double) -> Bool { coverMax > coverMin && hz >= coverMin && hz <= coverMax }
  /// How the watch is reaching the server — mirrored from the client's NWPathMonitor. Drives
  /// the connection-method glyph. Republished (not driverTick-mirrored) so it updates even
  /// before the first row lands, e.g. while still connecting on wifi.
  @Published var transport: Transport = .none
  @Published var snr = 0.0
  /// The spike has no server-supplied meter string (that was a phone/OWRX/FM-DX concept).
  /// STUB: blank → the readout shows "—". NOTE for later: could derive an S-meter from the
  /// DSP's own level.
  @Published var meter = ""
  /// Which UNIT the meter reads in. Set from the Display menu; three ways of saying the same
  /// signal, and which one is "right" depends entirely on the operator — a DXer wants S-units,
  /// someone setting squelch wants SNR, someone chasing overload wants dBFS.
  @AppStorage("meterUnit") var meterUnit = "snr" { didSet { meter = "" } }
  /// ★ The display trim, dB. Added to every ABSOLUTE level the wrist shows (dBFS/S-units and the
  ///   squelch needle's scale) and taken back off what the gate is told — so the trim moves what
  ///   you see and never what the radio does. SNR is a difference; it is left alone.
  @AppStorage("visualGainDb") var visualGainDb = 0.0 { didSet { meter = "" } }

  /// Format the meter readout in the chosen unit.
  ///
  /// dBFS and S-units need an ABSOLUTE level, which only radiod's per-packet baseband power gives
  /// us; until the first audio packet lands (or on a backend that doesn't carry it) `dbfs` is NaN
  /// and there is no honest absolute number, so both fall back to the SNR reading rather than
  /// inventing one from a ratio.
  static func meterText(unit: String, snrDb: Double, dbfs: Double) -> String {
    let snrTxt = "\(Int(snrDb.rounded()))dB"
    guard unit != "snr", !dbfs.isNaN else { return snrTxt }
    if unit == "dbfs" { return "\(Int(dbfs.rounded()))dBFS" }
    return sUnit(dbfs)
  }

  /// dBFS → S-unit, 6 dB per unit — the same ladder the phone and web client use, so one signal
  /// reads the same number on all three surfaces.
  static func sUnit(_ dbfs: Double) -> String {
    if dbfs >= -73 { return "S9+\(min(60, Int((dbfs + 73) / 6 + 0.5) * 6))" }
    let ladder = [-79.0, -85, -91, -97, -103, -109, -115]
    for (i, t) in ladder.enumerated() where dbfs >= t { return "S\(8 - i)" }
    return "S1"
  }
  /// Smoothed 0..1 meter fill behind the frequency pill. STUB: the spike's DSP does not
  /// surface a normalised level yet, so this stays 0 (empty bar). NOTE for later.
  @Published var level = 0.0
  @Published var mode = "" { didSet { if mode != oldValue { WatchAudio.setNowPlaying(freqHz: frequency, mode: mode) } } }
  @Published var step = 9_000.0

  /// Always true — we are DIRECT, there is no phone hop to lose.
  @Published var reachable = true
  @Published var everGotRow = false
  @Published var lastRowAt: Date? = nil
  @Published var lastStateAt: Date? = nil
  /// WHY there are no rows. Direct link, so effectively always "live"; the row-gap logic in
  /// ContentView still surfaces a "spectrum stalled" hint if the socket goes quiet.
  @Published var why = "live"
  /// Derived from OUR OWN socket health: 3 while spectrum frames are flowing, 1 when they
  /// have stalled. There is no far (server↔phone) hop to score independently.
  @Published var serverLink = 3
  /// Waterfall rate rung Link Management has settled on: 1 = full, 2 = half, 3 = the emergency
  /// floor. Feeds the link glyph so a compensated-but-poor link never reads as green.
  @Published var throttleRung = 1
  /// How hard the iPhone-relay link is being pushed: 0 = comfortable (≤20 KB/s),
  /// 1 = at the limit (30 KB/s), >1 = past it. Always 0 on wifi/cellular, so only
  /// the iPhone glyph ever changes colour. See the derivation where it is set.
  @Published var relayLoad: Double = 0
  private var relayKbSmoothed: Double = 0
  /// ★ Link Management is still working out what this connection will carry (the first few seconds
  /// of a session). ContentView draws the link glyph as INDETERMINATE — cycling and breathing —
  /// rather than showing a bar count it has not earned yet.
  @Published var linkSettling = false
  /// No phone → no boot handshake. Always "ready" so the placeholder shows "Waiting for
  /// signal" on a cold start rather than a phone-setup message.
  @Published var phoneStatus = "ready"

  /// LOCAL stand-ins. The watch has no in-app system-volume control (see the note in the
  /// spike's ContentView / ControlMenu), so these are cosmetic local state the crown/menu
  /// can nudge. NOTE: they do not change actual output loudness — that is Control Centre.
  @Published var volume = 1.0
  @Published var muted = false

  @Published var battery: Double = -1
  /// DEBUG waterfall counter — live incoming KB/s + fps, mirrored from the client each tick.
  @Published var dbgKbps = 0.0
  @Published var dbgFps = 0.0
  /// A plain-English refusal/timeout from the backend (Kiwi full / password / blocked / no
  /// connection). nil = fine. ContentView shows a card so nobody waits on a dead connection.
  @Published var connectError: String? = nil
  /// The backend client's own status string (Kiwi: 'live' / 'registering' / 'reconnecting N: <reason>').
  /// Surfaced small on screen so a mid-session drop's REASON is visible (debug).
  @Published var backendStatus = ""
  /// Sticky reason for the last VibeServer auth failure — see UberClient.vibeDiag.
  @Published var vibeDiag = ""
  /// Non-fatal "heavy server for the phone link" advisory — set only when on the iPhone relay and the
  /// inbound load sits above what that relay reliably carries. nil = nothing to say.
  @Published var bandwidthWarning: String? = nil

  // ── Session limit (owner policy) ────────────────────────────────────────────
  /// Seconds left on this listener's slot, mirrored from the client. -1 = no limit
  /// (or we are exempt: loopback / admin).
  @Published var sessionSecsLeft = -1
  /// The owner's limit in minutes, for the one-off "you have XX minutes" notice.
  @Published var sessionLimitMin = 0
  /// ★★ THE LIMIT IS A GUARANTEE, NOT A DEADLINE. On a soft-limited receiver the clock running out
  /// means "your protected time is up" — you keep the radio until somebody else actually wants it,
  /// and the SERVER decides when that is. Mirrored from the client so the pill can say so.
  @Published var sessionLimitSoft = false
  /// True while the countdown pill should be ON SCREEN. ★ Not a permanent readout:
  /// a clock ticking down all session long is nagging, and one that only appears at
  /// the very end is a shock. So it SHOWS at the marks that matter and stays put
  /// once the end is genuinely near.
  @Published var showSessionPill = false
  private var sessionShownMarks = Set<Int>()
  private var sessionPillUntil: Double = 0
  /// ★★ THE CLOCK HAS TO TICK LOCALLY. The server reports secsLeft only on hwinfo and
  /// at its two warnings, so mirroring that value straight through left a countdown
  /// that never counted: a frozen number that then disappeared when its ten-second
  /// window lapsed, and never came back because nothing had changed. Hold a DEADLINE
  /// and derive the remaining seconds every tick; re-base whenever the server speaks,
  /// so its word always wins over our arithmetic.
  private var sessionDeadline: Double? = nil
  private var lastServerSecs = -1
  private var sessionNoticeUntil: Double = 0
  /// The owner's limit, announced once per connection.
  @Published var sessionNotice: String? = nil
  /// The soft-limit 'time is up' notice has been posted for this session — see updateSessionPill.
  private var sessionExpiredSaid = false
  private var sessionNoticeDone = false
  /// ★ The slot has RUN OUT. The server ends the session either way; this exists so
  /// the ending is EXPLAINED. Being dropped back to a list with no word for it is
  /// indistinguishable from a crash, and the listener blames us rather than reading
  /// it as the owner's policy working.
  @Published var sessionEnded = false
  /// ★ The owner took the receiver over. Like sessionEnded this is TERMINAL and
  /// explained — being dumped back to a list with no reason is the complaint.
  @Published var evicted = false
  /// The server is serving somebody else. Mirrored so the root can offer the same
  /// IN USE screen the web client has — try again, or take over as the owner.
  @Published var serverBusy = false
  @Published var takeoverPossible = false
  /// Refused because we returned inside our cooldown, and how long is left.
  @Published var cooldownRefused = false
  @Published var cooldownSecs = 0
  /// ★★ Disconnected by the owner (DISCONNECT on the admin page), and how long until we may
  /// rejoin; or BLOCKED, for good. Both terminal, both explained — see UberClient.
  @Published var kicked = false
  @Published var kickedSecs = 0
  @Published var banned = false
  /// "12 minutes" / "2 hours" — the time LEFT, rounded up so it never says 0 with a minute to go.
  var kickedText: String {
    let m = max(1, Int((Double(kickedSecs) / 60.0).rounded(.up)))
    if m < 90 { return "\(m) minute\(m == 1 ? "" : "s")" }
    let h = m / 60, r = m % 60
    return "\(h) hour\(h == 1 ? "" : "s")" + (r > 0 ? " \(r) min" : "")
  }
  /// "about 2 minutes" — the same rounding the web client uses, so the two agree.
  var cooldownText: String {
    let m = max(1, Int((Double(cooldownSecs) / 60.0).rounded()))
    return "about \(m) minute\(m == 1 ? "" : "s")"
  }

  /// Retry a busy server without re-entering anything.
  func retryConnect() {
    guard let c = lastConnect else { return }
    serverBusy = false
    start(url: c.url, host: c.host, type: c.type, name: c.name, pin: pinForRetry)
  }
  /// The PIN we last connected with, so a retry does not re-prompt.
  private(set) var pinForRetry = ""
  /// Take the receiver as its owner.
  func takeOver(_ password: String) {
    noteActivity()
    (client as? UberClient)?.takeOverWithAdmin(password)
    serverBusy = false
  }

  /// Leave the current server and go back to the picker (the picker is shown
  /// whenever `serverName` is empty — see WristSDRApp).
  func leaveServer() {
    client?.goIdle()
    client = nil
    lastRowAt = nil          // ★ leaving takes the row clock with it — see the note in the setter above
    serverName = ""
    sessionEnded = false
    evicted = false
    serverBusy = false
    cooldownRefused = false; cooldownSecs = 0
    kicked = false; kickedSecs = 0; banned = false
    showSessionPill = false
    sessionNotice = nil
    // ★ A door you walked back out of is a door you knock on again — see unlockedRadios.
    unlockedRadios = []
    radioPins = [:]
  }

  // ── Auto stop ────────────────────────────────────────────────────────────────
  //
  // ★★★ WHY THIS EXISTS (Stuart, verbatim): "with WatchOS 27 it is very easy to accidentally leave
  //     Jr running in the background especially if you are on the internal speaker which may be
  //     muted. You'd only be aware when the battery died prematurely." Jr holds a background-audio
  //     grant on purpose — that is the wrist-down listening the whole app is built around — so
  //     nothing in the system will ever stop it for you. The only cost of forgetting is the
  //     battery, and the only evidence is a flat watch hours later.
  //
  // ★★ MINUTES, AS AN Int, AND NEVER MILLISECONDS. Below watchOS 27 `Int` is 32-BIT on arm64_32
  //    (see the arm64_32 trap note): three hours in milliseconds is 10,800,000 which fits, but the
  //    habit of storing durations in ms does not survive one careless multiply here. Minutes.
  //
  // ★★ AND THE DEADLINE COMES FROM THE WALL CLOCK, not `systemUptime`: the watch SLEEPS, and a
  //    monotonic clock that stops counting while it does would let an app doze all afternoon and
  //    still believe it had been idle for ninety seconds.

  /// When the user last did anything at all. The auto-stop deadline is measured from here.
  private var lastActivityAt = Date()
  private var autoStopTimer: Timer?
  /// ★ The app auto-stopped and the user has NOT been told yet. Published for the root overlay.
  @Published var autoStopped = false
  /// The same fact on disk. ★★★ THE NOTICE HAS TO SURVIVE THE APP DYING. Auto-stop happens with
  /// the wrist DOWN, by definition — and a backgrounded watch app with no audio left to play is
  /// precisely the thing watchOS reaps. If the notice lived only in memory the user would raise
  /// their wrist to a cold launch and no explanation at all, which is the "it just stops randomly"
  /// bug report this feature would otherwise CREATE.
  private static let autoStoppedKey = "jrAutoStoppedNotice"

  /// ANY user interaction resets the clock. Funnelled through here so there is one rule.
  ///
  /// ★★ Called from every command on this class (tune, zoom, volume, mute, mode, step, bandwidth,
  ///    squelch, recall, chat, profile, the DAB setters, admin, radio choice), from the crown in
  ///    ContentView, and from the scene going active. ★ A SERVER message is NOT activity: the
  ///    point is to detect a listener who has walked away, and the stream keeps arriving whether
  ///    or not anybody is listening to it.
  func noteActivity() {
    lastActivityAt = Date()
  }

  /// The user's choice, in minutes. 0 = Off.
  var autoStopMinutes: Int { UserDefaults.standard.integer(forKey: "jrAutoStopMin") }

  /// ★★★ A TIMER, NOT `driverTick`. driverTick is driven by ContentView's frame clock, which only
  ///     runs while a screen is actually rendering — and the entire scenario this feature exists
  ///     for is wrist-down, backgrounded, nothing rendering at all. A watchdog that only runs when
  ///     you are looking at the app can never fire. 15 s is far finer than the coarsest option
  ///     needs and costs nothing beside the 60 s battery timer it sits next to.
  private func startAutoStopWatchdog() {
    let t = Timer(timeInterval: 15, repeats: true) { [weak self] _ in
      Task { @MainActor in self?.checkAutoStop() }
    }
    RunLoop.main.add(t, forMode: .common)
    autoStopTimer = t
  }

  private func checkAutoStop() {
    let mins = autoStopMinutes
    guard mins > 0, !serverName.isEmpty, client != nil else { return }
    // ★ Nothing to stop: the session is ALREADY over and one of these screens owns the ending.
    //   Firing over the top would replace the server's explanation with ours.
    guard !sessionEnded, !evicted, !serverBusy, !cooldownRefused, !kicked, !banned, !autoStopped else { return }
    let ours = Double(mins) * 60 - Date().timeIntervalSince(lastActivityAt)
    // ★★★ A SERVER TIME LIMIT ALWAYS TAKES PRIORITY. When a HARD limit will run out before our
    //     idle window does, we do not fire at all — the server gets there first and its own TIME
    //     UP screen must own the ending, with its cooldown and its "try again in…". Two endings
    //     racing would show whichever won, which is the worse of the two explanations half the
    //     time and is not reproducible.
    //  ★★ A SOFT limit is NOT an ending — passing zero there means "your guaranteed time is up,
    //     you keep the radio" — so auto-stop keeps running on a soft-limited receiver. That is the
    //     receiver where forgetting costs the most: it never throws you off.
    if sessionSecsLeft >= 0, !sessionLimitSoft, Double(sessionSecsLeft) <= ours { return }
    guard ours <= 0 else { return }
    Vitals.crumb("AUTOSTOP after \(mins)m idle")
    autoStopped = true
    UserDefaults.standard.set(true, forKey: Self.autoStoppedKey)
    // ★ REUSE THE ONE FULL STOP JR HAS. leaveServer drops audio and sockets and lands back on the
    //   picker; a second teardown invented here would be the one that forgets something.
    leaveServer()
  }

  /// The user has read the notice.
  func clearAutoStopNotice() {
    autoStopped = false
    UserDefaults.standard.set(false, forKey: Self.autoStoppedKey)
  }

  /// Decide whether the pill is up, from the seconds remaining.
  ///
  /// Schedule (Stuart's): announce on connect and hold the pill ~10 s, then show it
  /// again at 20, 10 and 5 minutes remaining, then keep it up for the last 2 minutes
  /// until the server ends the session.
  private func updateSessionPill(now: Double) {
    let left = sessionSecsLeft
    guard left >= 0 else {            // no limit for us — nothing to say, ever
      showSessionPill = false; sessionNotice = nil; return
    }
    if !sessionNoticeDone {
      sessionNoticeDone = true
      if sessionLimitMin > 0 {
        // ★★ SAY WHICH KIND OF LIMIT IT IS. "Limited to 30 minutes" is simply untrue on a soft
        //    receiver — you are GUARANTEED 30 and usually keep it far longer — and a listener who
        //    believes the wrong one either rushes or feels cheated when the clock passes zero.
        sessionNotice = sessionLimitSoft
          ? "The owner guarantees you \(sessionLimitMin) minutes — after that you keep the radio until somebody else wants it."
          : "The owner limits each listener to \(sessionLimitMin) minutes."
        sessionNoticeUntil = now + 10   // ★ it goes on its own; a tap is a shortcut, not the only way
      }
      sessionPillUntil = now + 10     // hold it up while the notice is read
    }
    // ★ Marks are consumed ONCE. Without this the pill re-arms every tick for the
    // whole minute it is inside a mark, which is the nagging this schedule avoids.
    for mark in [20, 10, 5] where left <= mark * 60 && left > mark * 60 - 15 {
      if sessionShownMarks.insert(mark).inserted { sessionPillUntil = now + 10 }
    }
    if sessionNotice != nil, now >= sessionNoticeUntil { sessionNotice = nil }
    showSessionPill = left <= 120 || now < sessionPillUntil
    // Ran out. Hold 00:00 on screen with the reason, then hand back to the picker —
    // WristSDRApp does the waiting so the message survives the disconnect.
    // ★★★ RUNNING OUT IS NOT THE SAME AS BEING ENDED, AND ONLY THE SERVER KNOWS WHICH. This set
    //     `sessionEnded` — a TERMINAL state whose only exits are "try again" and "back to servers"
    //     — purely because a local countdown hit zero. On a SOFT limit the server does not end
    //     anything while the radio has room: it keeps streaming, and Stuart watched Jr put up a
    //     dead-session screen with the audio still playing behind it (2026-08-21).
    //  ★★ So on a soft limit, zero changes the WORDING and nothing else. The session ends when
    //     `session_expired` arrives — which the server sends only when somebody else is actually
    //     waiting, after its 60-second handover notice.
    //  ★ A HARD limit keeps the old behaviour exactly: zero means gone.
    if left == 0 && !sessionEnded {
      if sessionLimitSoft {
        showSessionPill = true
        // ★★ SAID ONCE. This ran every tick while `left == 0` — which on a soft limit is the rest
        //    of the session — re-posting the notice and pushing its expiry 12 s out each time, so
        //    it never went and a tap cleared it for exactly one tick (Stuart, 2026-09-15: "the
        //    blue warning never goes anymore when it used to").
        if !sessionExpiredSaid {
          sessionExpiredSaid = true
          sessionNotice = "Your guaranteed time is up — you keep the radio until somebody else wants it."
          sessionNoticeUntil = now + 12
        }
      } else {
        sessionEnded = true
        showSessionPill = true
      }
    }
  }

  /// "12:34" — the countdown as shown on the pill.
  var sessionLeftText: String {
    let l = max(0, sessionSecsLeft)
    return String(format: "%d:%02d", l / 60, l % 60)
  }
  /// The glyph for whatever `bandwidthWarning` currently says. A server-side kick is not a
  /// connection problem, so it must not wear the Wi-Fi icon — that alone would send someone off to
  /// change their connection.
  @Published var warningIcon = "wifi.exclamationmark"
  private var relayHeavySince: Double? = nil
  /// When a Kiwi started reconnecting after a healthy session — the signature of a server-side
  /// listening-time or slot limit, NOT of a bad link. See the advisory in driverTick.
  private var kiwiDropsSince: Double? = nil
  /// OWRX profiles (grouped SDR→profiles) + connected-listener count, mirrored from the client.
  @Published var profiles: [SDRProfile] = []
  @Published var clients = 0

  // ── Shared server chat (OWRX; FM-DX later) ──
  @Published var chatLog: [ChatLine] = []
  @Published var chatActivity = 0
  /// ★★ A SHARED-DIAL VIBESERVER HAS A CHAT TOO — a different one. The backends' own chats carry
  ///    free text (OWRX, FM-DX); a shared VibeServer carries CANNED IDS, because its chat exists to
  ///    settle who turns one tuner rather than to be a chat room. Both open from the same glyph, so
  ///    there is one chat door on this watch and not two — the sheet decides which room is behind
  ///    it (see ContentView).
  var supportsChat: Bool { (client?.supportsChat ?? false) || (vibe?.sharedDial ?? false) }
  /// True when that glyph should open the canned dial chat rather than the free-text one.
  var sharedDialChat: Bool { vibe?.sharedDial ?? false }
  func sendChat(_ text: String) { noteActivity(); client?.sendChat(text) }
  /// EXPLICIT profile switch from the profile menu — never automatic (etiquette).
  func selectProfile(_ id: String) { noteActivity(); client?.selectProfile(id) }

  // ── Band plan: NONE yet in the spike. Left blank; the label/edges simply don't draw. ──
  @Published var bandName = ""
  /// Live station name (RDS ps on FM) — shown in place of the band label when present.
  @Published var stationName = ""
  /// DAB services in the tuned ensemble + the current speed-fix factor (mirrored from the client).
  @Published var dabProgrammes: [DabProgramme] = []
  @Published var dabScale: Double = 1.0
  @Published var dabActiveId: Int = -1
  @Published var dabEnsembleName: String = ""
  /// ── DAB as a MODE (VibeServer) — see the note on SDRClient.dabAvailable ──────────────────────
  @Published var dabAvailable = false
  @Published var dabActive = false
  @Published var dabBlockName = ""
  /// Block name -> the ensemble this server has HEARD there. The block picker's whole content.
  /// ★ A memory, not a reading — the live ensemble outranks it. See UberClient.dabBlockNames.
  @Published var dabBlockNames: [String: String] = [:]
  @Published var dabDlsText = ""
  @Published var dabNoDecoder = false
  /// ADS-B decoded aircraft (mirrored from the client).
  @Published var aircraft: [Aircraft] = []
  @Published var receiverLat: Double? = nil       // SDR site → ADS-B map centre + home marker
  @Published var receiverLon: Double? = nil

  /// FM-DX tuner state (mirrored from the client). nil = not on an FM-DX server.
  @Published var fmdx: FmdxInfo? = nil
  var isFmDx: Bool { client is FmDxClient }
  /// The FM-DX client, when we're on one — the server-settings menu drives it directly (antenna,
  /// cEQ, iMS) rather than widening SDRClient for controls only one backend has.
  var fmdxClient: FmDxClient? { client as? FmDxClient }

  /// The VibeServer radio, if we're on one — the client that OWNS the dongle and accepts hardware controls
  /// (gain / bias-T / AGC / PPM / sample rate). The hold-menu's "Radio" sub-sheet observes it directly, so
  /// the hardware controls don't have to be mirrored through the whole SDRClient protocol.
  var vibe: UberClient? { if let u = client as? UberClient, u.isVibe { return u }; return nil }
  var hasHardwareControls: Bool { vibe != nil }
  /// ★★★ An ICOM transceiver (receive only), mirrored from the client each tick. nil = any other radio. The views
  /// branch on it: the radio's mode by its own name, FIL instead of a passband, the radio's S-meter, the TX and
  /// not-answering banners — and none of the IQ controls (our squelch, gain, rate, DAB). See IcomRadio.swift.
  @Published var icom: IcomRadio? = nil
  var isIcom: Bool { icom != nil }
  private var icomNoticeSeen = 0
  /// The radio's own mode for this watch's labels ("USB-D"); the client-vocabulary `mode` everywhere else.
  var modeLabel: String {
    if let ic = icom, !ic.modeNow.isEmpty { return IcomRadio.modeLabel(ic.modeNow) }
    return ControlMenu.demodName(mode)   // ★ V12 SAM-U, ECSS-L, AM-ST … when another listener put the dial there
  }
  func setIcomMode(_ radioMode: String) { noteActivity(); vibe?.setIcomMode(radioMode) }
  func setIcomFil(_ fil: Int) { noteActivity(); vibe?.setIcomFil(fil) }

  /// LEARNED station memory for the FM-DX dial. On the phone this was built as you tuned; the watch
  /// COMPANION piggybacked off the phone over WCSession. The standalone spike has no phone, so it learns
  /// its OWN — PS name keyed by 100 kHz channel — and persists it so the dial fills in over time.
  @Published var stations: [LearnedStation] = LearnedStation.load()
  private func learnStation(_ i: FmdxInfo) {
    let name = i.ps.trimmingCharacters(in: .whitespaces)
    guard i.freq > 0, name.count >= 2 else { return }              // need a real PS to learn
    let ch = (i.freq / 100_000).rounded() * 100_000                 // snap to the FM raster
    if let idx = stations.firstIndex(where: { $0.freqHz == ch }) {
      if stations[idx].name != name { stations[idx].name = name; LearnedStation.save(stations) }
    } else {
      stations.append(LearnedStation(freqHz: ch, name: name))
      LearnedStation.save(stations)
    }
  }

  /// Which top-level screen to show. DAB, ADS-B and FM-DX are their own full screens (no waterfall),
  /// exactly as the companion routes it.
  enum Screen { case sdr, dab, adsb, fmdx }
  var screen: Screen {
    if client is FmDxClient { return .fmdx }
    // Route on the ACTUAL demod — the source of truth. Using `!aircraft.isEmpty` too meant a reconnect
    // that landed back on FM still showed the ADS-B screen (stale list) over an FM demod.
    /* ★★★ ON A VIBESERVER, `dabActive` IS THE ROUTE — and it must not wait for a service list.
     *  The OWRX test below is right for OWRX (the mode says dab and the ensemble arrives with the
     *  profile), but a VibeServer takes several seconds to acquire a multiplex and may never
     *  acquire an empty block at all. Gating on the list would have left the user on the waterfall
     *  screen with no way to see what was happening and no way back out. */
    if dabActive { return .dab }
    if mode == "dab", !dabProgrammes.isEmpty { return .dab }
    if mode == "adsb" { return .adsb }
    return .sdr
  }
  @Published var bandColor: Color? = nil
  @Published var bandLo = 0.0
  @Published var bandHi = 0.0

  // ── VFO + filter, from the phone's picker originally; here, sensible defaults. ──
  /// Filter passband edges as Hz offsets from the carrier. The spike's DSP does not report
  /// them, so the dashed passband edges are suppressed (lo == hi). NOTE for later.
  @Published var filtLo = 0.0
  @Published var filtHi = 0.0
  /// VFO needle colour — ORANGE by default (#FF8C00). The user will fine-tune the exact hex
  /// on device.
  @Published var needle = Color(hex: "#FF8C00") ?? .orange
  /// Needle intensity 1…10; 7 is a slightly-brighter-than-stock starting point.
  @Published var needleI = 7.0
  @Published var peakHold = true

  /// Input-aware display unit, exactly as the companion.
  @Published var displayUnit: DisplayUnit = .auto {
    didSet { UserDefaults.standard.set(displayUnit.rawValue, forKey: "vibe.displayUnit") }
  }
  enum DisplayUnit: String { case auto, hz, khz, mhz }

  private var lastRowsPushed = 0
  private var batteryTimer: Timer?
  private var stateTick = 0

  init() {
    // ★★★ REGISTER THE AUTO-STOP DEFAULT, because `@AppStorage` NEVER WRITES ONE. The menu tile
    //     declares `@AppStorage("jrAutoStopMin") = 60`, but that 60 lives inside the property
    //     wrapper and only reaches UserDefaults when the user picks something. The watchdog has no
    //     view, so it reads the raw defaults — and `integer(forKey:)` returns 0 for a key that was
    //     never written, which in this setting means OFF. The feature would have shipped defaulting
    //     to the exact opposite of its stated default, on every watch that never opened the menu.
    UserDefaults.standard.register(defaults: ["jrAutoStopMin": 60])
    // ★ The notice outlives the process on purpose (see autoStoppedKey) — pick it back up here so
    //   a cold launch after being reaped still explains itself.
    autoStopped = UserDefaults.standard.bool(forKey: Self.autoStoppedKey)
    // The default palette (Jet since 12-02, like the app and web), baked into the buffer before the
    // client draws anything.
    waterfall.setLUT(Self.defaultLUT)
    waterfall.peakHold = true
    if let raw = UserDefaults.standard.string(forKey: "vibe.displayUnit"),
       let u = DisplayUnit(rawValue: raw) {
      displayUnit = u
    }
    updateBand()
  }

  // ── Transport glyph — one path monitor here (client-agnostic; the network interface the watch
  // is using is the same whichever backend we talk to). Was on UberClient; lifted so KiwiClient
  // doesn't have to duplicate it. ──
  private let pathMonitor = NWPathMonitor()
  private let pathQueue = DispatchQueue(label: "spikelink.path")
  private func startPathMonitor() {
    pathMonitor.pathUpdateHandler = { [weak self] path in
      // Order matters. The watch↔phone companion bridge advertises BOTH `.other` AND `.wifi`, so a
      // naive `.wifi`-first check shows WiFi whenever the phone is near even though every byte is
      // actually egressing through the relay. `.other` present = the phone link is up and IS the route,
      // so it wins; WiFi/cellular only mean direct egress once the relay is truly gone (phone off/away).
      let tr: Transport
      if path.status != .satisfied { tr = .none }
      else if path.usesInterfaceType(.other) { tr = .iphone }
      else if path.usesInterfaceType(.wifi) { tr = .wifi }
      else if path.usesInterfaceType(.cellular) { tr = .cellular }
      else { tr = .none }
      Task { @MainActor in
        guard let self, self.transport != tr else { return }
        self.transport = tr
        /* ★★★ AND TELL THE LIVE CLIENT, because the watch changes path MID-SESSION — that is the
         *  normal case, not an edge one. Walk away from the phone and the relay gives way to the
         *  watch's own wifi; walk back and it returns. A frame rate chosen once at connect would
         *  be wrong for most of the session.
         *  ★ VibeServer only: Kiwi's wf_speed is fixed during its handshake, and UberSDR is driven
         *    by LinkManager's measured ladder rather than by which interface is carrying it. */
        if let u = self.client as? UberClient, u.isVibe {
          u.onRelay = (tr == .iphone)
          u.applyVibeFrameRate()
        }
      }
    }
    pathMonitor.start(queue: pathQueue)
  }

  /// Band label + boundary edges for the ticker, from the tuned frequency (Region 1 HF plan).
  private func updateBand() {
    let b = BandPlan.band(for: frequency)
    bandName = b?.name ?? ""
    bandColor = b?.color
    bandLo = b?.lo ?? 0
    bandHi = b?.hi ?? 0
  }

  /// A sensible tuning step for a demod + frequency, adopted on a mode/profile change (mirrors the
  /// phone's mode+step conventions). Must be a member of the STEP menu's options.
  static func defaultStep(mode: String, hz: Double) -> Double {
    switch mode {
    case "wfm":            return 100_000                          // FM broadcast
    case "fm":             return hz > 30_000_000 ? 12_500 : 1_000 // VHF/UHF NFM channels vs HF
    case "am", "sam":
      if hz > 108_000_000, hz < 137_000_000 { return 25_000 }     // airband
      if hz < 1_705_000                       { return 9_000 }     // MW broadcast (Region 1)
      return 1_000                                                 // SW broadcast
    case "usb", "lsb":     return 1_000
    case "cwu", "cwl":     return 100
    case "dab":            return 1_000
    default:               return 1_000
    }
  }

  // ── Lifecycle ──────────────────────────────────────────────────────────────

  /// The server the picker chose, shown in the UI. Empty = show the picker.
  @Published var serverName = ""
  private var booted = false

  /// ★ The server is asking for a PIN we do not have. Mirrored from the client each
  /// tick so the UI can prompt no matter HOW the user got here — discovered,
  /// favourite, or a typed IP. The last two are the only routes that work over the
  /// Bluetooth relay, and neither could ever prompt before.
  @Published var needsPin = false
  /// ★★ ADMIN MODE, mirrored the same way as `needsPin`. The server EXEMPTS an admin session from
  /// the listening limit (enforceSessionLimit returns early on adminOk), so the countdown simply
  /// vanished — and a missing pill is indistinguishable from "this server has no limit", when the
  /// exemption is the thing worth knowing (Stuart, 2026-08-13). Said plainly instead.
  @Published var adminOk = false
  /// The owner's password is ARMED for the next connect (see UberClient.proveAdminForConnect).
  /// ★ "Armed", not "verified" — only the server can judge it, and it does that at the handshake.
  @Published var adminArmed = false
  @Published var adminArmFailed = false

  /// Arm the owner's password on the picker, so the connection that follows goes in as admin —
  /// past the user limit and exempt from the time limit.
  func armAdmin(_ password: String) {
    noteActivity()
    (client as? UberClient)?.proveAdminForConnect(password)
  }
  /// The radios behind a multi-radio VibeServer's front door — empty unless there is a choice.
  @Published var radioChoices: [VibeRadio] = []
  /// Which of them somebody is already listening to. Absent = not known yet, not free.
  @Published var radioBusy: [String: Bool] = [:]
  @Published var radioChoiceName = ""

  /// Pass the listener's choice down to the client, which then connects.
  func chooseRadio(_ r: VibeRadio, pin: String = "") {
    (client as? UberClient)?.chooseRadio(r, pin: pin)
    radioChoices = []
    noteActivity()
  }

  /// Radios whose PIN has been accepted DURING THIS SESSION.
  ///
  /// ★★★ NOT PERSISTED, AND DELIBERATELY. A PIN on a radio is the owner saying "not everybody" —
  ///     remembering the unlock on the watch would turn that into "not everybody, once". The
  ///     front-door PIN is saved against a favourite because it is the credential you need to
  ///     reach the server at all; this is a second door inside, and it is re-asked for.
  /// ★ Cleared on leaveServer and on every `start()`, so the next server's radio ids can never
  ///   inherit an unlock from the last one — ids are per-server and "rtl0" is on half of them.
  @Published var unlockedRadios: Set<String> = []
  /// The verified PIN for each unlocked radio, so choosing it can carry the right credential.
  private var radioPins: [String: String] = [:]
  func markRadioUnlocked(_ id: String, pin: String) {
    unlockedRadios.insert(id)
    radioPins[id] = pin
  }
  func pinForRadio(_ id: String) -> String { radioPins[id] ?? "" }
  /// The credential this connection already holds — tried silently against a locked radio before
  /// anybody is asked to type, so a MASTER PIN opens every radio with no prompt at all.
  var currentPin: String { pinForRetry }
  /// What we last connected to, so a PIN entered at the prompt can retry it.
  private(set) var lastConnect: (url: String, host: String, type: ServerType, name: String)?

  /// Retry the current server with a PIN the user has just typed.
  func retryWithPin(_ pin: String) {
    guard let c = lastConnect else { return }
    needsPin = false
    start(url: c.url, host: c.host, type: c.type, name: c.name, pin: pin)
  }

  /// Start (or switch to) a chosen server from the picker. Builds the backend client for the
  /// server's type (UberSDR or KiwiSDR), tearing down any previous one. One-time boot (battery +
  /// path monitor) runs on the first pick.
  func start(url: String, host: String, type: ServerType, name: String, pin: String = "") {
    // ★★★ RECOVER AN EMPTY HOST FROM THE URL. `SDRServer.host` is the VibeServer host:port and it
    //    DEFAULTS TO "" — the url is only a display key — so a VibeServer favourite that came from
    //    anywhere without that field (the phone's model has no host concept; iCloud sync carries
    //    what the phone stored) arrived here with nothing in it. `UberClient` then built
    //    "http:///vibeserver/auth", which is a VALID URL with a nil host, so the `guard let url`
    //    waved it through and we sat waiting on a request that had no address to go to.
    //
    //    ★★ That is the whole "VibeServer never works on the watch" hunt: -1001 (timed out, not
    //    refused, not unresolvable) and ZERO packets at the server, because none were ever sent.
    //    Network, subnet, mDNS, transport and Local Network permission were all innocent, which is
    //    why eliminating them one by one got us nowhere. Found by putting the host next to the
    //    error code on the wrist and seeing "-1001 @ " with nothing after the @.
    let host = host.isEmpty ? hostPort(url) : host
    serverName = name
    lastConnect = (url, host, type, name)
    needsPin = false
    // ★ Connecting IS a user action, so the idle clock starts here and any stale auto-stop notice
    //   goes: they have plainly read it, or they would not be back.
    noteActivity()
    clearAutoStopNotice()
    // ★ GitHub #52: picking a server is a new, deliberate connection — a certificate the person cancelled
    //   a moment ago is asked about again rather than silently refused (TlsTrustCenter's one-minute memory
    //   exists so two SOCKETS of one connection never ask twice, not to overrule a fresh choice).
    TlsTrustCenter.shared.clearDeclines()
    // ★ Radio ids are per-server ("rtl0" is on half of them) — an unlock must never cross.
    unlockedRadios = []
    radioPins = [:]
    // ★ Admin belongs to the SESSION, not to the watch. Carried into a new connection it would
    //   claim an exemption this server has never granted — and hide a countdown that is running.
    adminOk = false
    adminArmed = false; adminArmFailed = false
    sessionSecsLeft = -1; sessionLimitMin = 0; sessionLimitSoft = false
    sessionShownMarks.removeAll(); sessionNoticeDone = false
    sessionNotice = nil; showSessionPill = false; sessionPillUntil = 0; sessionEnded = false; sessionExpiredSaid = false
    sessionDeadline = nil; lastServerSecs = -1; sessionNoticeUntil = 0
    evicted = false
    client?.goIdle()
    everGotRow = false
    lastRowsPushed = 0

    let c: any SDRClient
    switch type {
    case .kiwi, .web888:
      // Same client; only the WebSocket path prefix differs (KiwiClient.wsURL).
      let k = KiwiClient(url: url, waterfall: waterfall, variant: type)
      // Set BEFORE start(): the first wf_speed goes out during the handshake.
      k.onRelay = (transport == .iphone)
      c = k
    case .owrx:
      c = OwrxClient(url: url, waterfall: waterfall)
    case .fmdx:
      c = FmDxClient(url: url)
    case .vibeserver:
      // VibeServer = the shim's UberSDR-style server → the UberClient in VibeServer mode (LAN ws://, PIN,
      // ADPCM audio). `host` is host:port; scheme from the url (https/wss → secure).
      let u = UberClient(waterfall: waterfall)
      u.isVibe = true
      // ★ BEFORE start(), exactly as the Kiwi case above: the first fftRate goes out as soon as
      //   the spectrum socket is ready, and it must already know which path it is on.
      u.onRelay = (transport == .iphone)
      u.secure = url.hasPrefix("https") || url.hasPrefix("wss")
      u.host = host
      u.vibePin = pin
      pinForRetry = pin
      c = u
    default:  // .ubersdr
      let u = UberClient(waterfall: waterfall)
      // ★★ DERIVE THE SCHEME, as the .vibeserver branch above already does. `secure` defaults
      //    to TRUE, so a LOCAL UberSDR served over plain HTTP was given https for the auth
      //    call and wss:// for the sockets — it could never connect. Every public UberSDR is
      //    https, which is why this survived: only a LAN instance exposes it.
      //    ★ Half of this bug was postConnection's hardcoded "https://" (fixed separately);
      //      this is the other half, and fixing only that one would still have failed at the
      //      WebSocket. Found via Stuart's test: on a Series 6, OWRX connected by local
      //      address and UberSDR did not.
      u.secure = url.hasPrefix("https") || url.hasPrefix("wss")
      u.host = host
      c = u
    }
    client = c
    // ★★★ AND THE ROW CLOCK, WHICH IS THE ONE THAT LIES LOUDEST. `lastRowAt` is written when a
    //     spectrum row arrives and was NEVER cleared — so every connection after the first in an
    //     app session inherited a timestamp minutes old. The overlay's test is "rows have been
    //     seen and have now stopped for 10s", which that satisfies INSTANTLY, so a perfectly
    //     healthy new session was met with "Lost the server — Spectrum stopped" until its first
    //     row landed (Stuart, 2026-08-18: "it happens on all servers as its just happened on mine
    //     too"). Nil is the honest value: this session has seen nothing yet, which is what the
    //     cold-start message is FOR.
    // ★★ Stale state surviving a session change, presented as a measurement of the new session.
    //    The same shape as the audio-path gates chased earlier today — the clock was right, it
    //    was just timing the wrong thing.
    lastRowAt = nil
    // Clear cross-backend state so nothing from the previous server lingers (e.g. OWRX's profiles menu
    // showing over an FM-DX session). driverTick re-mirrors from the new client on the next tick anyway.
    profiles = []; clients = 0; chatLog = []; chatActivity = 0
    dabProgrammes = []; aircraft = []; fmdx = nil; stationName = ""
    connectError = nil
    // SQUELCH RESETS WITH THE SERVER. A threshold is only meaningful against the noise floor it was
    // set on, and each backend reads on its own scale entirely (SNR dB vs dBm vs OWRX's smeter dB).
    // Carrying it across would mean arriving at a new server to unexplained SILENCE — the exact
    // failure the visible-squelch work exists to prevent.
    sql = -1; sqlSignal = 0
    bandwidthWarning = nil; kiwiDropsSince = nil; relayHeavySince = nil
    frequency = c.frequency
    mode = c.mode
    updateBand()

    if !booted { booted = true; startBatteryMonitor(); startPathMonitor(); startAutoStopWatchdog() }
    c.start()
  }

  /// Back out to the instance picker (the menu's SERVERS tile). Drops the sockets/audio.
  func backToPicker() {
    client?.goIdle()
    serverName = ""
  }

  /// Called from the ported ContentView's 20fps driver tick. Drains the audio-synced
  /// spectrum delay queue (the spike's own row cadence — MUST run on the main actor) and
  /// mirrors the client's state onto our published surface.
  func driverTick(now: Double) {
    guard let client else { return }
    client.drainSpectrum(now: now)
    if connectError != client.lastError { connectError = client.lastError }
    if backendStatus != client.status { backendStatus = client.status }
    if dbgFps != client.framesPerSec { dbgFps = client.framesPerSec }
    if dbgKbps != client.kbps { dbgKbps = client.kbps }
    // Only a VibeServer (UberClient in vibe mode) can ask for a PIN.
    let wantsPin = (client as? UberClient)?.needsPin ?? false
    if needsPin != wantsPin { needsPin = wantsPin }
    let isAdmin = (client as? UberClient)?.adminOk ?? false
    if adminOk != isAdmin {
      adminOk = isAdmin
      // ★★★ UNLOCKING STOPS THE CLOCK, HERE AND NOW. The server exempts an admin the moment it
      //     accepts the password (enforceSessionLimit returns early on adminOk), but our countdown
      //     runs LOCALLY between the server's messages and only re-bases when it next speaks — so
      //     it carried on ticking down towards a deadline that had already ceased to exist, and
      //     the owner watched a threat that would not be carried out (Stuart, 2026-08-13: "the
      //     admin password in the hardware button should also remove the time limits too" — the
      //     server had; the watch had not caught up).
      if isAdmin {
        sessionDeadline = nil
        lastServerSecs = -1
        sessionSecsLeft = -1
        showSessionPill = false
        sessionNotice = nil
      }
    }
    let armed = (client as? UberClient)?.adminProved ?? false
    if adminArmed != armed { adminArmed = armed }
    let armFail = (client as? UberClient)?.adminProveFailed ?? false
    if adminArmFailed != armFail { adminArmFailed = armFail }
    // ★★ …and only a MULTI-RADIO VibeServer can ask which radio. Mirrored the same way as the PIN
    //    and for the same reason: driven by the CLIENT saying it needs an answer, so it does not
    //    matter which route reached the server — a favourite, the last one on launch, or the phone
    //    handing one over. A prompt wired to one route sits invisible on the others.
    let offer = (client as? UberClient)?.radioChoices ?? []
    if radioChoices != offer { radioChoices = offer }
    let busy = (client as? UberClient)?.radioBusy ?? [:]
    if radioBusy != busy { radioBusy = busy }
    let offerName = (client as? UberClient)?.radioChoiceName ?? ""
    if radioChoiceName != offerName { radioChoiceName = offerName }
    if let u = client as? UberClient, vibeDiag != u.vibeDiag { vibeDiag = u.vibeDiag }
    let ic = (client as? UberClient)?.icom
    if icom != ic { icom = ic }
    // ★ An Icom refusal (the owner lock, or the radio saying no) — one pill per bump; UberClient already holds it to
    //   one per 4 s.
    if let u = client as? UberClient, u.icomNoticeSeq != icomNoticeSeen {
      icomNoticeSeen = u.icomNoticeSeq
      if !u.icomNotice.isEmpty { notify(u.icomNotice, for: 3) }
    }
    if let u = client as? UberClient {
      if evicted != u.evicted { evicted = u.evicted }
      // ★ The SERVER's word on the session, not our local clock. The countdown is a
      // courtesy; these messages are the truth, and they carry the cooldown.
      if u.sessionEnded, !sessionEnded { sessionEnded = true }
      if cooldownRefused != u.cooldownRefused { cooldownRefused = u.cooldownRefused }
      if cooldownSecs != u.cooldownSecs { cooldownSecs = u.cooldownSecs }
      if kicked != u.kicked { kicked = u.kicked }
      if kickedSecs != u.kickedSecs { kickedSecs = u.kickedSecs }
      if banned != u.banned { banned = u.banned }
      if serverBusy != u.serverBusy { serverBusy = u.serverBusy }
      if takeoverPossible != u.takeoverPossible { takeoverPossible = u.takeoverPossible }
      if sessionLimitMin != u.sessionLimitMin { sessionLimitMin = u.sessionLimitMin }
      if sessionLimitSoft != u.sessionLimitSoft { sessionLimitSoft = u.sessionLimitSoft }
      // The SERVER's word re-bases the clock; between its messages we run the clock
      // ourselves, which is what makes the pill actually count down.
      if u.sessionSecsLeft != lastServerSecs {
        lastServerSecs = u.sessionSecsLeft
        sessionDeadline = u.sessionSecsLeft >= 0 ? now + Double(u.sessionSecsLeft) : nil
      }
      if let d = sessionDeadline {
        let left = max(0, Int((d - now).rounded()))
        if sessionSecsLeft != left { sessionSecsLeft = left }
      } else if sessionSecsLeft != -1 {
        sessionSecsLeft = -1
      }
      updateSessionPill(now: now)
    }
    // ★ NEVER let a 0 blank the count. While we are CONNECTED, 0 is not a truthful listener
    // count — we are ourselves a client — so it only ever means "the server has not told us
    // yet". OWRX sends `clients` on CHANGE, so after a reconnect or a profile switch there may
    // be no message until somebody joins or leaves, and the glyph would sit blank for minutes
    // while the chat sheet (opened later, after an update arrived) showed the real number.
    // Hold the last known value instead; goIdle() resets it to 0 on a real disconnect.
    if client.clients > 0, clients != client.clients { clients = client.clients }
    if profiles != client.profiles { profiles = client.profiles }
    if stationName != client.stationName { stationName = client.stationName }
    if dabProgrammes != client.dabProgrammes { dabProgrammes = client.dabProgrammes }
    if dabScale != client.dabScale { dabScale = client.dabScale }
    if dabActiveId != client.dabActiveId { dabActiveId = client.dabActiveId }
    if dabEnsembleName != client.dabEnsembleName { dabEnsembleName = client.dabEnsembleName }
    if dabAvailable != client.dabAvailable { dabAvailable = client.dabAvailable }
    if dabActive != client.dabActive { dabActive = client.dabActive }
    if dabBlockName != client.dabBlockName { dabBlockName = client.dabBlockName }
    if dabBlockNames != client.dabBlockNames { dabBlockNames = client.dabBlockNames }
    if dabDlsText != client.dabDlsText { dabDlsText = client.dabDlsText }
    if dabNoDecoder != client.dabNoDecoder { dabNoDecoder = client.dabNoDecoder }
    if aircraft != client.aircraft { aircraft = client.aircraft }
    if receiverLat != client.receiverLat { receiverLat = client.receiverLat }
    if receiverLon != client.receiverLon { receiverLon = client.receiverLon }
    if chatActivity != client.chatActivity { chatActivity = client.chatActivity }
    if chatLog != client.chatLog { chatLog = client.chatLog }
    if fmdx != client.fmdxInfo { fmdx = client.fmdxInfo; if let i = client.fmdxInfo { learnStation(i) } }

    if frequency != client.frequency { frequency = client.frequency; updateBand() }
    if mode != client.mode {
      mode = client.mode
      // Adopt a mode/band-appropriate tuning step on a demod change (profile switch or manual mode).
      // Matches the phone's mode+step pairing; the user can still override via the STEP menu after.
      step = Self.defaultStep(mode: mode, hz: client.frequency)
    }
    let sp = client.displaySpanHz   // the on-screen width, held across a reconnect (no snap)
    if span != sp { span = sp }
    if icom?.scopeFixed == true, let u = client as? UberClient {
      if scopeCentre != u.centerHz { scopeCentre = u.centerHz }
      let ss = u.binBandwidth * Double(max(u.binCount, 0))
      if scopeSpan != ss { scopeSpan = ss }
    }
    // Bookmark gating ranges (see canTune/inCoverage). Cheap to mirror; changes rarely.
    if tuneMin  != client.tuneMinHz  { tuneMin  = client.tuneMinHz  }
    if tuneMax  != client.tuneMaxHz  { tuneMax  = client.tuneMaxHz  }
    if coverMin != client.coverMinHz { coverMin = client.coverMinHz }
    if coverMax != client.coverMaxHz { coverMax = client.coverMaxHz }
    // Passband edges → the VFO's dashed LSB/USB lines (drawVFO), and the bandwidth UI.
    if filtLo != client.bwLow { filtLo = client.bwLow }
    if filtHi != client.bwHigh { filtHi = client.bwHigh }
    // Signal meter — bar fill + SNR text, computed for free by the spectrum DSP. Round the
    // text so it doesn't invalidate the view on sub-dB jitter.
    if icom != nil {
      /* ★★★ AN ICOM'S METER IS THE RADIO'S OWN — from the `icom` status line, in S-units, whatever unit the Display
       *  menu picked: the scope is relative to the radio's REF level, not dBFS, so an SNR or dBFS figure derived
       *  from it would be a number about nothing. "S—" until the radio has been read. */
      let sm = IcomRadio.sMeter((client as? UberClient)?.icomSDb)
      let lv = sm?.frac ?? 0
      if abs(level - lv) > 0.005 { level = lv }
      let mt = sm?.text ?? "S\u{2014}"
      if meter != mt { meter = mt }
      if sql >= 0 { sql = -1 }   // ★ our squelch does not exist on an Icom — never draw its needle
    } else {
    if abs(level - client.signalLevel) > 0.005 { level = client.signalLevel }
    let mt = Self.meterText(unit: meterUnit, snrDb: client.signalDb, dbfs: client.signalDbfs + visualGainDb)
    if meter != mt { meter = mt }
    }
    let sn = sqlNorm(needleDb(client))  // signal on the needle's 0..1 scale, per backend
    if abs(sqlSignal - sn) > 0.004 { sqlSignal = sn }
    // ★ A squelch remembered for this VibeServer (GitHub #28) — put the needle where the gate is.
    if let u = client as? UberClient, u.squelchRestoreSeq != squelchRestoreSeen {
      squelchRestoreSeen = u.squelchRestoreSeq
      sql = u.savedSquelchOn ? sqlNorm(u.savedSquelchDb) : -1
    }

    // A new row was drawn → the spectrum is alive.
    if client.rowsPushed != lastRowsPushed {
      lastRowsPushed = client.rowsPushed
      lastRowAt = Date()
      if !everGotRow { everGotRow = true }
      // Rows are flowing again — the resume is over, whatever the status string still says.
      if resumingFromPause { resumingFromPause = false }
    }

    // ★ GRACE, NOT A BLINDFOLD. If the spectrum has not returned within 10s this is no longer
    //   "resuming" — it is a real failure, and the honest warnings must be allowed through.
    if resumingFromPause {
      if resumeAt == 0 { resumeAt = now }
      else if now - resumeAt > 10 { resumingFromPause = false }
    }

    // Our own socket-health score, standing in for the phone's link meter.
    let sl = client.framesPerSec > 0 ? 3 : (everGotRow ? 1 : 3)
    if serverLink != sl { serverLink = sl }

    // THROTTLE RUNG — how far Link Management has had to back off (1 = full rate).
    //
    // The glyph must not go green just because we successfully compensated. Once the ladder
    // steps down, frames arrive punctually again and every gap-based signal reads HEALTHY —
    // while the user is looking at a jerkier waterfall than they asked for. That is the link
    // being bad, not good, and the indicator has to say so or it is lying by omission.
    // ADAPTIVE rung, not the wire rate: a rate the USER pinned (Low Data mode, for a metered
    // plan) is a preference, not a symptom, and must never show a permanent red link.
    let rung = client.adaptiveRung
    if throttleRung != rung { throttleRung = rung }
    let settling = client.linkSettling
    if linkSettling != settling { linkSettling = settling }

    // Heavy-server advisory — only meaningful on the iPhone relay (own wifi/cellular has headroom).
    //
    // ★★ THE OLD 55 KB/s THRESHOLD COULD NEVER FIRE, and that is why Stuart only ever saw the
    //    disconnect. `inboundKbPerSec` measures what ARRIVED, and the relay's real-world ceiling is
    //    ~25-62 KB/s (200-500 kbps). A server demanding 70 KB/s does not deliver 70 — it delivers
    //    whatever the link manages, ~30, and then drops. So the meter reads BELOW the threshold
    //    precisely when the link is failing. We were watching DEMAND through a window that only
    //    shows DELIVERY, and delivery is capped by the very thing we wanted to detect.
    //
    //    ★ 25 KB/s, and this is now MEASURED rather than guessed (Stuart's OWRX, 2026-07-20):
    //
    //        WFM/DAB audio alone   23.8 KB/s   (195 kbps — and it CANNOT be lowered, see OwrxClient)
    //        FFT / waterfall       18-53 KB/s  (also cannot be lowered)
    //        together              42-77 KB/s  against a Bluetooth ceiling of ~25-62 KB/s
    //
    //      So on this class of profile the audio ON ITS OWN reaches the bottom of what the relay
    //      can carry. 25 is the point where "you are at the limit of Bluetooth" stops being a
    //      prediction and becomes a description — and it is comfortably reachable by the meter,
    //      which the old 55 never was (delivery is capped by the very thing we want to detect).
    //
    //      Deliberately BELOW the earlier 40: the warning has to arrive while there is still
    //      something the user can do about it, and there is no lever left inside the app.
    let kb = client.inboundKbPerSec
    let relayHeavy = transport == .iphone && kb > 25

    // ★ AND THE RECONNECT ITSELF IS EVIDENCE. A reconnect while on the relay is the symptom the
    //   user actually experiences, and it needs no threshold to be believed — if we are dropping
    //   and re-establishing over Bluetooth, the link is the problem whatever the meter says. This
    //   is the case a throughput test structurally cannot catch, because a dropped socket delivers
    //   0 KB/s.
    //
    //   ★ BUT A KIWI RECONNECT IS NOT EVIDENCE OF ANYTHING OF THE SORT. Plenty of KiwiSDRs kick you
    //   after a fixed listening time, or when an owner/slot limit bites — and that arrives as a
    //   closed socket and a reconnect, exactly like a failing link. Blaming Bluetooth for it sent
    //   the user off to change their connection over a server rule no connection can fix (Stuart hit
    //   this on a server that always kicks him after a few seconds). Kiwi therefore needs the
    //   THROUGHPUT evidence — a link genuinely too heavy still reads heavy — and gets its own
    //   advisory below. The reconnect-alone shortcut stays for OWRX, whose FFT firehose really does
    //   drown the relay, and which has no comparable kick behaviour.
    let isKiwi = client is KiwiClient
    let relayDropping = transport == .iphone && client.status.hasPrefix("reconnect") && !isKiwi

    // ── Graded relay load, for the connection glyph ────────────────────────
    // The advisory pill above is BINARY and arrives after a 4s dwell. The glyph
    // shows the same truth continuously, so "getting close" is visible before
    // "at the limit" — the pill tells you, the glyph lets you watch it coming.
    //
    // ★ 20 → 30 KB/s (Stuart's call). 20 is exactly where the two backends that
    // must never false-trigger sit: Kiwi on the relay is capped to land ~20 KB/s
    // (KiwiClient.topWfSpeed) and UberSDR at full rate is ~12.4 KB/s of
    // waterfall plus ~7 of audio, also ~20. So the ramp begins where "heavier
    // than anything Kiwi or UberSDR asks for" begins — a session at either
    // baseline stays green, and only a genuinely heavier server tints it.
    //
    // ★ 30 is FIELD-OBSERVED, not derived: Stuart watched the
    // relay sit at 30 KB/s repeatedly with no hiccup (2026-07-26). Breathing at
    // the pill's 25 would therefore fire during perfectly healthy use, and an
    // indicator that cries wolf gets ignored exactly when it matters.
    //
    // The pill (>25, 4s dwell) still fires FIRST and that is deliberate: amber
    // glyph → advisory pill → red → breathing is a graded escalation, not two
    // opinions. Do not "align" them by dragging the glyph down to 25.
    //
    // ★★ AND THEY MUST STAY LOW. `inboundKbPerSec` is DELIVERY,
    // and the relay caps delivery at ~40 KB/s (measured 2026-07-26: asked 56 and
    // 64 KB/s over the relay, got a stable ~40). So any ceiling ABOVE ~40 is
    // unreachable and the indicator would be dead code — the identical mistake
    // the old 55 KB/s pill threshold made. Do not "improve" these upward.
    //
    // EWMA, because a zoom raises the byte rate at the same fps and a raw meter
    // would flicker the glyph on every crown turn.
    if transport == .iphone {
        relayKbSmoothed += (Double(kb) - relayKbSmoothed) * 0.3
        let load = (relayKbSmoothed - 20.0) / (30.0 - 20.0)
        // ★★ A DROP OUTRANKS THE METER. Throughput measures DEMAND against a
        // ceiling we assume is ~30 KB/s — but the ceiling COLLAPSES at the edge
        // of Bluetooth range, so a link failing at 15 KB/s would sit green while
        // the user watches it fall apart. A reconnect on the relay needs no
        // threshold to be believed, and it is the one case a throughput test
        // structurally cannot see, because a dropped socket delivers nothing.
        // Same evidence the advisory pill uses, so glyph and pill agree.
        let clamped = relayDropping ? 1.6 : max(0, min(1.6, load))
        if abs(clamped - relayLoad) > 0.01 { relayLoad = clamped }
    } else if relayLoad != 0 {
        // WiFi and cellular have headroom — their glyphs never discolour.
        relayLoad = 0
        relayKbSmoothed = 0
    }


    // A backend that has told us WHY in plain English (Kiwi's full/password refusals) owns the
    // explanation. Never talk over it with a guess about the link.
    let serverExplained = client.lastError != nil

    // KIWI KEEPS DROPPING — server-side, whatever the transport. Repeated reconnects on a server
    // that connected fine is the signature of a listening-time or slot limit, not of a bad link.
    if isKiwi, !serverExplained, everGotRow, client.status.hasPrefix("reconnect") {
      if kiwiDropsSince == nil { kiwiDropsSince = now }
      if let st = kiwiDropsSince, now - st >= 3, bandwidthWarning == nil {
        bandwidthWarning = "This KiwiSDR keeps ending the session. Many limit how long you can "
          + "listen, or how many people at once — it isn\u{2019}t your connection. Try another KiwiSDR."
        warningIcon = "person.crop.circle.badge.exclamationmark"
      }
    } else if !client.status.hasPrefix("reconnect") {
      kiwiDropsSince = nil
    }

    if serverExplained {
      // The refusal card says it properly; drop any link guess we'd already put up.
      if bandwidthWarning != nil { bandwidthWarning = nil }
    } else if relayHeavy || relayDropping {
      if relayHeavySince == nil { relayHeavySince = now }
      // Dropping needs no dwell — it has already happened. Heaviness waits ~4s so a spike cannot nag.
      if let st = relayHeavySince, relayDropping || now - st >= 4, bandwidthWarning == nil {
        warningIcon = "wifi.exclamationmark"
        bandwidthWarning = relayDropping
          ? "Too heavy for the phone\u{2019}s Bluetooth link — it keeps dropping. Switch to the watch\u{2019}s own Wi-Fi or cellular."
          // ★★ ADVISORY, NOT A VERDICT. This fires while the link is still WORKING — it is a
          //    throughput reading against a fixed ceiling, and "at the limit" plus "use Wi-Fi"
          //    told a user to change something that was streaming perfectly stably (Stuart,
          //    2026-07-30, on OWRX). The two cases beside each other need different voices: the
          //    `relayDropping` branch above describes a failure that HAS happened, so it
          //    instructs; this one describes a margin getting thin, so it offers.
          //    ★ See methodGlyph's note on what green promises — near the edge of Bluetooth range
          //      the real ceiling collapses, so being near the limit genuinely may not bite.
          : "Close to the phone\u{2019}s Bluetooth limit (~\(kb) KB/s). If you hit problems, switch to the watch\u{2019}s own Wi-Fi or cellular."
      }
    } else {
      relayHeavySince = nil
      // Hysteresis, so a server sitting right on the line cannot flicker the pill on and off.
      // Kiwi's own drop advisory is not about the link, so the link conditions must not clear it.
      if bandwidthWarning != nil, kiwiDropsSince == nil,
         transport != .iphone || kb <= 18 { bandwidthWarning = nil }
    }

    // Surface a RECONNECT so the UI shows the "Reconnecting" pill, not the hard "link lost"
    // overlay (a phone-companion concept — there's no watch↔phone link to lose here). We're
    // recovering whenever frames have stopped after having flowed, and we're NOT intentionally
    // backgrounded (wrist-down keeps the audio and drops the waterfall on purpose).
    // ★★★ A GAP, NOT A TICK. This read `framesPerSec == 0` — one whole-second window with no frame —
    //     which at 15 fps meant something and at a fixed 5 fps over a bursty relay means nothing:
    //     one empty second is ordinary, and the pill said "reconnecting" while nothing reconnected
    //     (Stuart, 2026-09-17: "dropping the spectrum connection", the link detector silent). Three
    //     seconds without a row is fifteen missing frames at 5 fps — that is a stall worth naming.
    let rowGap = lastRowAt.map { Date().timeIntervalSince($0) } ?? 0
    // ★ An Icom transmitting or off CI-V sends no sweeps ON PURPOSE (the server froze the scope): its banner says
    //   so, and a "reconnecting" pill beside it would be a false alarm.
    let recovering = everGotRow && rowGap > 3.0 && !isBackground && !(vibe?.icomQuiet ?? false)
    let newWhy = recovering ? "reconnecting" : "live"
    if why != newWhy { why = newWhy }

    // The "state" channel is always fresh on a direct link — touch it about once a second
    // so ContentView's hint debouncer has a clock even when rows have stopped.
    stateTick += 1
    if stateTick >= 20 { stateTick = 0; lastStateAt = Date() }
  }

  func ping() { /* no phone to announce ourselves to */ }

  /// True while the spectrum has been intentionally dropped for wrist-down (audio keeps
  /// playing). Used by the scene handler to tell a real suspend from a quick glance-away.
  /// ★ This reads the STATUS STRING, which LAGS: on wrist-up over a weak link the status stays
  /// "background…" until the spectrum socket actually reconnects, so isBackground alone stays true
  /// while you are looking at a black screen. Keep it for the RESUME logic (it means "the socket
  /// was dropped, reopen it"); do NOT use it to suppress warnings — use `deliberatelyPaused`.
  var isBackground: Bool { client?.status.hasPrefix("background") ?? false }

  /// Set by the scene handler: true while the app is foreground/active (wrist UP, screen on).
  @Published var sceneActive = true {
    didSet {
      guard sceneActive != oldValue else { return }
      // ★★ WRIST UP AFTER A DELIBERATE PAUSE IS NOT A FAULT. We dropped the spectrum socket
      //    ourselves; reopening it takes a second or two, during which `isBackground` is still
      //    true and `deliberatelyPaused` has ALREADY gone false (the wrist is up) — so every
      //    warning path fired and the user was told the link was poor and the connection had
      //    dropped, about work the app chose to do. Latch the resume instead and say so.
      if sceneActive, isBackground { resumingFromPause = true; resumeAt = 0 }
      if !sceneActive { resumingFromPause = false }
    }
  }

  /// True from wrist-up until the spectrum actually comes back (or the grace expires). Drives
  /// the "Resuming from power saving…" pill in place of the drop/weak-link wording.
  @Published private(set) var resumingFromPause = false
  /// driverTick timestamp the resume began; 0 = not stamped yet (no Date() in the tick path).
  private var resumeAt: Double = 0

  /// We are DELIBERATELY power-saving: the spectrum was dropped AND the wrist is actually down.
  /// The WARNING + GLYPH logic keys off this, not isBackground — so a wrist-UP moment where the
  /// spectrum simply cannot recover on a weak link reads honestly ("reconnecting", non-green)
  /// instead of being mistaken for a deliberate pause. (The shower / erratic-link bug, 2026-07-23.)
  var deliberatelyPaused: Bool { isBackground && !sceneActive }

  // ── Scene lifecycle passthroughs (the spike's socket watchdog) ──────────────
  func resume() { client?.resumeSpectrum() }
  func reconnectIfNeeded() { client?.reconnectIfNeeded() }
  /// Foreground recovery — see UberClient.wake (cures the slow spectrum restore after a background).
  func wake() { client?.wake() }
  func suspend() { client?.suspend() }

  // ── Controls the ported views call ──────────────────────────────────────────
  // Tuning COALESCES crown detents over 100ms rather than firing the client per detent.
  // Stuart prefers the heavier, deliberate feel: the readout advances in step with the tune
  // that actually happens, instead of predicting instantly per detent and then visibly
  // JUMPING when the server echo corrects a guess. 100ms matches the server tune rate
  // (UberClient sendTuneThrottled) and Buddy's crown coalesce, so the two apps feel the same.
  private var pendingTune = 0
  private var tuneFlushScheduled = false

  func tune(delta: Int) {
    noteActivity()
    pendingTune += delta
    guard !tuneFlushScheduled else { return }
    tuneFlushScheduled = true
    // asyncAfter, NOT Timer: while the crown turns the run loop is in TRACKING mode and a
    // default-mode timer would never fire (see WatchLink.scheduleFlush for the full story).
    DispatchQueue.main.asyncAfter(deadline: .now() + 0.1) { [weak self] in
      guard let self else { return }
      self.tuneFlushScheduled = false
      guard self.pendingTune != 0 else { return }
      let d = self.pendingTune; self.pendingTune = 0
      self.client?.tune(delta: d, step: self.step)
      self.frequency = self.client?.frequency ?? self.frequency
    }
  }

  func zoom(delta: Int) { noteActivity(); client?.zoom(delta: delta) }

  /// LOCAL volume nudge — cosmetic (see `volume`). One detent = one 1/16 step, matching the
  /// companion's quantisation so the meter feels the same.
  func volume(delta: Int) {
    noteActivity()
    volume = min(1, max(0, volume + Double(delta) / 16))
    if !muted { client?.setVolume(volume) }   // drives the engine's real output gain
  }

  func setMuted(_ m: Bool) {
    noteActivity()
    muted = m
    client?.setVolume(m ? 0 : volume)          // real mute/unmute, not just a glyph
  }

  func setMode(_ m: String) {
    noteActivity()
    client?.setMode(m)
    mode = client?.mode ?? mode
  }

  var isOwrx: Bool { client is OwrxClient }   // for the OWRX-specific tutorial line

  func setStep(_ hz: Double) { noteActivity(); step = hz }
  func setDabScale(_ s: Double) { noteActivity(); client?.setDabScale(s); dabScale = s }
  /// ★ Enter or leave DAB. `dabActive` is set optimistically so the screen changes on the tap
  ///   rather than a second later when the first `dab` message lands — a watch button that does
  ///   nothing for a second reads as a watch button that did not work.
  func setDabMode(_ on: Bool) { noteActivity(); client?.setDabMode(on); dabActive = on; if !on { dabProgrammes = [] } }
  func stepDabBlock(_ delta: Int) { noteActivity(); client?.stepDabBlock(delta) }
  /// ★ Absolute, for the picker — see the protocol note on why a delta is wrong there.
  func setDabBlockIndex(_ index: Int) { noteActivity(); client?.setDabBlockIndex(index) }
  func selectDabService(_ id: Int) { noteActivity(); client?.selectDabService(id) }

  /// Passband edges (Hz offsets from carrier). Pushed to the server + mirrored to filtLo/filtHi
  /// (which drive the VFO's dashed sideband lines).
  func setBandwidth(_ low: Double, _ high: Double) {
    noteActivity()
    client?.setBandwidth(low, high)
    filtLo = low; filtHi = high
  }

  /// Crown step per demod: fine for voice (0.1 kHz), coarse for wide FM. Hz.
  func bwStep() -> Double {
    switch mode {
    case "wfm":               return 5_000
    case "fm", "nfm":         return 500
    default:                  return 100     // am/sam/usb/lsb/cw — 0.1 kHz
    }
  }

  /// Symmetric-sideband modes default to SYNC ON (adjusting one edge mirrors the other);
  /// SSB is asymmetric so it defaults OFF. The user can override either way.
  var symmetricMode: Bool { !(mode == "usb" || mode == "lsb") }

  /// Absolute tune, from the numpad.
  func tune(toHz hz: Double) {
    noteActivity()
    client?.tuneTo(hz)
    frequency = client?.frequency ?? frequency
  }

  // ── Bookmark recall + transient notice pill ──────────────────────────────────
  /// A short-lived notice shown as a pill over the waterfall (bookmark refusals etc). nil = none.
  @Published var notice: String? = nil
  private var noticeTask: Task<Void, Never>? = nil
  func notify(_ text: String, for seconds: Double = 2.5) {
    notice = text
    noticeTask?.cancel()
    noticeTask = Task { @MainActor [weak self] in
      try? await Task.sleep(nanoseconds: UInt64(seconds * 1_000_000_000))
      if !Task.isCancelled { self?.notice = nil }
    }
  }

  /// Recall a bookmark: retune + set demod on the CURRENT server. NEVER switches an OWRX profile —
  /// if the frequency is outside the window tunable right now, refuse and warn rather than clamp.
  func recall(_ b: Bookmark) {
    noteActivity()
    guard canTune(b.frequency) else { notify("Frequency Range Not Available"); return }
    if !b.mode.isEmpty, b.mode != mode { setMode(b.mode) }
    tune(toHz: b.frequency)
  }

  // ── Battery ─────────────────────────────────────────────────────────────────
  private func startBatteryMonitor() {
    let dev = WKInterfaceDevice.current()
    dev.isBatteryMonitoringEnabled = true
    let read = { [weak self] in
      let lvl = Double(WKInterfaceDevice.current().batteryLevel)
      Task { @MainActor in self?.battery = lvl }
    }
    read()
    let t = Timer(timeInterval: 60, repeats: true) { _ in read() }
    RunLoop.main.add(t, forMode: .common)
    batteryTimer = t
  }

  // ── Waterfall palettes ───────────────────────────────────────────────────────
  /// Expand an evenly-spaced RGB stop list to a 256-entry RGBA LUT by linear interpolation.
  /// (The waterfall buffer maps intensity 0…255 → LUT index → colour.)
  nonisolated static func buildLUT(_ stops: [(Double, Double, Double)]) -> [UInt8] {
    var lut = [UInt8](repeating: 0, count: 256 * 4)
    let segs = Double(stops.count - 1)
    for i in 0..<256 {
      let p = Double(i) / 255.0 * segs
      let s = min(Int(p), stops.count - 2)
      let f = p - Double(s)
      let a = stops[s], b = stops[s + 1]
      lut[i * 4 + 0] = UInt8(max(0, min(255, (a.0 + (b.0 - a.0) * f).rounded())))
      lut[i * 4 + 1] = UInt8(max(0, min(255, (a.1 + (b.1 - a.1) * f).rounded())))
      lut[i * 4 + 2] = UInt8(max(0, min(255, (a.2 + (b.2 - a.2) * f).rounded())))
      lut[i * 4 + 3] = 255
    }
    return lut
  }

  /// ★★ The wrist's DEFAULT palette — Jet, like the app and the web (Stuart 12-02; it was Sonar
  /// Green). One place: the menu's @AppStorage default, Reset, the legacy "sync" value and every
  /// unknown-id fallback all read this.
  nonisolated static let defaultPaletteId = "jet"
  static let defaultPalette: WFPalette = .jet
  static let defaultLUT: [UInt8] = buildLUT(WFPalette.jet.stops)

  /// The selectable palettes (plus the SYNC sentinel first — see WFPalette.sync). LUTs are built
  /// lazily on first use and cached by the struct.
  static let palettes: [WFPalette] = WFPalette.all

  /// The selectable VFO colours. ★ There was a "Sync" entry here that was just Orange under another
  /// name — it promised to follow the phone and never did. Removed; pick a colour.
  static let vfoColours: [VfoColour] = [
    .init(id: "orange",  name: "Orange",  hex: "#FF8C00"),
    .init(id: "red",     name: "Red",     hex: "#FF3B30"),
    .init(id: "yellow",  name: "Yellow",  hex: "#FFD60A"),
    .init(id: "green",   name: "Green",   hex: "#34C759"),
    .init(id: "cyan",    name: "Cyan",    hex: "#32ADE6"),
    .init(id: "blue",    name: "Blue",    hex: "#0A84FF"),
    .init(id: "magenta", name: "Magenta", hex: "#FF375F"),
    .init(id: "white",   name: "White",   hex: "#FFFFFF"),
  ]

  /// Apply a saved palette choice to the waterfall.
  /// ★ A wrist that already stored "sync" keeps working: it always meant "the default" (Sonar Green
  /// until 12-02, Jet now), so it follows the default. Without this the upgrade would fall through to
  /// the default anyway, but silently — say it instead.
  func applyPalette(_ id: String) {
    let chosen = id == "sync" ? SpikeLink.defaultPaletteId : id   // legacy pref, see note above
    let p = SpikeLink.palettes.first { $0.id == chosen } ?? SpikeLink.defaultPalette
    waterfall.setLUT(p.lut)
  }

  /// Apply a saved VFO-colour choice. Legacy "sync" was Orange all along.
  func applyVfo(_ id: String) {
    let chosen = id == "sync" ? "orange" : id
    let v = SpikeLink.vfoColours.first { $0.id == chosen } ?? SpikeLink.vfoColours[0]
    needle = Color(hex: v.hex) ?? .orange
  }

  /// Push the DSP auto-contrast (0–20) to the active backend. Re-asserted on connect/reconnect
  /// because each client seeds its own default (5) at start — see ContentView.applyTone.
  func setAutoContrast(_ v: Double) { client?.setAutoContrast(v) }
  func setManualRange(_ on: Bool, floor: Double, ceil: Double) {
    client?.setManualRange(on, floor: floor, ceil: ceil)
  }

  // ── Squelch ─────────────────────────────────────────────────────────────────
  // The GATE is SERVER-SIDE (client.setSquelch → radiod's audio gate) — proven to mute correctly, same
  // as the phone/web. The bar+needle is just how you SET it visually: the blank bar is driven off Jr's
  // live signal reading, the red needle off the squelch value. `sql` (0..1) is the needle position; the
  // indicator's CLOSED state is derived (level < needle), like the phone.
  @Published var sql = -1.0
  private var squelchRestoreSeen = 0
  /// The signal on the SAME 0..1 scale as the needle (signalDb / 50) — so the squelch bar and needle
  /// line up (the meter's own `level` is a compressed fill pinned near full, useless for this).
  @Published var sqlSignal = 0.0

  /// Which scale `signalDb` speaks on the CURRENT backend, as (span, offset) such that
  /// `bar = (signalDb − offset) / span`. The needle's dB value is the exact inverse — one place, so
  /// the bar and the needle can never disagree about what a position means:
  ///  - UberSDR/VibeServer: SNR in dB, 0…50.
  ///  - Kiwi: S-meter dBm off the SND header, −130…−40 (the phone's mapping).
  ///  - OWRX: 10·log10(power) off its smeter message, −110…−10 (again as the phone).
  private var sqlScale: (span: Double, offset: Double) {
    if client is KiwiClient { return (90, -130) }
    if client is OwrxClient { return (100, -110) }
    // ★★★ A VIBESERVER GATE SPEAKS dBFS, NOT SNR. Its squelch keys off the tuned-channel power
    //     (pre-AGC, from the FFT) and takes `db` (plus `on` since 2026-10-14 — a threshold below -100
    //     is real now; see UberClient.savedSquelchOn); only real UberSDR takes an SNR
    //     figure. Sharing UberSDR's 0…50 SNR scale here meant the needle's dB value was nonsense on
    //     the backend Jr is most used with. Same span/offset the PHONE uses for a VibeServer
    //     (SDRScreen: `(hwSquelch + 130) / 90`), so the wrist and the phone mean the same thing by
    //     the same needle position.
    if (client as? UberClient)?.isVibe == true { return (90, -130) }
    return (50, 0)
  }

  /// `pos`: 0..1 needle position on the signal bar; < 0 = off. Converted to whatever unit this
  /// backend's gate speaks (see sqlScale).
  func setSquelch(_ pos: Double) {
    noteActivity()
    sql = pos < 0 ? -1 : min(1, pos)
    let s = sqlScale
    // ★ The needle sits on the TRIMMED scale; the gate wants the real level (see visualGainDb).
    client?.setSquelch(sql < 0 ? -999 : sql * s.span + s.offset - (sqlAbsolute ? visualGainDb : 0))
  }
  /// True when the needle's scale is an absolute level (dBm/dBFS) the trim applies to; SNR is not.
  private var sqlAbsolute: Bool { sqlScale.offset != 0 }

  /// `signalDb` on the needle's own 0..1 scale, whichever backend we're on.
  func sqlNorm(_ db: Double) -> Double {
    let s = sqlScale
    return min(1, max(0, (db + (sqlAbsolute ? visualGainDb : 0) - s.offset) / s.span))
  }

  /// Keep the signal bar live while the squelch SHEET covers the waterfall (its 20fps render driver
  /// pauses when hidden, freezing `level`). The editor ticks this ~15fps so the bar bounces.
  func pollSignal() {
    client?.drainSpectrum(now: ProcessInfo.processInfo.systemUptime)
    if let l = client?.signalLevel, abs(level - l) > 0.003 { level = l }
    if let c = client {
      let sn = sqlNorm(needleDb(c))
      if abs(sqlSignal - sn) > 0.004 { sqlSignal = sn }
    }
  }
  /// The signal in the unit the CURRENT backend's gate speaks — a VibeServer's dBFS from its `sig`
  /// message, everyone else's SNR (see UberClient.sqlNeedleDb). Both callers above go through here.
  private func needleDb(_ c: any SDRClient) -> Double {
    if let u = c as? UberClient { return u.sqlNeedleDb }
    return c.signalDb
  }
}

/// A selectable waterfall palette: an id, a display name, and the gradient stops (used both to build
/// the 256-entry LUT and to draw the little preview stripes on the Display button).
struct WFPalette: Identifiable {
  let id: String
  let name: String
  let stops: [(Double, Double, Double)]
  var lut: [UInt8] { SpikeLink.buildLUT(stops) }

  /// Build from "#rrggbb" stops copied straight from the phone's `src/assets/colormaps.ts`, so the
  /// watch palettes are the SAME as the phone's (and "Sync" can map by name later).
  init(id: String, name: String, hex: [String]) {
    self.id = id; self.name = name
    self.stops = hex.map { h in
      var s = h; if s.hasPrefix("#") { s.removeFirst() }
      let v = UInt32(s, radix: 16) ?? 0
      return (Double((v >> 16) & 0xff), Double((v >> 8) & 0xff), Double(v & 0xff))
    }
  }

  /// A handful of representative swatches sampled across the gradient, for the button/preview stripes.
  var swatches: [Color] {
    guard stops.count > 1 else { return stops.map { Color(red: $0.0/255, green: $0.1/255, blue: $0.2/255) } }
    let n = 6
    return (0..<n).map { k -> Color in
      let p = Double(k) / Double(n - 1) * Double(stops.count - 1)
      let s = min(Int(p), stops.count - 2); let f = p - Double(s)
      let a = stops[s], b = stops[s + 1]
      return Color(red: (a.0 + (b.0 - a.0) * f)/255,
                   green: (a.1 + (b.1 - a.1) * f)/255,
                   blue: (a.2 + (b.2 - a.2) * f)/255)
    }
  }

  // ★ The palette TABLE lives in WFPalettes.generated.swift, resampled from the phone's own
  // colormaps.ts by tools/gen-watch-palettes.mjs — including `jet`, the default and the fallback
  // every lookup lands on (SpikeLink.defaultPaletteId; Sonar Green until 12-02). It used to be eight
  // hand-copied gradients against the phone's twenty-six,
  // so a colour chosen on the phone was usually UNREACHABLE on the wrist — which is where the "Sync"
  // option came from. Sync never worked (it resolved to Sonar Green with a TODO beside it); offering
  // the same list is the honest fix.
}

/// A selectable VFO (tuned-carrier line) colour.
struct VfoColour: Identifiable {
  let id: String
  let name: String
  let hex: String
  var color: Color { Color(hex: hex) ?? .orange }
}

/// "#rrggbb" → Color. Shared by the adapter and the ported views (the companion carried this
/// on WatchLink; here it lives with the adapter).
extension Color {
  init?(hex: String) {
    var s = hex.trimmingCharacters(in: .whitespaces)
    if s.hasPrefix("#") { s.removeFirst() }
    guard s.count == 6, let v = UInt32(s, radix: 16) else { return nil }
    self.init(
      red:   Double((v >> 16) & 0xff) / 255,
      green: Double((v >>  8) & 0xff) / 255,
      blue:  Double( v        & 0xff) / 255
    )
  }
}
