import Foundation
import Accelerate
import AVFoundation
import CoreLocation
import MediaPlayer
import UIKit
import AppIntents
import Network
import UserNotifications

/// ★★ V12 HELD SESSION — the "VibeSDR paused" note's delegate (set in AppDelegate at launch, so a tap that LAUNCHES us is
/// delivered too). In the foreground the note is never shown (the listener is here); a tap is remembered for JS
/// (takeHoldNoticeLink) and used only when it launched the app cold — a suspended app simply comes back where it was.
final class VibeHoldNotice: NSObject, UNUserNotificationCenterDelegate {
  static let shared = VibeHoldNotice()
  static let id = "vibesdr.session-hold"
  /// Main thread. The vibesdr:// link of the server the tapped note was about.
  static var pendingLink: String?

  func userNotificationCenter(_ center: UNUserNotificationCenter, willPresent notification: UNNotification,
                              withCompletionHandler done: @escaping (UNNotificationPresentationOptions) -> Void) {
    done([])
  }

  func userNotificationCenter(_ center: UNUserNotificationCenter, didReceive response: UNNotificationResponse,
                              withCompletionHandler done: @escaping () -> Void) {
    if response.notification.request.identifier == VibeHoldNotice.id,
       let link = response.notification.request.content.userInfo["link"] as? String {
      DispatchQueue.main.async { VibeHoldNotice.pendingLink = link }
    }
    done()
  }
}

// Classic RCT bridge module — accessible via NativeModules.VibePowerModule.
// Owns the audio WebSocket natively so audio survives JS suspension (background).
//
// Packet layout (version=2, always 21-byte header):
//   [0:8]   uint64 LE  timestamp
//   [8:12]  uint32 LE  sample rate
//   [12]    uint8      channels
//   [13:17] float32 LE baseband power
//   [17:21] float32 LE noise density
//   [21:]   Opus payload

@objc(VibePowerModule)
class VibePowerModule: RCTEventEmitter, CLLocationManagerDelegate {

  // MARK: - CLLocationManagerDelegate (one-shot location for the picker)

  func locationManagerDidChangeAuthorization(_ manager: CLLocationManager) {
    guard locResolve != nil else { return }
    switch manager.authorizationStatus {
    case .authorizedWhenInUse, .authorizedAlways:
      manager.requestLocation()
    case .denied, .restricted:
      locResolve?(nil)
      locResolve = nil
    default: break  // .notDetermined — prompt still showing
    }
  }

  func locationManager(_ manager: CLLocationManager, didUpdateLocations locations: [CLLocation]) {
    guard let loc = locations.last else { return }
    locResolve?(["lat": loc.coordinate.latitude, "lon": loc.coordinate.longitude])
    locResolve = nil
  }

  func locationManager(_ manager: CLLocationManager, didFailWithError error: Error) {
    locResolve?(nil)
    locResolve = nil
  }

  // MARK: - RCTEventEmitter

  override func supportedEvents() -> [String]! {
    return ["VibeTuned", "VibeMuted", "VibeWsText", "VibeSkip", "VibeCarConnected", "VibeCarTune",
            "VibeDataSaverDisconnect", "VibeDataSaverResume", "VibeSignal",
            "VibeVoiceQuery", "VibeVoiceTune", "VibeMdnsFound", "VibeMdnsLost",
            "VibeNetworkPathChanged", "VibeVolume",
            // Hardware keyboard (see VibeKeyWindow in AppDelegate.swift). Key DOWN and UP
            // are separate events on purpose: the arrows reuse the tuner keys' press/hold
            // semantics, and a sweep needs to know when the key was released.
            "VibeKeyDown", "VibeKeyUp", "VibeScroll",
            // ★ Game controllers (VibeGamepad.swift): the whole pad on every change; src/utils/padActions.ts maps it
            //   onto the keyboard's own keys.
            "VibePad",
            // ★ The local audio pump's byte tally. The link meter has to include AUDIO or it is
            //   worse than useless — it once read 12 KB/s while the link carried 198, and hid the
            //   real problem for months. Now the socket is native, only native can count it.
            "VibeLocalAudioBytes",
            // ★★★ THE AUDIO PATH'S OWN VOICE. The diagnostics report could describe the LOCAL
            //     player's socket and had NOTHING to say about this one — so a report from the
            //     UberSDR path printed "the socket was never opened" as a DEFAULT, with no
            //     instrumentation behind it, and we read a guess as a finding (issue #20).
            //     Native is the only layer that knows whether the engine started, whether the
            //     socket reached .ready, and whether a packet was refused after arriving.
            "VibeAudioPath",
            // ★★★ THE WATCHDOG ASKING FOR HELP. Native can reopen a socket; it cannot re-register a
            //     session, because that is an HTTP POST the JS client owns. Without this event the
            //     one recovery that works was unreachable from the only layer that knew it was
            //     needed.
            "VibeAudioStuck",
            // ★ What the local-audio socket is DOING. It reported bytes once flowing and nothing
            //   at all before that, so a socket that never connected was indistinguishable from
            //   one that was never started — and the server cannot see either. A whole night of
            //   diagnosis was built on that silence (2026-08-16).
            "VibeLocalAudioState",
            // ★★ V12 TWO SERVERS: the server's TEXT on the local audio socket (STILL LISTENING?, its endings). With its
            //   screen gone, the background server's audio socket is the only thing it can say anything on
            //   (src/services/dualServer.ts watchNativeText).
            "VibeLocalAudioText",
            // ★★★ b101 CLIENT NR: are the server's per-frame NR values arriving (and Adaptive's level on this phone)?
            //     src/services/clientNrMode.ts moves this listener's NR to the server when they are not.
            "VibeClientNrState", "VibeFmdxNrState", "VibeAudioBands", "VibeAudioSide"]
  }

  override static func requiresMainQueueSetup() -> Bool { return false }

  /// The live instance, so the key window (which is not part of the bridge) can emit.
  /// Weak: the bridge owns the module's lifetime and may recreate it on reload.
  static weak var shared: VibePowerModule?

  /* ★★★ IS ANY *REAL* AUDIO RUNNING? Asked by the silent keep-alive before it hands the audio
   *   session back — see vibeStopSilentAudio. Releasing the session while a receiver is playing
   *   would cut the listener off mid-station, and holding it when nothing is playing is what
   *   parked VibeSDR in CarPlay's Now Playing over somebody's music.
   * ★ All four paths, because "playing" is true of any of them: the UberSDR engine, the external
   *   PCM path (OWRX/Kiwi), FM-DX, and the engine itself still running. */
  var audioIsLive: Bool {
    isRunning || externalAudio || fmdxAudio || (audioEngine?.isRunning ?? false)
  }

  /// Called from VibeKeyWindow with the key's DOM name; src/utils/hardwareKeys.ts maps it (one scheme, 2026-10-18).
  /// No-ops harmlessly before JS has subscribed.
  /// ★ `plain` is true only for a physical arrow key pressed alone — the Full Keyboard Access detector's evidence.
  /// ★ `typing` is true while a text field has the cursor (only Enter and Escape are then reported).
  /// ★★ 12-11 `shift`: Shift held — Shift + , . is the FINE step (src/utils/keyActions.ts toHwKey, SDRScreen kbFineRef).
  static func emitKey(_ name: String, _ key: String, _ plain: Bool = false, _ typing: Bool = false, _ shift: Bool = false) {
    shared?.sendEvent(withName: name, body: ["key": key, "plain": plain, "typing": typing, "shift": shift])
  }

  /// A game controller's state (VibeGamepad) — no-ops harmlessly before JS has subscribed.
  static func emitPad(_ body: [String: Any]) {
    shared?.sendEvent(withName: "VibePad", body: body)
  }

  /// ★ BACK ON A GAME CONTROLLER WHILE A FIELD HAS THE CURSOR leaves the field — one layer, exactly what Escape does on
  ///   the keyboard (VibeKeyWindow.pressesBegan). Called by src/utils/hardwareKeys.ts; a pad has no key window press.
  @objc func leaveTextField() {
    DispatchQueue.main.async { _ = VibeKeyWindow.focusedTextInputInApp()?.resignFirstResponder() }
  }

  /// Pointer scroll deltas (mouse wheel / trackpad), in points.
  static func emitScroll(_ dx: Double, _ dy: Double, _ x: Double, _ y: Double) {
    shared?.sendEvent(withName: "VibeScroll", body: ["dx": dx, "dy": dy, "x": x, "y": y])
  }

  override init() {
    super.init()
    VibePowerModule.shared = self
    /* ★ 12-17 native-everything: the spectrum engine reads the playout delay ITSELF (av_playout_hook.h) at the same 250 ms
     *  the waterfall's JS poll used — no JS timer, no blocking bridge call. Through the weak `shared`, so a reloaded
     *  module is never called after it is gone (nil → −1, "nothing playing", the same as before audio starts). */
    vibe_spectrum_set_playout_provider({ _ in
      VibePowerModule.shared?.audioPlayoutMs().doubleValue ?? -1
    }, nil)
    // ★ Game controllers: from here on a connected pad reports (nothing at all runs without one).
    DispatchQueue.main.async { VibeGamepad.shared.start() }
    startVoiceObserver()
    VibeCrashLog.install()      // record uncaught ObjC exceptions — see VibeCrashLog
    VibeCrashLog.announce()     // ...and SAY what the last one was, or recording it achieves nothing
    /* ★★ V12 RECORD BUFFER → TRANSCRIBE's AUTO (Stuart: "this buffer could help our transcription detection too"): when
     *    AUTO arms, it asks for the buffer's most recent audio so its first 10 s window does not wait for fresh speech.
     *    ★ Binaural on is fine too (Stuart, 2026-10-18: "fix the auto detection using the buffer when binural is on"): the
     *      ring then holds the binaural pair, and VibeTranscribeTap.requestPrime takes ONE ear, never a mix of the two.
     *      Not when the buffer is off — then there is nothing. */
    VibeTranscribeTap.shared.primeSource = { [weak self] seconds, done in
      guard let self else { return }
      self.audioQ.async {
        guard self.recRing.isOn else { done([], 48_000); return }
        var keep: [RecordBufferRing.Chunk] = []
        var frames = 0
        let want = Int(seconds * self.recRing.rate)
        for c in self.recRing.snapshot().reversed() { keep.append(c); frames += c.frames; if frames >= want { break } }
        done(keep.reversed(), self.recRing.rate)
      }
    }
  }

  // MARK: - State

  // mDNS/Bonjour RTL-TCP discovery
  private var mdnsBrowsers:  [NWBrowser] = []
  private var mdnsResolvers: [NWConnection] = []
  private let mdnsQueue      = DispatchQueue(label: "com.vibesdr.mdns", qos: .utility)

  private let audioQ       = DispatchQueue(label: "com.vibesdr.audio", qos: .userInteractive)
  private var opusDecoder:       OpaquePointer?
  private var decoderSampleRate: Int32 = 0
  private var decoderChannels:   Int32 = 0
  private var audioEngine:       AVAudioEngine?
  private var playerNode:        AVAudioPlayerNode?
  private var audioFormat:       AVAudioFormat?

  // FIXED-FORMAT ENGINE (half-speed FM bug 2026-06-12): the server flips
  // sample rate per mode (linear 12k, FM 24k). The old design rebuilt the
  // engine on main.async while the Opus decoder swapped synchronously on
  // audioQ — packets decoded at the new rate were scheduled into buffers of
  // the old format during the window = half-speed stretched audio. Now the
  // engine runs at 48 kHz stereo FOREVER and an AVAudioConverter (audioQ-only,
  // rebuilt when the packet format changes) resamples each packet. No engine
  // rebuilds, no race.
  private let ENGINE_RATE: Double = 48_000
  private let ENGINE_CH:   AVAudioChannelCount = 2
  private var converter:      AVAudioConverter?
  private var converterInFmt: AVAudioFormat?

  // Recorder — taps the uniform post-converter 48 kHz feed, so mode/rate
  // flips mid-recording are invisible to the file (same reason the skin
  // recorder behaved: Web Audio resampled upstream). AVAudioFile encodes
  // AAC .m4a in hardware. recFile is audioQ-only; recArmed is read on the
  // WS callback thread (same benign cross-thread pattern as isMuted).
  // ★ V12: recFile is now owned by recWriteQ, NOT audioQ — every write (the record buffer's prefix, then the live
  //   buffers) is handed to that serial queue in order, so starting a recording with up to 60 s already in the
  //   buffer never makes the audio thread wait on an encode (thread rule: Network > Audio > Spectrum > Decoders).
  private var recFile:  AVAudioFile?
  private var recPath:  String = ""
  private var recArmed  = false
  private let recWriteQ = DispatchQueue(label: "com.vibesdr.recwrite", qos: .userInitiated)
  /// ★★ V12 RECORD BUFFER (RecordBufferRing.swift; the setting and the retune rule: src/services/recordBuffer.ts).
  ///   audioQ-only. Capacity 0 (Off, the default) holds nothing and costs one Bool read per buffer.
  private let recRing = RecordBufferRing(rate: 48_000)

  // Client noise DSP — VibeSDR's own NR and NOISE BLANKER (vibedsp/voice_clean through VibeVoiceClean.h, the same C++
  // the Android app and VibeServer run; docs/v12/CLEAN-NR.md), applied to the MONO packet-rate feed before stereo
  // duplication + 48k conversion. In place, same count out, fixed latency. All state audioQ-only; the engines are
  // created on first use and reconfigured whenever the stream sample rate flips.
  private var nrModeStr     = "off"   // "off" | anything else = NR on (older JS sent "nr" / "nr2")
  private var nbOn          = false
  private var dspRate: Int32 = 0
  private var nrH: UnsafeMutableRawPointer?
  private var nbH: UnsafeMutableRawPointer?
  /// The client NR's one setting (on): strength 1.0 = the server slider's 80 % (~8.5 dB) — Android's VibeVoiceClean too.
  private let clientNrStrength: Float = 1.0
  private var nrMusic = false   // ★★ the NR's MODE + BAND hint (setNrContext)

  private var wsTask:       URLSessionWebSocketTask?
  private var wsSession:    URLSession?
  // ── Native audio WebSocket transport ────────────────────────────────────
  // iOS 27 beta regressed Foundation's URLSessionWebSocketTask for this stream:
  // the task reports `.running` but stops delivering frames (server keeps
  // streaming at the right bitrate — confirmed) → audio dies, media card sticks
  // paused. Only UberSDR hit it (the one path on URLSession; Kiwi/OWRX use the RN
  // socket). Fix = run the native audio WS on Network.framework (NWConnection +
  // NWProtocolWebSocket), a lower-level Apple transport that doesn't share the
  // regression, while staying off the JS thread so background audio survives.
  // Toggle kept so the proven iOS-26 URLSession path can be restored in one line
  // until NWConnection is device-confirmed on both 26 and 27.
  private static let useNWConnectionAudioWs = true
  private var wsConn:  NWConnection?
  private var wsReady = false
  private var wsGen   = 0   // generation — ignore callbacks from a superseded socket
  private let wsQueue = DispatchQueue(label: "com.vibesdr.ws", qos: .userInteractive)
  /* ★★★ EVERY REOPEN OF THIS SOCKET IS A NEW UberSDR SESSION, AND IT STARTS ON THE MODE DEFAULTS.
   *  UberSDR reads a session's opening state from the URL query and keeps the rest in the session
   *  object behind the socket (websocket.go: `frequency` ~535, `mode` ~552, `bandwidthLow`/`High`
   *  ~650-672 applied ~779, `min_snr`/`min_power` ~683-700, `min_margin` ~463). Everything else a
   *  listener sets — squelch, the SNR gate, server NR, AGC, mute — arrives as a live message and
   *  lives only for the life of THAT socket.
   *  ★★ And this socket is reopened often, none of it visible to the user: the opus sample-rate
   *     flip cycle below (any AM↔USB style mode change), the watchdog/revive path, an engine
   *     restart, and every network drop. 4530cb06 put frequency+mode back on the URL; the rest was
   *     still being dropped silently while the UI kept showing the listener's own setting — a
   *     custom filter quietly reverting to the mode default is the loudest of them.
   *  ★ So: remember what we last SENT (captured in sendWsText, the one place every audio-socket
   *    command passes through), put on the reopen URL what the server accepts there, and replay the
   *    remainder once the socket has PROVED itself — which is the first audio packet, not `.ready`.
   *    NOT tested against a live receiver yet (2026-09-22). */
  private var wsNeedsTuneAssert = false
  /// Last audio-socket command of each `type`, verbatim, to be replayed on the next socket.
  /// Keyed by type so a listener who moved a slider five times replays once.
  private var wsSessionCmds: [String: String] = [:]
  /// Last bandwidth we asked for, lifted out of its `tune` message — the URL carries it (see
  /// audioWsURL) because the server applies the filter as part of the channel create, so sending
  /// it afterwards is an audible moment of the mode default.
  private var wsSessionBw: (low: Int, high: Int)?
  /// Last `min_snr` from a `set_audio_gate`, for the same reason: it is a URL parameter too.
  private var wsSessionMinSnr: Double?
  /// sendWsText runs on whichever thread called in (JS, main); the replay runs on the receive
  /// queue. Small and uncontended — a lock is cheaper than another queue hop per command.
  private let wsSessionLock = NSLock()
  // SERVER BUG WORKAROUND (FM half-speed, root-caused 2026-06-12): ubersdr
  // creates its opus encoder ONCE per WS at the then-current sample rate;
  // a mode change flips radiod to a new rate but keeps the old encoder, so
  // the audio is time-stretched INSIDE the opus stream (tape-with-dying-
  // batteries FM). Cycling the WS makes the server build a fresh encoder.
  private var wsBaseSr: Int32 = 0
  private var srFlipCount = 0
  private var lastSrCycleAt = Date(timeIntervalSince1970: 0)
  private var isRunning     = false
  private var isMuted       = false
  // Client-side auto notch for NETWORK backends (UberSDR/OWRX/Kiwi). Local/RTL-TCP
  // are notched in the shim, so this stays off for them (the JS toggle routes
  // local → LocalHw.setNotch, network → here). One filter per output channel.
  private var notchOn       = false
  private var notch: [AutoNotch] = []
  /* ★★ V12 BINAURAL TUNING — the audio leans toward the ear on the side the signal lies (vibedsp/binaural.h).
   *  ★ WHY HERE, IN scheduleOut: it is the ONE place every backend's audio passes — UberSDR's Opus, OWRX/Kiwi
   *    and local hardware through the external-PCM path, FM-DX's MP3 — already 48 kHz stereo planar, mono
   *    duplicated. One hook, every server (deliver(), which every backend's buffer passes through).
   *  ★★ RECORDINGS INCLUDE IT (Stuart, 2026-10-18: "to properly represent what was heard by the user at the time"):
   *     deliver() runs it BEFORE the recorder and the record buffer, and runs it even while paused when either of
   *     those is listening — so a recording never silently loses it, and it never runs twice on one buffer. The
   *     TRANSCRIBER still taps BEFORE it: speech recognition wants the plain (mono) audio.
   *  ★ The DSP is the shared C++ (the same object Android's AudioTrack writers call), not Swift: one
   *    implementation, one test (vibeserver/test-binaural.cpp). Its setters only store atomics, so the RN
   *    methods below call them straight from the bridge thread; only process runs on audioQ. */
  private let binauralH: UnsafeMutableRawPointer? = {
    let h = vibe_binaural_create()
    // ★★★ 12-17 native-everything: the spectrum engine's binaural tracker (binaural_live / CBinauralSink) drives THIS object
    //     per frame — no JS per frame. One registration; the setters below stay for the JS's own (user-action) calls.
    vibe_binaural_register_tracker_handle(h)
    return h
  }()
  // Client-side audio squelch gate (network backends, e.g. Kiwi). JS drives it
  // from the S-meter dBm vs the threshold; when closed we output silence (engine
  // keeps running — distinct from pause/isMuted). Defaults open.
  private var squelchOpen   = true
  // External-audio pause behaviour (matches Android): "release" (OWRX/Kiwi —
  // pause drops the card), "resume" (local/RTL-TCP — pause mutes in place, keeps
  // the card, play resumes; no server to disconnect).
  private var externalPauseMode = "release"
  // Pause disconnects the SDR (the server drops it almost instantly on suspend
  // anyway) and Play reconnects; these track the two non-playing media-card
  // states: cleanly disconnected vs a reconnect that failed (server full /
  // rate-limited) and needs the user to open the app.
  private var dataSaverDisconnected = false
  private var reconnectFailed = false
  /// The current mute was imposed by an AVAudioSession interruption, not chosen by the listener —
  /// so an interruption that ENDS with .shouldResume may lift it. Main thread; cleared by setMuted.
  private var interruptMuted = false

  // MARK: - A page we opened plays its own audio (the Signal Identification Wiki, 2026-10-09)
  //
  // ★★ Stuart: "when a user interacts with a media element in the sigid wiki itself … temporarily mute the SDR audio so
  //    the user doesnt end up with 2 audio sources mixed in together, then when the media element has finished playing
  //    we fade our audio back in". The wiki opens in SFSafariViewController (src/utils/openWebPage.ts) — Safari's own
  //    process, so we cannot see the page, but its media takes the audio session and iOS INTERRUPTS us. While such a
  //    page is open an interruption is not a pause: nothing is disconnected (a shared receiver keeps our place), we go
  //    quiet, and when it ends — or the page closes, whichever comes first — the engine restarts and FADES back in.
  // ★ Out is a cut, not a fade: iOS has already stopped our engine when the interruption arrives.
  private var pageOpen = false
  private var pageDucked = false
  private var pageFade: Timer?

  @objc func setPageOpen(_ open: Bool) {
    onMain {
      self.pageOpen = open
      if !open && self.pageDucked { self.pageUnduck() }
    }
  }

  /// The page's audio has finished (interruption ended) or the page closed: restart and fade in over ~0.8 s.
  private func pageUnduck() {
    pageDucked = false
    pageFade?.invalidate(); pageFade = nil
    do { try AVAudioSession.sharedInstance().setActive(true) } catch {
      // ★ Safari may still hold the session for a moment after its clip; try once more shortly.
      DispatchQueue.main.asyncAfter(deadline: .now() + 0.6) { try? AVAudioSession.sharedInstance().setActive(true) }
    }
    guard let engine = audioEngine else { return }
    let target = macOutputGain
    engine.mainMixerNode.outputVolume = 0
    playerNode?.stop()                 // ★ drop what queued while silent — the radio is LIVE, not a recording
    if !engine.isRunning { try? engine.start() }
    playerNode?.play()
    var step = 0
    pageFade = Timer.scheduledTimer(withTimeInterval: 0.04, repeats: true) { [weak self] t in
      guard let self else { t.invalidate(); return }
      step += 1
      let f = min(1, Float(step) / 20)
      self.audioEngine?.mainMixerNode.outputVolume = target * f * f   // ★ squared: a fade the ear hears as even
      if f >= 1 { t.invalidate(); self.pageFade = nil }
    }
  }
  private var lastSignalEmit: TimeInterval = 0   // throttle the SNR (VibeSignal) event
  private var currentFreq:  Int    = 14_074_000
  private var currentMode:  String = "usb"
  private var currentBase:  String = ""
  private var currentStep:  Int    = 1_000
  private var currentUuid:  String = ""
  /// ★★★ THE OWNER'S ADMIN CREDENTIAL, FOR THIS SOCKET TOO. The audio WS is opened HERE, not by
  /// the JS client, and it carried only the bypass PIN — so on a busy receiver it was refused
  /// ("audio WS refused — server busy … no credential") while the spectrum socket, which does carry
  /// one, evicted the occupant and took the slot. The owner ended up holding their own radio in
  /// silence (Stuart, 2026-08-15, after a whole evening of client-side workarounds).
  /// ★★ THE BROWSER AND JR BOTH PUT IT ON BOTH SOCKETS; the phone could not, because this engine's
  ///    entire interface was (baseUrl, frequency, mode, uuid, password). That asymmetry — not the
  ///    server, and not the takeover logic — is what made the phone the only client that could not
  ///    take a receiver back.
  /// ★ Arrives ready to append: "&vs_admin_ticket=…" or "&vs_admin_nonce=…&vs_admin_auth=…".
  private var adminSuffix = ""
  // Bypass password (rate-limit/ban bypass) — appended to the audio WS URL
  private var bypassPassword: String = ""
  private var packetCount   = 0
  private let FRAME_SIZE: Int32 = 5760
  private var instanceName: String = ""

  // Zombie-socket watchdog. Packets flow ~50/s, so staleness is a reliable
  // death signal. After background suspension (e.g. user switches to another
  // app and iOS freezes us once audio is interrupted), the server reaps the
  // session but our socket never errors — receiveLoop waits forever and audio
  // + spectrum stay dead until app relaunch (bug 2026-06-11).
  private var lastPacketAt  = Date()
  private var healthTimer: Timer?

  /* ★★★ SELF-HEAL — IS WHAT ARRIVES ACTUALLY BEING PLAYED? (Stuart, 2026-09-28)
   *  The watchdog above reopens the socket when PACKETS STOP. Nothing caught packets ARRIVING and
   *  nothing PLAYING — and this engine has at least two ways into that state that no check here
   *  could see: a player node that stops consuming while `isPlaying` still says true (then no
   *  completion fires, `queuedSeconds` stays above `liveEdgeCap`, and scheduleOut DROPS EVERY
   *  BUFFER from then on — a latch), and an engine that failed to restart after a config change
   *  (`startEngine` returns early and leaves `playerNode` nil, so scheduleOut returns on its first
   *  line for ever). Either way: waterfall fine, server sending, silence, and no refresh button.
   *  ★★ Two counters, compared by the shared rules in AudioSelfHeal.swift (the SAME file Jr
   *     compiles): packets off the native socket, and frames of REAL audio the player consumed
   *     (scheduleOut's completions — never the flushes, see healGen). Receiving and nothing played
   *     for 3 s → rebuild the engine, player, converter and decoder; still silent → reopen the
   *     socket; round again, slower. "Nothing arriving" stays reviveIfDead's job.
   *  ★ Not judged while muted/paused (an interruption mutes), disconnected for data saver, on the
   *    external (OWRX/Kiwi/local, JS-owned socket) or FM-DX paths. Every repair goes to NSLog, the
   *    diagnostics path log (notePath) AND the crumbs file, so a recurrence leaves evidence. */
  private let heal = AudioSelfHeal()
  private var healTimer: Timer?
  private let healLock = NSLock()
  /// Packets off the native audio socket. Written on the socket's queue, read on main — healLock.
  private var healRx: Int64 = 0
  /// Frames of real audio the player consumed. Written on audioQ, read on main — healLock.
  private var healPlayed: Int64 = 0
  /// Bumped by every flush and rebuild BEFORE the stop: `player.stop()` fires the completions of the
  /// buffers it DISCARDS, and counting those as "played" would hide exactly the stall this watches.
  /// healLock — the rebuild bumps it on main, before the stop, so no discarded completion can slip
  /// in ahead of the bump.
  private var healGen: Int64 = 0
  private func currentHealGen() -> Int64 { healLock.lock(); defer { healLock.unlock() }; return healGen }
  private func bumpHealGen() { healLock.lock(); healGen &+= 1; healLock.unlock() }

  // Playback live-edge control (laggy-tuning bug 2026-06-11): scheduleBuffer
  // with no accounting let the queue grow after any delivery burst, so
  // playback ran seconds behind live FOREVER — tuning sounded delayed because
  // you kept hearing the backlog. queuedSeconds is mutated on audioQ only.
  private var queuedSeconds: Double = 0 { didSet { avPublish() } }
  /* ★★ V12 2026-10-30 THE WATERFALL WAITS FOR THE SOUND (src/assets/wfAvSync.ts): JS asks, a few times a second, how far
   *  behind its arrival the audio is being HEARD — what is queued on the player, what the pre-roll is still gathering, and
   *  what the output adds after the player (AVAudioSession's outputLatency + one IO buffer: a Bluetooth headset is ~150 ms
   *  of it). queuedSeconds and preRoll live on audioQ; they are copied here under a lock as they change, so the JS thread
   *  never touches audioQ state and never waits on it. See audioPlayoutMs. */
  private let avLock = NSLock()
  private var avQueuedPub: Double = 0
  private var avPreRollPub: Double = 0
  private var avTargetPub: Double = 0.15
  private func avPublish() {
    avLock.lock(); avQueuedPub = queuedSeconds; avPreRollPub = preRoll; avTargetPub = jitterTarget; avLock.unlock()
  }
  /** ★ The cushion that absorbs a source gap — see scheduleOut. An RTL gain change costs ~40 ms of
   *  broken audio at the hardware, so this has to be several times that to be worth having, and
   *  small enough that the dial still feels immediate. */
  /* ★★★ 12-14 THE WEB'S JITTER BUFFER, PORTED (web/client/src/audio.ts JITTER_*): Stuart — "that Jitter buffer has been
   *  fantastic for connecting to Kiko in brazil". The app had a FIXED 220 ms cushion, armed at start and on a retune only,
   *  so one hiccup spent it for good and every later one was a ~20 ms hole (his crackles, measured). Now the web's rules:
   *  start at 150 ms; a real underrun (not a retune's flush) re-arms AND grows the target 60 ms, up to 400 ms; 45 s of
   *  clean PLAYED audio gives one step back. The cap scales with the target (×2.5, as the web's trim), never below
   *  liveEdgeCap. audioQ-only; published under avLock for audioPlayoutMs. */
  /* ★★★ 12-22 SPATIAL SOUND: the renderer must never run near dry (19:02: 64 ms ahead → a stutter inside macOS with no
   *  underrun of ours). 270 ms with it on keeps ≥150 ms through a 120 ms late burst; 150 ms off, as before. */
  private var kJitterBase: Double { 0.15 }   // ★ 12-22 the renderer's extra lead is now its 150 ms head-start (VibeSpatialPlayerNode)
  private let kJitterMax: Double = 0.40
  private let kJitterStep: Double = 0.06
  private let kJitterDecay: Double = 45
  private var jitterTarget: Double = 0.15 { didSet { avPublish() } }
  private var jitterCleanFor: Double = 0
  /// The queue ceiling: liveEdgeCap (0.4 s, deeper under DRM) or the web's trim at 2.5× a grown target. audioQ.
  private var capNow: Double { max(liveEdgeCap, jitterTarget * 2.5) }
  /// audioQ: a buffer of `d` seconds actually played — the clean run that earns a step back.
  private func noteCleanPlay(_ d: Double) {
    jitterCleanFor += d
    guard jitterCleanFor >= kJitterDecay else { return }
    jitterCleanFor = 0
    if jitterTarget > kJitterBase {
      jitterTarget = max(kJitterBase, jitterTarget - kJitterStep)
      VibeCrumbs.log("audio jitter target -> \(Int(jitterTarget * 1000)) ms (clean \(Int(kJitterDecay)) s)")
    }
  }
  /* ★★★ THE LIVE-EDGE BOUND, AND WHY IT IS A VARIABLE NOW.
   *  0.4 s is right for a source that TRICKLES: analogue audio arrives continuously, the queue
   *  hovers at the pre-roll depth, and a tight ceiling keeps tuning responsive.
   *  ★★★ IT IS WRONG FOR A SOURCE THAT BURSTS. DRM decodes in 400 ms frames, so OWRX hands us a
   *      whole frame at once. With 220 ms of pre-roll already held, that peaks the queue near
   *      620 ms — above the ceiling — so the tail of essentially EVERY DRM frame was DROPPED.
   *      That is the fault Michael (DL8LDN) reported in issue #22: "using DRM have audio drop
   *      outs. Using OWRX in Browser works ok to the same time and signal." The browser has no
   *      such ceiling; the stream is identical and the difference was entirely on this side —
   *      exactly as the pre-roll's own note says about the gap it was added to cover.
   *  ★★ RAISED ONLY WHILE DRM IS SELECTED, at Stuart's direction: "only engage the larger buffer
   *     if DRM is actively selected". Every other mode keeps 0.4 s and its current latency, so a
   *     fix for a mode almost nobody can test cannot cost the modes everybody uses.
   *  ★ It does NOT add latency by itself: queuedSeconds only grows when the source delivers
   *    faster than real time. It is a safety valve, and this widens it for the one source whose
   *    normal delivery pattern was tripping it. */
  private var liveEdgeCap: Double = 0.4
  private var preRoll: Double = 0 { didSet { avPublish() } }
  private var underruns = 0      // audioQ-only: arrivals that found the player dry (crumbs)
  private var capDrops = 0       // audioQ-only: buffers dropped at liveEdgeCap (crumbs, 1st + every 50th)
  private var preRollBufs: [AVAudioPCMBuffer] = []
  // Now-playing overrides — JS computes a VTS-aware title/artist (station or
  // band name, user's frequency unit, tune step) and pushes them here. A
  // native lock-screen skip clears them until JS catches up (VibeTuned →
  // setNowPlaying round-trip, sub-second; background audio keeps JS alive).
  private var npTitleOverride:  String?
  private var npArtistOverride: String?
  // Composited album art (app icon + server-type logo inset), cached per type
  private var npArtwork: MPMediaItemArtwork?
  private var npArtworkType = ""
  // FM-DX: the resolved station logo (radio-browser favicon), inlaid left of the
  // FM-DX mark on the lock-screen artwork. Downloaded from the URL JS resolves.
  private var stationLogoImg: UIImage?
  private var stationLogoUrl = ""
  // Media skip routing: "step" = native tune±step; "bookmark" = emit
  // VibeSkip and let JS jump bookmarks (it owns the VTS station list)
  private var skipMode = "step"
  /// ★★ JS switches ⏮⏭ OFF on a SHARED DIAL with others listening — the same treatment FM-DX gets
  /// from `fmdxAudio`, for the same reason: a blind skip retunes every listener (Stuart, 2026-09-30).
  /// JS owns the rule (services/blindTuneGate); native only greys the buttons and refuses a stale press.
  /// Deliberately NOT reset by stopEngine: JS may push it before the audio starts.
  private var skipAllowed = true

  // Tune coalescing: the velocity drum can emit 20+ steps/s; one WS tune per
  // step thrashes radiod. Leading send + 80ms trailing timer.
  private var pendingTune: (freq: Int, mode: String)?
  private var lastTuneSentAt = Date(timeIntervalSince1970: 0)
  private var tuneTimer: Timer?

  // MARK: - Exported methods

  /* ★★★ KEEP THE APP ALIVE LONG ENOUGH TO FINISH A CONNECT THE WATCH ASKED FOR.
   *
   *  iOS wakes us for a WatchConnectivity message and then suspends us again within seconds. A
   *  watch-driven connect is not a few seconds' work: resolve the address, probe the auth, mount a
   *  screen, open two sockets, start decoding. From COLD — nothing playing — the app was routinely
   *  suspended part-way, which is why the phone "never woke up": it woke, started, and died.
   *  ★★★ UIBackgroundModes=audio IS NOT ENOUGH ON ITS OWN. AppDelegate makes the session active at
   *     launch so we appear in Now Playing, and an ACTIVE SESSION WITH NO AUDIO PLAYING GRANTS
   *     NOTHING — iOS keeps an audio app alive while it is actually producing audio. Stuart's own
   *     Now Playing widget showed TOOL, not VibeSDR: nothing of ours was playing, so nothing of
   *     ours was running.
   *  ★★ vibeStartSilentAudio() has existed for this the whole time and NOTHING EVER CALLED IT —
   *     written and never read. It plays an inaudible loop at 1% so the system counts us as an
   *     audio app; the real audio replaces it moments later.
   *  ★ Stopped by the caller once the session is up (or has failed), so we never hold the audio
   *    focus longer than the job needs — holding it indefinitely would be a battery cost and would
   *    park us in Now Playing over whatever the user was actually listening to. */
  @objc func keepAliveForConnect(_ on: Bool) {
    /* ★★★ ON MAIN, because this starts an AVAudioEngine and a bridge method does not run there.
     *   `requiresMainQueueSetup` is false, so React Native hands this module its own serial
     *   background queue — the hazard the long note below already describes for the engine
     *   lifecycle, and I walked straight into it. Started off-main the engine simply does not come
     *   up: no exception reaches JS, no audio session is taken, and Now Playing never changes.
     *   Stuart, 2026-08-29: "your background audio keep alive isnt working as ... the now playing
     *   still shows my music not VibeSDR." That is what a silent failure looks like from outside.
     * ★★ AND IT EXPLAINS THE REST OF WHAT HE SAW. With no keep-alive the phone is suspended
     *   mid-connect exactly as before, so the first attempt dies and the second works because the
     *   app is warm by then — "back out to the servers, repeat, and it connects".
     * ★ Inline when already on main, like the engine sequence below, so a caller that is already
     *   there is not deferred behind whatever else is queued. */
    /* ★★★ A REASON, NOT THE RAW START/STOP. The wake in VibeWatchModule now holds this loop too
     *   (it has to — see vibeHoldSilentAudio), and calling vibeStopSilentAudio() here would tear
     *   down a loop the wake is still holding: JS releases at the END of a connect, which is
     *   inside the window the wake exists to protect. vibeHoldSilentAudio does the main-thread
     *   hop itself, so the hop that used to live here is gone with it. */
    vibeHoldSilentAudio("js", on)
  }

  /// Set (or clear) the admin credential carried on the audio socket. Takes effect on the NEXT
  /// connection, so callers set it before starting the engine — or set it and reconnect.
  @objc func setAdminAuth(_ q: String) {
    adminSuffix = q.hasPrefix("&") || q.isEmpty ? q : "&" + q
  }

  /// ★★★ A BRIDGE METHOD DOES NOT RUN ON MAIN — and the engine lifecycle only runs there.
  ///     `requiresMainQueueSetup` is false, so React Native gives this module its own serial
  ///     background queue and every @objc method below arrives on it. When stopEngine() and
  ///     startEngine() learned to hop to main by themselves (build 135, the AVFAudio abort), the
  ///     three START methods stopped being sequences: `stopEngine()` was DEFERRED while the lines
  ///     after it ran immediately, so the deferred stop landed last and undid them —
  ///     `externalAudio = false`, `isRunning = false`, `closeAudioWs()` over a socket that had
  ///     just been opened. The engine ran and played silence, because every feed path checks the
  ///     flags the stop had just cleared. NO SOUND AT ALL, on every server (issue #20).
  /// ★★ So hop ONCE, for the WHOLE sequence, rather than per call. The per-call guards in
  ///    stop/startEngine stay as the net; this is the rule. Inline when already on main, so the
  ///    local audio pump (which hops first) keeps its ordering too.
  private func onMain(_ work: @escaping () -> Void) {
    if Thread.isMainThread { work() } else { DispatchQueue.main.async(execute: work) }
  }

  @objc func startAudioEngine(_ baseUrl: String, frequency: Int, mode: String, uuid: String, password: String) {
    onMain { self.startAudioEngineOnMain(baseUrl, frequency: frequency, mode: mode, uuid: uuid, password: password) }
  }

  private func startAudioEngineOnMain(_ baseUrl: String, frequency: Int, mode: String, uuid: String, password: String) {
    NSLog("[VibePowerModule] startAudioEngine %@ %d %@", baseUrl, frequency, mode)
    notePath("startAudioEngine \(baseUrl) \(frequency) \(mode)")
    stopEngine()
    currentBase  = baseUrl
    currentFreq  = frequency
    currentMode  = mode
    currentUuid  = uuid
    bypassPassword = password
    isRunning    = true
    isMuted      = false
    // Fresh session — clear the disconnected / reconnect-failed card state.
    dataSaverDisconnected = false
    reconnectFailed = false
    lastArtworkKey = ""
    packetCount  = 0
    lastPacketAt = Date()
    startHealthTimer()
    startHealTimer()
    startPathMonitor()
    configureAVSession()
    startEngine()
    // ★ V12 quiet holds across a reconnect (the screen is still in ADS-B / ISM): the session goes again at once.
    if quiet { try? AVAudioSession.sharedInstance().setActive(false, options: .notifyOthersOnDeactivation) }
    openAudioWs(baseUrl: baseUrl, frequency: frequency, mode: mode, uuid: uuid)
    DispatchQueue.main.async {
      self.setupRemoteCommands()
      self.updateNowPlaying()
      // AFTER configureAVSession: the session must be active for outputVolume to be
      // meaningful. Both are idempotent, so a re-start of the engine is harmless.
      self.startVolumeObserver()
      self.installVolumeView()
    }
  }

  @objc func stopAudioEngine() {
    onMain { self.stopAudioEngineOnMain() }
  }

  private func stopAudioEngineOnMain() {
    NSLog("[VibePowerModule] stopAudioEngine")
    notePath("stopAudioEngine")
    stopEngine()
  }

  // ── External PCM path (OWRX/Kiwi: the WS + decode live in JS; the native
  //    engine just plays the PCM JS pushes — foreground-first, no WS here) ──
  private var externalAudio = false
  // FM-DX: a single shared hardware tuner served as native MP3-over-WS. Like
  // externalAudio it owns its OWN reconnect (openFmdxWs/scheduleFmdxReconnect),
  // so the UberSDR watchdog must not touch it; it also disables lock-screen skip
  // (shared tuner — a skip would retune for everyone) and shows its own card.
  private var fmdxAudio = false
  private var externalRate: Double = 12000

  /** ★ Widen (or restore) the live-edge bound for a bursty decoder. seconds <= 0 restores the
   *  default. Called from the OWRX adapter on a mode change — see liveEdgeCap. */
  @objc func setAudioBurstDepth(_ seconds: NSNumber) {
    let v = seconds.doubleValue
    audioQ.async { [weak self] in
      guard let self else { return }
      let want = v > 0 ? max(0.4, min(3.0, v)) : 0.4
      if want != self.liveEdgeCap {
        NSLog("[VibePowerModule] live-edge bound %.2f s -> %.2f s", self.liveEdgeCap, want)
        self.liveEdgeCap = want
      }
    }
  }

  /// ★★★ A SERVER'S AUDIO RATE IS A CLAIM, CHECKED BEFORE IT IS BELIEVED. It arrives as four
  ///     header bytes, so it can be anything up to 2^32-1, and `Int32(max(8000, rate))` TRAPS for
  ///     anything at or above 2^31 — one corrupt frame took the app down mid-listen. Jr refuses
  ///     the same range (UberClient.decodeVibeAudio). Every rate goes through this before ANY use:
  ///     the Opus decoder, AVAudioFormat and the engine start.
  static let audioRateRange: ClosedRange<Double> = 4_000...384_000

  /// ★★ GitHub #52 — THE PARAMETERS FOR A NATIVE SOCKET TO `url`, honouring the user's per-server certificate pin
  ///    (modules/vibe-tls-trust/VibeTlsCore). Plain ws → .tcp. wss to a host:port with NO pin → the stock .tls,
  ///    byte-for-byte what every site here used before. Only a pinned host:port gets a verify block — and that
  ///    block asks the system first (with the host name), then accepts only the exact pinned certificate.
  ///    These sockets carry the audio, so without this a trusted self-signed server would connect its waterfall
  ///    (React Native's socket, pinned in VibeTlsTrust.mm) and stay silent.
  static func socketParams(for url: URL) -> NWParameters {
    guard url.scheme == "wss" else { return .tcp }
    guard let host = url.host else { return .tls }
    let port = url.port ?? 443
    guard VibeTlsCore.shared().pin(forHost: host, port: port) != nil else { return .tls }
    let tls = NWProtocolTLS.Options()
    sec_protocol_options_set_verify_block(tls.securityProtocolOptions, { _, secTrust, complete in
      let trust = sec_trust_copy_ref(secTrust).takeRetainedValue()
      complete(VibeTlsCore.shared().evaluate(trust, host: host, port: port) != .rejected)
    }, DispatchQueue.global(qos: .userInitiated))
    return NWParameters(tls: tls)
  }

  /// A socket URL fit for a log: credential-bearing query values (`vs_*` PIN/admin proofs and
  /// tickets, the session id) replaced with "…". The key stays so the log still says what was sent.
  static func redactURL(_ url: URL) -> String {
    url.absoluteString.replacingOccurrences(of: "((?:vs_[A-Za-z_]+|user_session_id|password|token)=)[^&#\\s]*",
                                            with: "$1…", options: .regularExpression)
  }
  static func audioRateOK(_ r: Double) -> Bool { r.isFinite && audioRateRange.contains(r) }

  @objc func startExternalAudio(_ sampleRate: NSNumber, pauseMode: String) {
    onMain { self.startExternalAudioOnMain(sampleRate, pauseMode: pauseMode) }
  }

  private func startExternalAudioOnMain(_ sampleRate: NSNumber, pauseMode: String) {
    NSLog("[VibePowerModule] startExternalAudio %@ pauseMode=%@", sampleRate, pauseMode)
    stopEngine()
    externalAudio = true
    externalPauseMode = pauseMode.isEmpty ? "release" : pauseMode
    // A nonsense rate (NaN, 0, 2^32) falls back to 48 kHz rather than reaching AVAudioFormat.
    let claimed = sampleRate.doubleValue
    externalRate  = VibePowerModule.audioRateOK(claimed) ? max(8000, claimed) : 48_000
    isRunning     = true
    isMuted       = false
    dataSaverDisconnected = false
    reconnectFailed = false
    packetCount   = 0
    lastPacketAt  = Date()
    configureAVSession()
    startEngine()
    DispatchQueue.main.async {
      self.setupRemoteCommands()
      self.updateNowPlaying()
      // System volume is the SYSTEM's — it applies to OWRX/Kiwi audio exactly as it
      // does to UberSDR's, so the wrist must be able to see and turn it here too.
      self.startVolumeObserver()
      self.installVolumeView()
    }
  }

  /// base64 of little-endian Int16 mono PCM at `sampleRate` → resample → play.
  /// Per-frame rate so type-2 (12 kHz) and type-4 HD/WFM (48 kHz) both work.
  /// ★ The base64 hop exists ONLY because JS cannot hand raw bytes across the bridge. Anything
  ///   already native should call feedExternalPcm directly — see the local audio pump below.
  @objc func pushExternalPcm(_ base64: String, sampleRate: NSNumber, channels: NSNumber) {
    guard let data = Data(base64Encoded: base64) else { return }
    feedExternalPcm(data, sampleRate: sampleRate.doubleValue, stereo: channels.intValue == 2)
  }

  /// ★★★ AUDIO ARRIVING AT A PATH THAT REFUSES IT IS THE SILENT FAILURE. Both feed guards drop
  ///     the packet and return, so a cleared `externalAudio` produces a perfect stream, a running
  ///     engine, a moving byte meter — and no sound, with nothing anywhere saying why (issue #20).
  ///     Say it, once every two seconds, naming the flag that refused. A user can read this back
  ///     to us; a boolean nobody prints cannot be read by anyone.
  /// ★ Rate-limited rather than per packet: fifty of these a second would bury the log that is
  ///   meant to explain the fault.
  /// Report a step of the audio path to JS, where audioPathLog keeps it for the diagnostics
  /// report. NSLog alone is unreachable: it needs a Mac, a cable and Console.app, and the person
  /// who can reproduce the fault is holding a phone.
  private func notePath(_ what: String) {
    NSLog("[VibePowerModule] path: %@", what)
    sendEvent(withName: "VibeAudioPath", body: ["what": what])
  }

  private var lastRefusedLogAt = Date.distantPast
  private func noteFeedRefused(_ what: String) {
    guard Date().timeIntervalSince(lastRefusedLogAt) > 2 else { return }
    lastRefusedLogAt = Date()
    notePath("\(what) DROPPED — externalAudio=\(externalAudio) isMuted=\(isMuted) isRunning=\(isRunning)")
    NSLog("[VibePowerModule] %@ DROPPED — externalAudio=%@ isMuted=%@ isRunning=%@",
          what, externalAudio ? "true" : "false", isMuted ? "true" : "false",
          isRunning ? "true" : "false")
  }

  func feedExternalPcm(_ data: Data, sampleRate: Double, stereo: Bool) {
    guard externalAudio, !isMuted || VibeTranscribeTap.shared.armed, data.count >= 2 else { noteFeedRefused("pcm"); return }
    guard VibePowerModule.audioRateOK(sampleRate) else { noteFeedRefused("pcm rate \(sampleRate)"); return }
    let rate = max(8000, sampleRate)
    let ch2  = stereo                   // interleaved L,R (local WFM stereo)
    audioQ.async { [weak self] in
      guard let self else { return }
      let total = data.count / 2
      let n = ch2 ? total / 2 : total
      // Stereo frames get a real 2-channel planar buffer. This used to downmix L+R
      // to mono, which silently threw away WFM stereo on EVERY local path (USB,
      // RTL-TCP, SpyServer) — the pilot locked, the stereo icon lit, and the audio
      // was mono. Mono frames still arrive as 1 channel and convertTo48k upmixes.
      guard n > 0,
            let inFmt = AVAudioFormat(commonFormat: .pcmFormatFloat32, sampleRate: rate,
                                      channels: ch2 ? self.ENGINE_CH : 1, interleaved: false),
            let inBuf = AVAudioPCMBuffer(pcmFormat: inFmt, frameCapacity: AVAudioFrameCount(n)) else { return }
      inBuf.frameLength = AVAudioFrameCount(n)
      data.withUnsafeBytes { (raw: UnsafeRawBufferPointer) in
        let s16 = raw.bindMemory(to: Int16.self)
        self.fillExternalBuffer(inBuf, from: s16.baseAddress!, frames: n, ch2: ch2)
      }
      self.playExternalBuffer(inBuf)
    }
  }

  /// Interleaved little-endian Int16 → the buffer's float channels. Shared by the
  /// RAW and OPUS external paths so both handle stereo identically.
  private func fillExternalBuffer(_ inBuf: AVAudioPCMBuffer,
                                  from s16: UnsafePointer<Int16>, frames n: Int, ch2: Bool) {
    if ch2 {
      let left  = inBuf.floatChannelData![0]
      let right = inBuf.floatChannelData![1]
      for i in 0..<n {
        left[i]  = Float(Int16(littleEndian: s16[i*2]))   / 32768.0
        right[i] = Float(Int16(littleEndian: s16[i*2+1])) / 32768.0
      }
    } else {
      let ch = inBuf.floatChannelData![0]
      for i in 0..<n { ch[i] = Float(Int16(littleEndian: s16[i])) / 32768.0 }
    }
  }

  private func playExternalBuffer(_ inBuf: AVAudioPCMBuffer) {
    packetCount += 1
    lastPacketAt = Date()
    if let out = convertTo48k(inBuf) {
      // ★ Muted audio reaches here only for the on-device transcriber (feedExternal*'s gate) — never the speaker.
      deliver(out)   // OWRX/external audio: notch, transcriber, squelch, binaural, recorder + buffer, speaker
    }
  }

  // ── VibeServer COMPRESSED audio (Opus) on the external path ────────────────
  //
  // ★★ WHY THIS EXISTS. The phone opened /ws/audio with NO `codec` parameter, so
  // VibeServer fell back to raw PCM — and 48 kHz × 2 ch × 2 bytes is 187 KB/s,
  // measured on the wire as 186. The spectrum beside it was 8 KB/s. Worse, the
  // shim sends both sockets under ONE blocking send mutex, so that torrent
  // starved the spectrum emitter and the server delivered ~58% of its configured
  // frame rate — which the phone's link controller then correctly read as a bad
  // link and throttled itself over. An entire afternoon of "the rate controller
  // is broken" was this.
  //
  // ★ The decoder was already here (the UberSDR path uses one), and the JS side
  // already crosses the bridge once per audio frame with base64 PCM — so sending
  // base64 OPUS instead is roughly 20x LESS bridge traffic, not more.
  //
  // Its own decoder instance, deliberately: the UberSDR path's decoder carries
  // its own rate/channel state and that path stays exactly as-is.
  private var extOpusDec:  OpaquePointer?
  private var extOpusRate: Int32 = 0
  private var extOpusCh:   Int32 = 0
  /// Consecutive opus_decode failures — drives the rebuild + thinned logging above.
  private var extOpusFails: Int = 0

  @objc func pushExternalOpus(_ base64: String, sampleRate: NSNumber, channels: NSNumber) {
    guard let pkt = Data(base64Encoded: base64) else { return }
    feedExternalOpus(pkt, sampleRate: sampleRate.intValue, channels: channels.intValue)
  }

  func feedExternalOpus(_ pkt: Data, sampleRate: Int, channels: Int, nrSide: ClientNrSide? = nil) {
    guard externalAudio, !isMuted || VibeTranscribeTap.shared.armed, pkt.count >= 3 else { noteFeedRefused("opus"); return }
    guard VibePowerModule.audioRateOK(Double(sampleRate)) else { noteFeedRefused("opus rate \(sampleRate)"); return }
    let sr = Int32(max(8000, sampleRate))     // safe: ≤ 384000 after the guard above
    let ch = Int32(channels == 2 ? 2 : 1)
    audioQ.async { [weak self] in
      guard let self else { return }
      if self.extOpusDec == nil || self.extOpusRate != sr || self.extOpusCh != ch {
        if let d = self.extOpusDec { opus_decoder_destroy(d) }
        var err: Int32 = 0
        self.extOpusDec = opus_decoder_create(sr, ch, &err)
        self.extOpusRate = sr; self.extOpusCh = ch
        NSLog("[VibePowerModule] ext opus decoder sr=%d ch=%d err=%d", sr, ch, err)
      }
      guard let dec = self.extOpusDec else { return }
      var pcm16 = [Int16](repeating: 0, count: Int(self.FRAME_SIZE) * Int(ch))
      let frames = pkt.withUnsafeBytes { raw -> Int32 in
        opus_decode(dec, raw.baseAddress!.assumingMemoryBound(to: UInt8.self),
                    Int32(pkt.count), &pcm16, self.FRAME_SIZE, 0)
      }

      // ★★★ A DECODE FAILURE WAS SILENT AND PERMANENT. opus_decode returns a NEGATIVE error
      //   code, and `guard frames > 0 ... else { return }` swallowed it — no log, no reset, no
      //   fallback. Every later packet then took the same path, so one bad frame killed the
      //   audio for the rest of the session while the spectrum, RDS and signal meter carried
      //   on perfectly (they are separate sockets). The cure was a retune, because a retune
      //   changes the channel count and THAT is the only thing that ever rebuilt the decoder.
      //   Measured on the Pi 2026-08-01: at 95.9 MHz — noise between two stations, where the
      //   pilot lock flaps and the server's channel count flips with it — the server sent a
      //   flawless 250 audio frames per 5 s for five solid minutes while the app sat silent.
      //   The audio never stopped arriving. We stopped decoding it.
      // ★★ REBUILD, DO NOT JUST COUNT. An Opus decoder carries state across packets; once it
      //   is unhappy the next packet usually is too, so the recovery has to be a new decoder
      //   rather than a retry. Rebuilding on the NEXT packet (nil here) keeps this off the
      //   hot path when nothing is wrong.
      if frames <= 0 {
        self.extOpusFails += 1
        // Log the first, then thin out — a wedged stream must not spam the device log.
        if self.extOpusFails == 1 || self.extOpusFails % 50 == 0 {
          NSLog("[VibePowerModule] opus decode failed (%d) x%d — rebuilding the decoder",
                frames, self.extOpusFails)
        }
        opus_decoder_destroy(dec)
        self.extOpusDec = nil          // recreated by the block above on the next packet
        self.extOpusRate = 0; self.extOpusCh = 0
        return
      }
      self.extOpusFails = 0
      // ★★★ b101 CLIENT NR — on this queue (its one thread), before the buffer is built; a no-op without values
      if frames > 0 {
        pcm16.withUnsafeMutableBufferPointer { bp in self.clientNrProcess(bp.baseAddress!, frames: Int(frames), ch: Int(ch), sr: sr, side: nrSide) }
      }

      guard frames > 0,
            let inFmt = AVAudioFormat(commonFormat: .pcmFormatFloat32, sampleRate: Double(sr),
                                      channels: ch == 2 ? self.ENGINE_CH : 1, interleaved: false),
            let inBuf = AVAudioPCMBuffer(pcmFormat: inFmt,
                                         frameCapacity: AVAudioFrameCount(frames)) else { return }
      inBuf.frameLength = AVAudioFrameCount(frames)
      pcm16.withUnsafeBufferPointer { bp in
        self.fillExternalBuffer(inBuf, from: bp.baseAddress!, frames: Int(frames), ch2: ch == 2)
      }
      self.playExternalBuffer(inBuf)
    }
  }

  // ── ★★★ b101 CLIENT NR ON A VIBESERVER SHARED TUNER (vibe_nr_side.h; src/services/clientNrMode.ts) ──────────────
  // The phone's own VoiceNR (and auto notch) on the shared dial's audio, driven by the values the server sends WITH EACH
  // FRAME: the AGC gain applied, the AM carrier, the channel SNR, the broadcast hint. One listener's NR is never another's.
  // ★★★ NEVER BLIND (Stuart 12-02 — blind client NR left "a roar of noise between the passages" on Shannon VOLMET): it runs
  //     on a frame ONLY when that frame carried the values, its content is mono and the server did not already run it.
  //     Audio without values for over a second → VibeClientNrState fresh=false, and JS moves this listener's NR to the
  //     server. Settings from JS (setVibeClientNr); the DSP state is audioQ's; the freshness is the WS queue's.
  private var cnrEnabled = false, cnrNrOn = false, cnrAuto = false, cnrNotchOn = false, cnrReset = false
  private var cnrStrength: Float = 0.5
  private var cnrH: UnsafeMutableRawPointer?
  private var cnrRate: Int32 = 0
  private var cnrNotch: AutoNotch?
  private var cnrBuf = [Float]()
  private var cnrLiveAt = 0.0
  private var cnrWhy = "-"
  private var cnrFresh = false                     // WS queue
  private var cnrValuesAt = -1e18                  // WS queue

  /** ★★ b101 AGC NEW / OLD on a VibeServer shared tuner: apply the shelf the server sends with each frame. */
  @objc func setVibeClientHiss(_ on: Bool) {
    audioQ.async { [weak self] in self?.cnrHissOn = on }
  }
  private var cnrHissOn = true
  /** ★★★ b103 ELECTRIC NOTCH on a TEF's plain audio, run on the phone. Its presence also tells JS this build NRs two ears
   *  LINKED itself (the `nr` message's "stereo":1). */
  @objc func setVibeClientMains(_ on: Bool, hz: NSNumber) {
    let h: Int32 = hz.intValue == 60 ? 60 : 50
    audioQ.async { [weak self] in self?.cnrMainsOn = on; self?.cnrMainsHz = h }
  }
  /** ★★★ 12-12 the listener is on an SDR's BROADCAST FM (WFM, not DAB, not a TEF) — the web's ClientNrWant.wfm (main.ts
   *  bcastFm → audio.setWfmStereo): two ears with no kServerNr / kServerNotch run G here although the server never flags them
   *  kStereoOk (c3531afdb: an OLDER app would have run its linked NR on them). Without it the app ran NO NR on SDR FM stereo
   *  while the web ran G — the slider a dead control (Stuart 12-12: "the app's NR match the web on ALL paths"). */
  @objc func setVibeClientWfm(_ on: Bool) {
    audioQ.async { [weak self] in self?.cnrWfm = on }
  }
  private var cnrWfm = false
  private var cnrMainsOn = false
  private var cnrMainsHz: Int32 = 50
  private var cnrMainsH: UnsafeMutableRawPointer? = nil
  private var cnrMainsRate: Int32 = 0
  private func cnrMainsFree() { if let h = cnrMainsH { vibe_mainsnotch_destroy(h); cnrMainsH = nil } }
  private func cnrMainsRun(_ l: UnsafeMutablePointer<Float>, _ r: UnsafeMutablePointer<Float>?, _ n: Int, _ sr: Int32) {
    if cnrMainsH != nil && cnrMainsRate != sr { cnrMainsFree() }
    if cnrMainsH == nil { cnrMainsH = vibe_mainsnotch_create(sr); cnrMainsRate = sr }
    if let h = cnrMainsH { vibe_mainsnotch_process(h, l, r, Int32(n), cnrMainsHz, 0) }
  }
  /** The phone's VoiceNR, set up exactly as the server drives its own per block (local_sdr_shim.cpp, the shared NR). */
  private func cnrEngine(_ sr: Int32, _ side: ClientNrSide, twoEars: Bool = false) -> UnsafeMutableRawPointer? {
    if cnrH == nil || cnrRate != sr { if let h = cnrH { vibe_voicenr_destroy(h) }; cnrH = vibe_voicenr_create(sr); cnrRate = sr }
    guard let h = cnrH else { return nil }
    if cnrReset { cnrReset = false; vibe_voicenr_reset(h) }
    vibe_voicenr_set_strength(h, cnrStrength)
    vibe_voicenr_set_broadcast_hint(h, side.flags & ClientNrSide.broadcast != 0 ? 1 : 0)
    vibe_voicenr_set_levels(h, side.gainDb, side.carrierDb)
    vibe_voicenr_set_auto(h, cnrAuto ? 1 : 0)
    vibe_voicenr_set_channel_snr(h, side.snrDb)
    // ★★★ 12-11 an SDR's two-ear FM (no kClientFx = not a TEF, no kServerNotch = not AM stereo): Adaptive follows the web's
    //     curve (clientNr.ts gSnr = 3.1 + 1.6·snr → vnr_side; VoiceNR::fmSdrFactor) — Stuart approved it by ear 12-11. A TEF's
    //     frames, mono and AM keep VoiceNR's own curve on the raw figure, as before.
    // ★★★ 12-12 …AND A TEF's two ears too (Stuart: "all TEF radios to perform the same"): the web runs G on every two-ear frame
    //     without kServerNotch, fed the figure AS IS on kClientFx (clientNr.ts gSnr = snrDb). fmSdrFactor maps g = 3.1 + 1.6·x,
    //     so a TEF's frame hands it x = (snr − 3.1)/1.6 → g is the server's figure exactly (as the FM-DX NR, fmdxNrRun).
    //     kAutoAside (≥ 40 dBf) already skips the NR above (doNr) and reports NR00, as the web. Mono stays VoiceNR's own.
    let fx = side.flags & ClientNrSide.clientFx != 0
    let fmSdr = twoEars && side.flags & ClientNrSide.serverNotch == 0
    vibe_voicenr_set_fm_sdr(h, fmSdr ? 1 : 0, fx ? (side.snrDb - 3.1) / 1.6 : side.snrDb)
    return h
  }
  private func cnrLiveOut(_ h: UnsafeMutableRawPointer) {
    let now = ProcessInfo.processInfo.systemUptime
    if cnrAuto && now - cnrLiveAt >= 0.5 {
      cnrLiveAt = now
      sendEvent(withName: "VibeClientNrState", body: ["fresh": true, "live": Double(vibe_voicenr_strength_in_use(h))])
    }
  }
  /** ★★★ 12-12 G (vibedsp/fm_g_nr.h) for FM's two ears — its own engine (G keeps its own VoiceNR for the mid). */
  private var cnrGH: UnsafeMutableRawPointer?
  private var cnrGRate: Int32 = 0
  private var cnrGReset = false
  private func cnrG(_ sr: Int32) -> UnsafeMutableRawPointer? {
    if cnrGH == nil || cnrGRate != sr { if let g = cnrGH { vibe_fmg_destroy(g) }; cnrGH = vibe_fmg_create(sr); cnrGRate = sr }
    if cnrGReset, let g = cnrGH { cnrGReset = false; vibe_fmg_reset(g) }
    return cnrGH
  }
  private func cnrLiveOutLevel(_ lv: Float) {
    let now = ProcessInfo.processInfo.systemUptime
    if cnrAuto && lv >= 0 && now - cnrLiveAt >= 0.5 {
      cnrLiveAt = now
      sendEvent(withName: "VibeClientNrState", body: ["fresh": true, "live": Double(lv)])
    }
  }
  private var cnrHiss = ClientHissShelf()
  private var cnrBufR = [Float]()

  @objc func setVibeClientNr(_ enabled: Bool, nrOn: Bool, strength: NSNumber, adaptive auto: Bool, notchOn: Bool) {
    let st = max(0, min(2, strength.floatValue))
    audioQ.async { [weak self] in
      guard let self else { return }
      if nrOn && !self.cnrNrOn { self.cnrReset = true; self.cnrGReset = true }
      self.cnrEnabled = enabled; self.cnrNrOn = nrOn; self.cnrStrength = st; self.cnrAuto = auto; self.cnrNotchOn = notchOn
    }
  }

  private func clientNrConnectionOpen() {
    cnrValuesAt = -1e18
    audioQ.async { [weak self] in
      guard let self else { return }
      if let h = self.cnrH { vibe_voicenr_reset(h) }
      if let g = self.cnrGH { vibe_fmg_reset(g) }   // ★★★ 12-12 G afresh on every connection, as the linked NR
      self.cnrNotch = nil
    }
    if cnrFresh { cnrFresh = false; sendEvent(withName: "VibeClientNrState", body: ["fresh": false, "live": -1.0]) }
  }

  /** Every AUDIO frame (formats 0/3/6), values or not — the stale rule (clientNrMode.ts NrValuesFreshness). */
  private func clientNrNoteFrame(hasValues: Bool) {
    let now = ProcessInfo.processInfo.systemUptime * 1000
    if hasValues {
      cnrValuesAt = now
      if !cnrFresh {
        cnrFresh = true
        NSLog("[VibePowerModule] client NR: the server's NR values are arriving — NR runs on this phone")
        sendEvent(withName: "VibeClientNrState", body: ["fresh": true, "live": -1.0])
      }
    } else if cnrFresh && now - cnrValuesAt > ClientNrSide.staleMs {
      cnrFresh = false
      NSLog("[VibePowerModule] client NR: audio without the server's NR values for over 1 s — asking the server to run it")
      sendEvent(withName: "VibeClientNrState", body: ["fresh": false, "live": -1.0])
    }
  }

  /** audioQ only. Interleaved int16 in place; mono content is L = R. */
  private func clientNrProcess(_ pcm: UnsafeMutablePointer<Int16>, frames n: Int, ch: Int, sr: Int32, side: ClientNrSide?) {
    guard let side, n > 0 else { cnrHiss.reset(); return }   // ★ never blind: no values, nothing runs
    // ★★ b101 AGC New: the server's shelf, before the notch / NR (where the server's own pipeline puts it) — mono or stereo
    let doHiss = cnrHissOn && side.hissDb < 0 && side.hissHz > 0 && side.flags & ClientNrSide.serverHiss == 0
    if !doHiss { cnrHiss.reset() }
    // ★★★ b103 the frame's plan (web/client/src/clientNr.ts clientNrPlan — one rule, every reader)
    let mono = side.flags & ClientNrSide.mono != 0
    // ★★★ 12-12 …or an SDR's broadcast FM the page knows it is on (cnrWfm), on frames the server neither NR'd nor notched —
    //     clientNr.ts clientNrPlan's wfmTwo, rule for rule
    let two = !mono && ch == 2 && (side.flags & ClientNrSide.stereoOk != 0
                                   || (cnrWfm && side.flags & (ClientNrSide.serverNr | ClientNrSide.serverNotch) == 0))
    let doMains = cnrEnabled && (mono || two) && cnrMainsOn && side.flags & ClientNrSide.clientFx != 0
    let doNotch = cnrEnabled && mono && cnrNotchOn && side.flags & ClientNrSide.serverNotch == 0
    let doNr = cnrEnabled && (mono || two) && cnrNrOn && side.flags & ClientNrSide.serverNr == 0
               && !(cnrAuto && side.flags & ClientNrSide.autoAside != 0)
    // ★★★ 12-09 Adaptive STANDS ASIDE on this frame (a TEF at full quieting): say NR 0 — the badge showed the slider (NR75)
    //     while no NR ran (Stuart 12-09: "I don't think it is doing work")
    if cnrEnabled && cnrNrOn && cnrAuto && side.flags & ClientNrSide.autoAside != 0 {
      let now = ProcessInfo.processInfo.systemUptime
      if now - cnrLiveAt >= 0.5 { cnrLiveAt = now; sendEvent(withName: "VibeClientNrState", body: ["fresh": true, "live": 0.0]) }
    }
    if !doMains { cnrMainsFree() }
    // ★★★ 12-09 diagnostics (Stuart: Adaptive "stuck on NR75" on the client route) — WHY this frame's NR does not run, said
    //     once per change of reason (the export log's audio path, via LocalAudioPlayer)
    let why = doNr ? "" : !cnrEnabled ? "not enabled (no settings from JS)" : !cnrNrOn ? "NR off"
      : side.flags & ClientNrSide.serverNr != 0 ? "the server ran it" : !(mono || two) ? "two ears, not FM (no wfm / kStereoOk)" : "Adaptive aside (full quieting)"
    if why != cnrWhy { cnrWhy = why; sendEvent(withName: "VibeClientNrState", body: ["fresh": true, "live": -1.0, "why": why.isEmpty ? "running" : why]) }
    guard doNotch || doNr || doHiss || doMains else { return }
    let c = ch == 2 ? 2 : 1
    if cnrBuf.count < n { cnrBuf = [Float](repeating: 0, count: n) }
    if doHiss { cnrHiss.design(Double(sr), side.hissHz, side.hissDb) }
    if c == 2 && !mono {   // ★ AM stereo: the same shelf on both channels, the image kept (NR / notch are mono-only)
      if cnrBufR.count < n { cnrBufR = [Float](repeating: 0, count: n) }
      for i in 0..<n { cnrBuf[i] = Float(pcm[2 * i]) / 32768; cnrBufR[i] = Float(pcm[2 * i + 1]) / 32768 }
      if doHiss { cnrHiss.run(&cnrBuf, n, 0); cnrHiss.run(&cnrBufR, n, 2) }
      if two && (doMains || doNr) {   // ★★★ b103 a TEF's two ears: EN, then NR — G on FM (12-12), LINKED on AM stereo
        cnrBuf.withUnsafeMutableBufferPointer { lp in
          cnrBufR.withUnsafeMutableBufferPointer { rp in
            guard let l = lp.baseAddress, let r = rp.baseAddress else { return }
            if doMains { cnrMainsRun(l, r, n, sr) }
            if doNr {
              /* ★★★ 12-12 FM's two ears run G, the web's own (clientNr.ts fmTwo: no kServerNotch) — SideNR on the side,
               *  VoiceNR on the mid alone — never LINKED: at the same level linked was "more compressed, underwater" than the
               *  web (Stuart 12-12, TEF 102.8, both badges NR59; measured: mid floor 3–5 dB deeper, side 4–6 dB noisier).
               *  AM stereo / Binaural AM (kServerNotch) keep the LINKED NR, as the web's vnr_process_linked. */
              if side.flags & ClientNrSide.serverNotch == 0 {
                if let g = cnrG(sr) {
                  let fx = side.flags & ClientNrSide.clientFx != 0
                  let gSnr: Float = fx || !side.snrDb.isFinite ? side.snrDb : min(60, max(0, 3.1 + 1.6 * side.snrDb))   // clientNr.ts gSnr (NaN stays NaN, as JS)
                  vibe_fmg_set(g, cnrStrength, cnrAuto ? 1 : 0, side.gainDb, side.carrierDb, side.snrDb, 1)
                  let lv = vibe_fmg_process(g, l, r, Int32(n), cnrStrength, cnrAuto ? 1 : 0, gSnr)
                  cnrLiveOutLevel(lv)
                }
              } else if let h = cnrEngine(sr, side, twoEars: true) { vibe_voicenr_process_linked(h, l, r, Int32(n)); cnrLiveOut(h) }
            }
          }
        }
      }
      for i in 0..<n {
        pcm[2 * i] = Int16(max(-32768, min(32767, (cnrBuf[i] * 32768).rounded())))
        pcm[2 * i + 1] = Int16(max(-32768, min(32767, (cnrBufR[i] * 32768).rounded())))
      }
      return
    }
    // ★ ÷32768 in, ×32768 out — one scale both ways, so the client path adds no level offset of its own.
    for i in 0..<n { cnrBuf[i] = Float(pcm[i * c]) / 32768 }
    if doHiss { cnrHiss.run(&cnrBuf, n, 0) }
    if doNotch && cnrNotch == nil { cnrNotch = AutoNotch() }
    let notchF = doNotch ? cnrNotch : nil
    cnrBuf.withUnsafeMutableBufferPointer { bp in
      guard let p = bp.baseAddress else { return }
      if doMains { cnrMainsRun(p, nil, n, sr) }   // ★★★ b103 ELECTRIC NOTCH first of all, as on the server
      notchF?.process(p, n)
      if doNr, let h = cnrEngine(sr, side) { vibe_voicenr_process(h, p, Int32(n)); cnrLiveOut(h) }
    }
    for i in 0..<n {
      let v = Int16(max(-32768, min(32767, (cnrBuf[i] * 32768).rounded())))
      pcm[i * c] = v
      if c == 2 { pcm[i * c + 1] = v }
    }
  }

  @objc func stopExternalAudio() {
    onMain { self.stopExternalAudioOnMain() }
  }

  private func stopExternalAudioOnMain() {
    NSLog("[VibePowerModule] stopExternalAudio")
    externalAudio = false
    stopEngine()
  }

  // ── FM-DX Webserver audio (v7 spike): native MP3-over-WS. The server owns
  //    demod + RDS; we just decode 3LAS MP3 frames and play them. Separate WS +
  //    decoder from the UberSDR opus path (that path stays exactly as-is). ──
  private var fmdxConn: NWConnection?
  private var fmdxGen = 0
  private var fmdxDecoder: FmdxMp3Decoder?
  private var fmdxBase = ""

  /// baseUrl = the FM-DX server root (http(s)://host[:port]); we open `<host>/audio`.
  @objc func startFmdxAudio(_ baseUrl: String) {
    onMain { self.startFmdxAudioOnMain(baseUrl) }
  }

  private func startFmdxAudioOnMain(_ baseUrl: String) {
    NSLog("[VibePowerModule] startFmdxAudio %@", baseUrl)
    stopEngine()
    fmdxBase   = baseUrl
    isRunning  = true
    isMuted    = false
    externalAudio = false            // native-WS path, not JS-push
    fmdxAudio  = true                // own reconnect + no skip + own card
    dataSaverDisconnected = false
    reconnectFailed = false
    packetCount = 0
    lastPacketAt = Date()
    // Clear any UberSDR state so it can't bleed into the FM-DX lock-screen card
    // or let a stray watchdog revive reach a live UberSDR endpoint.
    npTitleOverride  = nil
    npArtistOverride = nil
    npArtworkType    = "fmdx"
    lastArtworkKey   = ""
    currentBase      = ""
    currentUuid      = ""
    configureAVSession()
    startEngine()
    openFmdxWs()
    DispatchQueue.main.async {
      self.setupRemoteCommands()
      self.updateNowPlaying()
      self.startVolumeObserver()
      self.installVolumeView()
    }
  }

  @objc func stopFmdxAudio() {
    onMain { self.stopFmdxAudioOnMain() }
  }

  private func stopFmdxAudioOnMain() {
    NSLog("[VibePowerModule] stopFmdxAudio")
    stopEngine()                     // closeFmdxWs() runs inside stopEngine
  }

  private func fmdxWsURL(_ base: String) -> URL? {
    var s = base.trimmingCharacters(in: .whitespaces)
    if s.hasPrefix("https://") { s = "wss://" + s.dropFirst(8) }
    else if s.hasPrefix("http://") { s = "ws://" + s.dropFirst(7) }
    s = s.trimmingCharacters(in: CharacterSet(charactersIn: "/"))
    return URL(string: s + "/audio")
  }

  private func closeFmdxWs() {
    fmdxGen &+= 1                     // supersede any in-flight receive/reconnect
    fmdxConn?.cancel(); fmdxConn = nil
    fmdxDecoder = nil
  }

  private func openFmdxWs() {
    guard let url = fmdxWsURL(fmdxBase) else {
      NSLog("[VibePowerModule] bad FM-DX audio URL from base: %@", fmdxBase); return
    }
    NSLog("[VibePowerModule] opening FM-DX audio WS: %@", VibePowerModule.redactURL(url))
    fmdxGen &+= 1
    let gen = fmdxGen

    let dec = FmdxMp3Decoder()
    dec.onPcm = { [weak self] pcm, ch, rate in
      // Decoder runs on audioQ (feed is dispatched there), so play inline.
      self?.playFmdxPcm(pcm, channels: ch, rate: rate)
    }
    fmdxDecoder = dec

    let params = VibePowerModule.socketParams(for: url)   // ★ wss → TLS (+ the server's pin, GitHub #52)
    let wsOpts = NWProtocolWebSocket.Options()
    wsOpts.autoReplyPing = true
    params.defaultProtocolStack.applicationProtocols.insert(wsOpts, at: 0)

    let conn = NWConnection(to: .url(url), using: params)
    fmdxConn = conn
    conn.stateUpdateHandler = { [weak self] state in
      guard let self, self.isRunning, self.fmdxGen == gen else { return }
      switch state {
      case .ready:
        NSLog("[VibePowerModule] FM-DX audio WS ready")
        // 3LAS handshake: request the MP3 fallback stream.
        self.sendFmdxText(#"{"type":"fallback","data":"mp3"}"#, conn: conn)
        self.fmdxReceive(conn, gen: gen)
      case .waiting(let err):
        NSLog("[VibePowerModule] FM-DX audio WS waiting: %@", "\(err)")
      case .failed(let err):
        NSLog("[VibePowerModule] FM-DX audio WS failed: %@ — reconnecting in 2s", "\(err)")
        self.scheduleFmdxReconnect(gen: gen)
      case .cancelled:
        break
      default:
        break
      }
    }
    conn.start(queue: wsQueue)
  }

  private func fmdxReceive(_ conn: NWConnection, gen: Int) {
    conn.receiveMessage { [weak self] (data, context, _, error) in
      guard let self, self.isRunning, self.fmdxGen == gen, self.fmdxConn === conn else { return }
      if let error {
        NSLog("[VibePowerModule] FM-DX audio WS receive error: %@ — reconnecting", "\(error)")
        self.scheduleFmdxReconnect(gen: gen); return
      }
      let op = (context?.protocolMetadata(definition: NWProtocolWebSocket.definition)
                as? NWProtocolWebSocket.Metadata)?.opcode
      switch op {
      case .binary:
        if let data, !data.isEmpty {
          self.packetCount += 1
          self.lastPacketAt = Date()
          if self.packetCount <= 3 {
            NSLog("[VibePowerModule] FM-DX audio pkt#%d len=%d", self.packetCount, data.count)
          }
          self.audioQ.async { self.fmdxDecoder?.feed(data) }
        }
      case .close:
        NSLog("[VibePowerModule] FM-DX audio WS closed by peer — reconnecting")
        self.scheduleFmdxReconnect(gen: gen); return
      default:
        break   // text handshake acks / ping-pong
      }
      self.fmdxReceive(conn, gen: gen)   // re-arm
    }
  }

  private func scheduleFmdxReconnect(gen: Int) {
    DispatchQueue.main.asyncAfter(deadline: .now() + 2) { [weak self] in
      guard let self, self.isRunning, self.fmdxGen == gen else { return }
      self.openFmdxWs()
    }
  }

  private func sendFmdxText(_ text: String, conn: NWConnection) {
    guard let data = text.data(using: .utf8) else { return }
    let md  = NWProtocolWebSocket.Metadata(opcode: .text)
    let ctx = NWConnection.ContentContext(identifier: "fmdxSend", metadata: [md])
    conn.send(content: data, contentContext: ctx, isComplete: true,
              completion: .contentProcessed { err in
                if let err { NSLog("[VibePowerModule] FM-DX ws send error: %@", "\(err)") }
              })
  }

  /// interleaved LE Int16 PCM → planar float stereo → 48k → scheduleOut.
  /// Mirrors the tail of handlePacket / pushExternalPcm.
  private func playFmdxPcm(_ data: Data, channels: Int, rate: Double) {
    guard isRunning, !isMuted, data.count >= 2 else { return }
    let total  = data.count / 2
    let frames = channels == 2 ? total / 2 : total
    guard frames > 0,
          let inFmt = AVAudioFormat(commonFormat: .pcmFormatFloat32, sampleRate: rate,
                                    channels: ENGINE_CH, interleaved: false),
          let inBuf = AVAudioPCMBuffer(pcmFormat: inFmt, frameCapacity: AVAudioFrameCount(frames)) else { return }
    inBuf.frameLength = AVAudioFrameCount(frames)
    let left  = inBuf.floatChannelData![0]
    let right = inBuf.floatChannelData![1]
    data.withUnsafeBytes { (raw: UnsafeRawBufferPointer) in
      let s16 = raw.bindMemory(to: Int16.self)
      if channels == 2 {
        for i in 0..<frames {
          left[i]  = Float(Int16(littleEndian: s16[i*2]))   / 32768.0
          right[i] = Float(Int16(littleEndian: s16[i*2+1])) / 32768.0
        }
      } else {
        for i in 0..<frames {
          let v = Float(Int16(littleEndian: s16[i])) / 32768.0
          left[i] = v; right[i] = v
        }
      }
    }
    fmdxNrRun(left, right, frames, Int32(rate.rounded()), stereo: channels == 2)
    guard let out = convertTo48k(inBuf) else { return }
    deliver(out)   // FM-DX (never decoded while paused — playFmdxPcm's guard)
  }

  /* ★★ 12-10 NR ON AN FM-DX SERVER'S AUDIO, ON THIS PHONE (Stuart 12-09 plan item 4). The server sends MP3 and no NR of its
   *  own; this listener's NR runs here, on the decoded PCM before the 48 k convert — on two ears G since 12-12 (vibedsp/fm_g_nr.h,
   *  the web's FM stereo NR: side cleaned, mid gently — LINKED was "underwater"); a mono stream is one ear run and copied. ADAPTIVE follows the SNR JS works
   *  out from the server's signal level (src/utils/fmdxNr.ts — averaged over ~4 s, reset on a retune), and VoiceNR's own
   *  glide + dead band on top: the floor moves slowly or not at all, never pumps (feedback_nr_stable_never_pump).
   *  audioQ only (settings hop onto it). Off = not a single call. */
  private var fxNrOn = false
  private var fxNrStrength: Float = 0
  private var fxNrAuto = false
  private var fxNrSnr: Float = -1
  private var fxNrH: UnsafeMutableRawPointer? = nil
  private var fxNrRate: Int32 = 0
  private var fxNrReset = false
  private var fxNrLiveAt: TimeInterval = 0
  private var fxGH: UnsafeMutableRawPointer? = nil   // ★★★ 12-12 G for FM-DX's two ears
  private var fxGRate: Int32 = 0
  @objc func setFmdxNr(_ on: Bool, strength: NSNumber, adaptive: Bool) {
    let st = max(0, min(2, strength.floatValue))
    audioQ.async { [weak self] in
      guard let self else { return }
      if on && !self.fxNrOn { self.fxNrReset = true }
      self.fxNrOn = on && st > 0; self.fxNrStrength = st; self.fxNrAuto = adaptive
      if !self.fxNrOn, let h = self.fxNrH { vibe_voicenr_destroy(h); self.fxNrH = nil }
      if !self.fxNrOn, let g = self.fxGH { vibe_fmg_destroy(g); self.fxGH = nil }
    }
  }
  /* ★★ 12-10 THE HI-FI ANALYSER on the app's TEF / FM-DX screen (the web's tefUi drawSa, which reads two AnalyserNodes:
   *  fftSize 4096, no smoothing). What the listener hears (deliver: after the NR, before the mute), L and R: 15
   *  third-octave bands (25 Hz – 16 kHz, Σ|X/N|² over each band's bins, Blackman window — the AnalyserNode's maths) and
   *  each ear's sample peak, ~30 times a second → "VibeAudioBands" {l, r, pl, pr} in dB. JS does the ballistics and the
   *  drawing (src/utils/hifiAnalyser.ts). Off (the screen not showing it) = not one sample copied. */
  private var anaOn = false
  private let anaN = 4096
  private var anaL = [Float](repeating: 0, count: 4096)
  private var anaR = [Float](repeating: 0, count: 4096)
  private var anaPos = 0
  private var anaSince = 0
  private var anaPkL: Float = 0, anaPkR: Float = 0
  private var anaWin = [Float]()
  private var anaSetup: FFTSetup? = nil
  /* ★★ 12-22 THE AUDIO WATERFALL CARD (Stuart: "far too coarse" — the 15 third-octave bands). The same 4096-point FFT, kept
   *  fine: `cols` LINEAR columns from 0 to `maxHz` (the listener's audio filter top), each the strongest bin in it (a CW tone
   *  or a voice harmonic stays a line), L+R. Sent every 3rd measure (~10 rows a second) as "f" in the same event; 0 = off. */
  private var anaFineMax: Double = 0, anaFineCols = 0, anaFineK = 0
  private var anaPwL = [Float](), anaPwR = [Float]()
  @objc func setAudioAnalyser(_ on: Bool) {
    audioQ.async { [weak self] in
      guard let self else { return }
      self.anaOn = on
      if !on && !self.anaCards { self.anaPos = 0; self.anaSince = 0; self.anaPkL = 0; self.anaPkR = 0 }
    }
  }
  /* ★★★ 12-22 THE NATIVE AUDIO CARDS (VibeAudioCardHub, foot of this file): an open card runs the analyser without JS —
   *  `anaOn` stays the TEF screen's (JS) switch and is the only thing that sends "VibeAudioBands". */
  private var anaCards = false
  /** ★★ 12-22 the native SNR / MER history (VibeLevelHistory): sampling while the card is on the rail; DAB's MER when it
   *  changes (NaN / < −100 = not DAB → the meter's SNR). Called on a change, never per frame. */
  @objc func setLevelHistory(_ on: Bool) { DispatchQueue.main.async { VibeLevelHistory.setSampling(on) } }
  /** ★★★ 12-22 the Mac's SURROUND switch, OFF / 5.1 / 7.1.4 (VibeUpmix51) — kept across launches; iPhone/iPad report mac: false. */
  @objc func setUpmixMode(_ m: NSNumber) {
    let v = min(2, max(0, m.intValue)) == 0 ? 0 : 2
    UserDefaults.standard.set(v, forKey: "vibe.upmixMode")
    VibeSpatialPlayerNode.upmixMode = v
    guard VibePowerModule.runsOnMac else { return }
    // ★★★ 12-22 the switch rebuilds the engine (the player's format may change: stereo ↔ 5.1.2 channels), like a tune
    onMain { self.rebuildForSpatial(why: "SPATIAL SOUND \(v != 0 ? "ON" : "OFF")") }
  }
  private func rebuildForSpatial(why: String) {
    guard isRunning, !quiet, audioEngine != nil else { return }
    audioQ.sync { queuedSeconds = 0; bumpHealGen(); preRoll = 0; preRollBufs.removeAll(keepingCapacity: true) }
    playerNode?.stop(); (playerNode as? VibeSpatialPlayerNode)?.halt(); audioEngine?.stop()
    playerNode = nil; audioEngine = nil; audioFormat = nil
    VibeCrumbs.log("audio out: \(why) — rebuilding")
    startEngine()
  }
  @objc func getUpmixMode(_ resolve: @escaping RCTPromiseResolveBlock, rejecter reject: @escaping RCTPromiseRejectBlock) {
    resolve(["mode": VibeSpatialPlayerNode.upmixMode, "mac": VibePowerModule.runsOnMac])
  }
  @objc func setLevelHistoryMer(_ v: NSNumber) { let d = v.doubleValue; DispatchQueue.main.async { VibeLevelHistory.setMer(d) } }
  func setCardDemand(spec: Bool, wfTop: Double, cols: Int) {
    audioQ.async { [weak self] in
      guard let self else { return }
      self.anaCards = spec || wfTop > 0
      self.anaFineMax = wfTop > 100 ? min(wfTop, 24000) : 0; self.anaFineCols = wfTop > 100 ? cols : 0; self.anaFineK = 0
      if !self.anaCards && !self.anaOn { self.anaPos = 0; self.anaSince = 0; self.anaPkL = 0; self.anaPkR = 0 }
    }
  }
  /* ★★ 12-12 ONE MEASURE PER 1/30 s OF AUDIO, wherever it falls in the buffer (Stuart: "the spectrum analysers flicker far
   *  too much on FM-DX servers"). This used to measure at most ONCE per delivered buffer and then zero the count: fine for a
   *  VibeServer's 20 ms Opus frames, but an FM-DX server's MP3 lands in ~200 ms chunks — one measure per chunk, ~5 a second,
   *  and JS read the frames between as silence (the bars fell and snapped back five times a second). Now each 1/30 s gets its
   *  own measure, taken at its sample, with `t` = ms into this buffer so JS shows it when that audio plays (hifiAnalyser.ts
   *  paceIn). Same ~30 measures a second as before on a steady stream — no more FFTs; a huge buffer (a stall's catch-up) is
   *  capped at its last 12. */
  /** ★ 12-22 the output's own latency (s), read at most once a second — the analyser holds its frames back by it too. */
  private var anaOutLat: Double = 0
  private var anaOutLatAt: TimeInterval = 0
  private func anaFeed(_ buf: AVAudioPCMBuffer) {
    guard let ch = buf.floatChannelData else { return }
    let up = ProcessInfo.processInfo.systemUptime
    if up - anaOutLatAt > 1 {
      anaOutLatAt = up
      let ss = AVAudioSession.sharedInstance()
      anaOutLat = max(0, min(0.5, ss.outputLatency + ss.ioBufferDuration))
    }
    let n = Int(buf.frameLength), sr = buf.format.sampleRate
    let l = ch[0], r = buf.format.channelCount > 1 ? ch[1] : ch[0]
    let every = max(1, Int(sr / 30))
    if anaSince >= every { anaSince = every - 1 }   // a rate change: never a burst of measures for nothing
    let skip = max(0, (anaSince + n) / every - 12)   // measures in this buffer past the cap: the oldest are not taken
    var k = 0
    let db = { (p: Float) -> Double in p > 0 ? Double(20 * log10(p)) : -200 }
    for i in 0..<n {
      let a = l[i], b = r[i]
      anaL[anaPos] = a; anaR[anaPos] = b
      anaPos = (anaPos + 1) & (anaN - 1)
      let aa = abs(a), bb = abs(b)
      if aa > anaPkL { anaPkL = aa }
      if bb > anaPkR { anaPkR = bb }
      anaSince += 1
      guard anaSince >= every else { continue }
      anaSince = 0
      k += 1
      if k <= skip { continue }   // (its peak carries into the next)
      let lb = anaBands(anaL, sr, &anaPwL), rb = anaBands(anaR, sr, &anaPwR)
      let plv = db(anaPkL), prv = db(anaPkR), tms = Double(i + 1) * 1000 / sr
      let body: [String: Any] = ["l": lb, "r": rb, "pl": plv, "pr": prv, "t": tms]
      var fine: [Double]? = nil
      if anaFineCols > 0 {
        anaFineK += 1
        if anaFineK >= 3 { anaFineK = 0; fine = anaFine(sr) }
      }
      let js = anaOn, cards = anaCards
      anaPkL = 0; anaPkR = 0
      /* ★★ 12-22 IN STEP WITH THE EARS (Stuart, 7072: "the audio spectrum seems to be out of sync with the audio"). This
       *  measure is taken as the audio ARRIVES — ahead of the playback cushion (queuedSeconds, or the pre-roll still being
       *  gathered) and of the output's own latency (the Mac's, AirPods' Bluetooth, the spatial renderer's). Held back by
       *  exactly that, so the bars move with what is heard. Capped: a stall never parks a second of frames. */
      let lead = min(1.5, queuedSeconds + (preRoll < jitterTarget ? preRoll : 0) + anaOutLat)
      DispatchQueue.main.asyncAfter(deadline: .now() + lead) { [weak self] in
        if js { self?.sendEvent(withName: "VibeAudioBands", body: body) }
        if cards { VibeAudioCardHub.deliver(l: lb, r: rb, f: fine, pl: plv, pr: prv, t: tms) }
      }
    }
  }
  /* ★★ 12-12 STEREO, MEASURED (Stuart: "stereo icon missing in the app" — Horizon 104.7 on the VibeServer TEF, the web's
   *  rings lit, the app's dark). The web lights the deck's stereo rings from the AUDIO as well as the receiver's pilot flag
   *  (tefUi.ts measureSide: the DP-666's firmware stopped reporting its pilot) — the side (L − R) against the middle (L + R).
   *  Here: Σ(L−R)² / Σ(L+R)² over what the listener hears, ~30 times a second → "VibeAudioSide" {sd} in dB (−200 = silence,
   *  which says nothing). JS smooths it and decides (src/utils/tefStereo.ts). Two multiplies a sample; off = nothing. */
  private var sideOn = false
  private var sideSd: Double = 0, sideMd: Double = 0
  private var sideSince = 0
  @objc func setStereoMeter(_ on: Bool) {
    audioQ.async { [weak self] in
      guard let self else { return }
      self.sideOn = on
      self.sideSd = 0; self.sideMd = 0; self.sideSince = 0
    }
  }
  private func sideFeed(_ buf: AVAudioPCMBuffer) {
    guard let ch = buf.floatChannelData, buf.format.channelCount > 1 else { return }   // one channel: no side to measure
    let n = Int(buf.frameLength), sr = buf.format.sampleRate
    let l = ch[0], r = ch[1]
    var sd: Double = 0, md: Double = 0
    for i in 0..<n {
      let a = Double(l[i]), b = Double(r[i])
      sd += (a - b) * (a - b); md += (a + b) * (a + b)
    }
    sideSd += sd; sideMd += md; sideSince += n
    guard sideSince >= Int(sr / 30) else { return }
    let db: Double = sideMd < 1e-6 ? -200 : 10 * log10(sideSd / sideMd + 1e-12)
    sideSd = 0; sideMd = 0; sideSince = 0
    DispatchQueue.main.async { [weak self] in self?.sendEvent(withName: "VibeAudioSide", body: ["sd": db]) }
  }
  private static let anaCentres: [Double] = [25, 40, 63, 100, 160, 250, 400, 630, 1000, 1600, 2500, 4000, 6300, 10000, 16000]
  /** ★★ 12-22 the waterfall card's row: `anaFineCols` columns 0…anaFineMax Hz, the strongest bin of each (L+R), dB. */
  private func anaFine(_ sr: Double) -> [Double] {
    let half = anaN / 2, cols = anaFineCols
    guard anaPwL.count == half, anaPwR.count == half, cols > 0 else { return [] }
    let k = 1.0 / (4.0 * Double(anaN) * Double(anaN))
    let hzPerBin = sr / Double(anaN), top = min(anaFineMax, sr / 2)
    var out = [Double](repeating: -200, count: cols)
    for c in 0..<cols {
      let b0 = max(1, Int(Double(c) * top / Double(cols) / hzPerBin))
      let b1 = min(half - 1, max(b0, Int(Double(c + 1) * top / Double(cols) / hzPerBin)))
      var p: Float = 0
      for b in b0...b1 { let v = anaPwL[b] + anaPwR[b]; if v > p { p = v } }
      let d = Double(p) * k * 0.5
      out[c] = d > 0 ? 10 * log10(d) : -200
    }
    return out
  }
  private func anaBands(_ ring: [Float], _ sr: Double, _ keep: inout [Float]) -> [Double] {
    let n = anaN, half = n / 2, log2n = vDSP_Length(12)
    if anaSetup == nil { anaSetup = vDSP_create_fftsetup(log2n, FFTRadix(kFFTRadix2)) }
    if anaWin.count != n { anaWin = [Float](repeating: 0, count: n); vDSP_blkman_window(&anaWin, vDSP_Length(n), 0) }
    guard let setup = anaSetup else { return [] }
    // oldest → newest, windowed
    var x = [Float](repeating: 0, count: n)
    for i in 0..<n { x[i] = ring[(anaPos + i) & (n - 1)] * anaWin[i] }
    var re = [Float](repeating: 0, count: half), im = [Float](repeating: 0, count: half)
    var pw = [Float](repeating: 0, count: half)
    re.withUnsafeMutableBufferPointer { rp in
      im.withUnsafeMutableBufferPointer { ip in
        var sc = DSPSplitComplex(realp: rp.baseAddress!, imagp: ip.baseAddress!)
        x.withUnsafeBufferPointer { xp in
          xp.baseAddress!.withMemoryRebound(to: DSPComplex.self, capacity: half) { vDSP_ctoz($0, 2, &sc, 1, vDSP_Length(half)) }
        }
        vDSP_fft_zrip(setup, &sc, 1, log2n, FFTDirection(FFT_FORWARD))
        vDSP_zvmags(&sc, 1, &pw, 1, vDSP_Length(half))   // |X|² (zrip's own ×2 scale)
      }
    }
    if anaFineCols > 0 { keep = pw }   // ★ 12-22 for the waterfall card's fine row (only while it is open)
    // zrip returns 2·X: |X/N|² = pw / (4 N²)
    let k = 1.0 / (4.0 * Double(n) * Double(n))
    let hzPerBin = sr / Double(n), third = pow(2.0, 1.0 / 3.0)
    return VibePowerModule.anaCentres.map { c in
      var b0 = max(1, Int(floor(c / third / hzPerBin))), b1 = min(half - 1, Int(ceil(c * third / hzPerBin)))
      if b1 < b0 { b1 = b0 }
      if b0 >= half { b0 = half - 1 }
      var p = 0.0
      for b in b0...b1 { p += Double(pw[b]) * k }
      return p > 0 ? 10 * log10(p) : -200
    }
  }

  @objc func setFmdxNrSnr(_ db: NSNumber) {
    let v = db.floatValue
    audioQ.async { [weak self] in self?.fxNrSnr = v }
  }
  private func fmdxNrRun(_ l: UnsafeMutablePointer<Float>, _ r: UnsafeMutablePointer<Float>, _ n: Int, _ sr: Int32, stereo: Bool) {
    guard fxNrOn, n > 0 else { return }
    /* ★★★ 12-12 TWO EARS RUN G — the web's TEF NR (vnr_side, kClientFx: the figure as is), never LINKED (Stuart 12-12: the
     *  linked NR at G's level was "more compressed, underwater" than the web). Aside (≥ 32 dB averaged = the server's
     *  kAutoAside) = strength 0: G's pass-through, the engine kept warm and the latency unchanged; the badge reads NR00. */
    if stereo {
      if fxGH == nil || fxGRate != sr { if let g = fxGH { vibe_fmg_destroy(g) }; fxGH = vibe_fmg_create(sr); fxGRate = sr }
      guard let g = fxGH else { return }
      if fxNrReset { fxNrReset = false; vibe_fmg_reset(g); if let h = fxNrH { vibe_voicenr_reset(h) } }
      let known = fxNrSnr >= 0
      let snr: Float = known ? fxNrSnr : Float.nan
      let aside = fxNrAuto && known && fxNrSnr >= 32
      let st: Float = aside ? 0 : fxNrStrength
      vibe_fmg_set(g, st, fxNrAuto ? 1 : 0, 0, 0, snr, 1)   // a TEF frame's values as the web gets them (gain 0, carrier 0, kBroadcast)
      let lv = vibe_fmg_process(g, l, r, Int32(n), st, fxNrAuto ? 1 : 0, snr)
      let now = ProcessInfo.processInfo.systemUptime
      if fxNrAuto && now - fxNrLiveAt >= 0.5 {
        fxNrLiveAt = now
        sendEvent(withName: "VibeFmdxNrState", body: ["live": Double(max(0, lv))])
      }
      return
    }
    if fxNrH == nil || fxNrRate != sr { if let h = fxNrH { vibe_voicenr_destroy(h) }; fxNrH = vibe_voicenr_create(sr); fxNrRate = sr }
    guard let h = fxNrH else { return }
    if fxNrReset { fxNrReset = false; vibe_voicenr_reset(h) }
    // ★ the AM-band music hint stays OFF — as on a VibeServer TEF's FM (amBroadcastMusic is AM-family only), so the NR on
    //   the two FM screens is the same NR
    vibe_voicenr_set_broadcast_hint(h, 0)
    vibe_voicenr_set_auto(h, fxNrAuto ? 1 : 0)
    if fxNrSnr >= 0 { vibe_voicenr_set_channel_snr(h, fxNrSnr) }
    /* ★★★ 12-12 THE WEB's TEF RULE (src/utils/fmdxNr.ts — Stuart on 627: Adaptive "isn't working … or it is overdoing it";
     *  VoiceNR's own curve kept NR15 on a 60 dBf local forever). Two ears: G's curve — VoiceNR::fmSdrFactor handed
     *  (snr − 3.1)/1.6 so its g is the figure itself (the web's kClientFx gSnr = snrDb), G's glide; unknown → the whole
     *  slider, as the web. Mono: autoFactor on the figure, as the web's vnr_process. And at full quieting (the averaged
     *  figure ≥ 32 dB = 40 dBf, the server's kAutoAside) Adaptive STANDS ASIDE: strength 0 = the audio untouched (the
     *  engine keeps running, so no latency jump and the noise estimate stays warm) and the badge reads NR00. */
    let known = fxNrSnr >= 0
    vibe_voicenr_set_fm_sdr(h, 0, Float.nan)   // mono: VoiceNR's own curve on the figure (the web's vnr_process)
    let aside = fxNrAuto && known && fxNrSnr >= 32
    vibe_voicenr_set_strength(h, aside ? 0 : fxNrStrength)
    vibe_voicenr_process(h, l, Int32(n)); memcpy(r, l, n * MemoryLayout<Float>.size)   // mono (two ears: G, above)
    let now = ProcessInfo.processInfo.systemUptime
    if fxNrAuto && now - fxNrLiveAt >= 0.5 {
      fxNrLiveAt = now
      sendEvent(withName: "VibeFmdxNrState", body: ["live": Double(vibe_voicenr_strength_in_use(h))])
    }
  }

  /** Called from JS on app-foreground: instant zombie check instead of
   *  waiting for the next watchdog tick. */
  @objc func revive() {
    DispatchQueue.main.async { [weak self] in
      self?.reviveIfDead(staleAfter: 3)
    }
  }

  /** Seconds since the last audio packet — or −1 when the native engine does not
   *  own this backend's audio and therefore cannot vouch for the session.
   *
   *  JS uses this to sequence spectrum reopens AFTER audio has confirmed the
   *  session is alive (UberSDRClient._awaitAudioAlive). connect() has always given
   *  audio a 1s head start for exactly this reason; the background recovery paths
   *  did not, and would reopen the spectrum into a session the server had reaped —
   *  a socket that connects, receives nothing, and never retries. */
  @objc func audioStaleness(_ resolve: @escaping RCTPromiseResolveBlock,
                            reject: @escaping RCTPromiseRejectBlock) {
    // Same exclusions as reviveIfDead: OWRX/Kiwi push external PCM and a shared
    // FM-DX tuner runs its own WS, so there is no native liveness to report.
    guard isRunning, !externalAudio, !fmdxAudio, !dataSaverDisconnected else {
      resolve(-1.0)
      return
    }
    resolve(Date().timeIntervalSince(lastPacketAt))
  }

  // MARK: - B19 perf overlay

  /* ★★ B19 PERF OVERLAY (src/constants/perfOverlay.ts — this build only, Stuart 2026-10-02): this process's CPU %,
   *  its memory footprint and the main-thread frame clock, so the tilt light can be judged by toggling MOTION
   *  EFFECTS and watching the figures. Called once a second by the overlay.
   *  ★ GPU: iOS has no public per-app GPU-utilisation API, so none is reported (no invented number). The frame
   *    figures are a CADisplayLink on the MAIN run loop: a long interval = the main thread missed a vsync.
   *  ★ The display link runs only while the overlay is asking — it stops itself 3 s after the last call. */
  private var perfLink: CADisplayLink?
  private var perfLastTs: CFTimeInterval = 0
  private var perfIntervals: [Double] = []
  private var perfLastAsk: CFTimeInterval = 0

  @objc private func perfTick(_ link: CADisplayLink) {
    if perfLastTs > 0 { perfIntervals.append((link.timestamp - perfLastTs) * 1000.0) }
    if perfIntervals.count > 240 { perfIntervals.removeFirst(perfIntervals.count - 240) }
    perfLastTs = link.timestamp
    if CACurrentMediaTime() - perfLastAsk > 3 {
      link.invalidate(); perfLink = nil; perfLastTs = 0; perfIntervals.removeAll()
    }
  }

  @objc func perfStats(_ resolve: @escaping RCTPromiseResolveBlock,
                       reject: @escaping RCTPromiseRejectBlock) {
    DispatchQueue.main.async {
      self.perfLastAsk = CACurrentMediaTime()
      if self.perfLink == nil {
        let l = CADisplayLink(target: self, selector: #selector(self.perfTick(_:)))
        l.add(to: .main, forMode: .common)
        self.perfLink = l
      }
      let xs = self.perfIntervals
      self.perfIntervals.removeAll()
      var fps = 0.0, p50 = 0.0, p90 = 0.0
      if !xs.isEmpty {
        let sorted = xs.sorted()
        let total = xs.reduce(0, +)
        fps = total > 0 ? Double(xs.count) * 1000.0 / total : 0
        p50 = sorted[sorted.count / 2]
        p90 = sorted[min(sorted.count - 1, (sorted.count * 9) / 10)]
      }
      resolve(["cpuPct": VibePowerModule.processCpuPct(),
               "footprintMB": VibePowerModule.footprintMB(),
               "uiFps": fps, "uiP50Ms": p50, "uiP90Ms": p90])
    }
  }

  /** Sum of every thread's cpu_usage (100 % = one core) — what Xcode's CPU gauge shows. */
  private static func processCpuPct() -> Double {
    var threads: thread_act_array_t?
    var count: mach_msg_type_number_t = 0
    guard task_threads(mach_task_self_, &threads, &count) == KERN_SUCCESS, let list = threads else { return 0 }
    var total = 0.0
    for i in 0..<Int(count) {
      var info = thread_basic_info()
      var n = mach_msg_type_number_t(MemoryLayout<thread_basic_info>.size / MemoryLayout<integer_t>.size)
      let kr = withUnsafeMutablePointer(to: &info) {
        $0.withMemoryRebound(to: integer_t.self, capacity: Int(n)) {
          thread_info(list[i], thread_flavor_t(THREAD_BASIC_INFO), $0, &n)
        }
      }
      if kr == KERN_SUCCESS && (info.flags & TH_FLAGS_IDLE) == 0 {
        total += Double(info.cpu_usage) / Double(TH_USAGE_SCALE) * 100.0
      }
      mach_port_deallocate(mach_task_self_, list[i])
    }
    vm_deallocate(mach_task_self_, vm_address_t(UInt(bitPattern: list)),
                  vm_size_t(Int(count) * MemoryLayout<thread_t>.stride))
    return total
  }

  /** phys_footprint, MB — the figure Xcode's memory gauge and Activity Monitor show. */
  private static func footprintMB() -> Double {
    var info = task_vm_info_data_t()
    var n = mach_msg_type_number_t(MemoryLayout<task_vm_info_data_t>.size / MemoryLayout<integer_t>.size)
    let kr = withUnsafeMutablePointer(to: &info) {
      $0.withMemoryRebound(to: integer_t.self, capacity: Int(n)) {
        task_info(mach_task_self_, task_flavor_t(TASK_VM_INFO), $0, &n)
      }
    }
    return kr == KERN_SUCCESS ? Double(info.phys_footprint) / 1_048_576.0 : 0
  }

  // MARK: - Watchdog

  private func startHealthTimer() {
    healthTimer?.invalidate()
    let t = Timer(timeInterval: 4.0, repeats: true) { [weak self] _ in
      self?.reviveIfDead(staleAfter: 8)
    }
    RunLoop.main.add(t, forMode: .common)
    healthTimer = t
  }

  // MARK: - Self-heal (received vs played — see the note on `heal`)

  /// audioQ: a completion of a buffer scheduled under generation `gen`.
  private func notePlayed(_ frames: Int64, gen: Int64) {
    healLock.lock(); if gen == healGen { healPlayed &+= frames }; healLock.unlock()
  }

  private func startHealTimer() {
    healTimer?.invalidate()
    heal.reset()
    // .common, like the watchdog: default-mode timers stop while a list is being scrolled.
    let t = Timer(timeInterval: 1.0, repeats: true) { [weak self] _ in self?.healTick() }
    RunLoop.main.add(t, forMode: .common)
    healTimer = t
  }

  /// ★★★ A PAUSE THE CALLER KNOWS ABOUT IS NOT A STALL. JS calls this at every DAB transition
  ///     (entering/leaving DAB, changing block, picking a service): frames arrive for seconds while
  ///     the server acquires the multiplex and primes the decoder, and nothing plays. Judged as a
  ///     fault, the heal rebuilt the pipeline and then reopened the socket in the middle of the
  ///     acquisition — DAB stopped working on the Sony Lite (Stuart, 2026-09-29). The web client
  ///     has always held (audio.holdHealing); the native heal never heard about DAB at all.
  ///     Hops to main: `heal` is only ever touched there (healTick). Extends, never shortens.
  /// ★★★ V12 QUIET — ADS-B and ISM LET GO OF THE AUDIO OUTPUT (Stuart, 2026-10-25: "I switch to the mac and VibeSDR
  ///     pulls my Airpods over for silence"). Those modes send no audio (the server sends nothing on the audio socket),
  ///     but the engine kept running and Now Playing said playing — and route arbitration between Apple devices follows
  ///     exactly that. The web client's AudioPlayer.setQuiet (1f0b204a), here: the player and engine paused, the session
  ///     released (others notified), Now Playing paused, and every door that would start the output again — the
  ///     watchdog's revive, the self-heal, ensureRendering, an interruption's resume, a route change — stands down while
  ///     it holds. ★ The audio SOCKET stays open: with the spectrum socket it is how the server counts the listener
  ///     (the landing, the leave grace). Leaving quiet restarts the output and gives the server's audio 8 s before the
  ///     watchdog judges it. Idempotent; main thread.
  private var quiet = false
  @objc func setQuiet(_ on: Bool) {
    DispatchQueue.main.async { [weak self] in
      guard let self, self.quiet != on else { return }
      self.quiet = on
      self.notePath(on ? "quiet: output released (a mode with nothing to hear)" : "quiet: output back")
      if on {
        self.playerNode?.pause()
        self.audioEngine?.pause()
        if !self.fmdxAudio && !self.externalAudio {
          try? AVAudioSession.sharedInstance().setActive(false, options: .notifyOthersOnDeactivation)
        }
      } else {
        self.lastPacketAt = Date()
        try? AVAudioSession.sharedInstance().setActive(true)
        if let e = self.audioEngine {
          if !e.isRunning { do { try e.start() } catch { self.healRebuildPipeline() } }
        } else if self.isRunning {
          self.startEngine()
        }
        // ★ play() only on a RUNNING engine — on a stopped one it is an uncatchable Obj-C exception.
        if !self.isMuted, self.audioEngine?.isRunning == true { self.playerNode?.play() }
      }
      self.updateNowPlaying()
    }
  }

  // MARK: - V12 held session: "VibeSDR paused" (src/services/sessionHoldNotice.ts, docs/v12/BACKGROUND-DECODING.md, "The held session")
  //
  // ★★★ Stuart: "when the OS suspends the app we send a little notification to advise the user that due to lack of
  //     background audio playing the OS has suspended the app for powersaving, your session on the server is held for 3
  //     minutes". JS decides the words as the app goes to the background (a QUIET mode only); this posts them.
  // ★★★ NEVER WHILE AUDIO IS LIVE (Stuart: "if audio playing the app will happily stay all day in the background so
  //     nobody ever sees that notification"): a running engine that is not quiet — a closed squelch plays the server's
  //     gated silence, and that is exactly such a running engine — or the silent keep-alive running = no note.
  // ★ A local notification on a time trigger, added inside a background-task window so the add completes before iOS
  //   suspends us; the trigger then fires whether we are suspended or not. Cancelled (pending AND delivered) on return.
  // ★ No new dependency: UserNotifications is the system framework (no expo-notifications).

  /// Is anything keeping iOS from suspending us? Main thread.
  private var audioKeepsUsAwake: Bool {
    (!quiet && (audioEngine?.isRunning ?? false)) || vibeSilentAudioRunning()
  }

  @objc func scheduleHoldNotice(_ title: String, body: String, delayS: NSNumber, link: String) {
    DispatchQueue.main.async { [weak self] in
      guard let self else { return }
      if self.audioKeepsUsAwake {
        self.notePath("session hold: no note — audio is live, iOS keeps the app running")
        return
      }
      let app = UIApplication.shared
      var task: UIBackgroundTaskIdentifier = .invalid
      let finish = { if task != .invalid { app.endBackgroundTask(task); task = .invalid } }
      task = app.beginBackgroundTask(withName: "vibesdr.session-hold-notice") { finish() }
      let c = UNMutableNotificationContent()
      c.title = title
      c.body = body
      c.threadIdentifier = VibeHoldNotice.id
      c.userInfo = ["link": link]
      if #available(iOS 15.0, *) { c.interruptionLevel = .active }
      let trigger = UNTimeIntervalNotificationTrigger(timeInterval: max(1.0, delayS.doubleValue), repeats: false)
      let req = UNNotificationRequest(identifier: VibeHoldNotice.id, content: c, trigger: trigger)
      UNUserNotificationCenter.current().add(req) { err in
        DispatchQueue.main.async {
          self.notePath(err == nil ? "session hold: \"VibeSDR paused\" scheduled in \(delayS) s"
                                   : "session hold: note not scheduled — \(err!.localizedDescription)")
          finish()
        }
      }
    }
  }

  /// Back in the foreground (or the receiver closed): the note is moot — never shown late, never left on the screen.
  @objc func cancelHoldNotice() {
    let c = UNUserNotificationCenter.current()
    c.removePendingNotificationRequests(withIdentifiers: [VibeHoldNotice.id])
    c.removeDeliveredNotifications(withIdentifiers: [VibeHoldNotice.id])
    DispatchQueue.main.async { VibeHoldNotice.pendingLink = nil }
  }

  /// "granted" / "denied" / "undetermined".
  @objc func holdNoticeStatus(_ resolve: @escaping RCTPromiseResolveBlock, rejecter reject: @escaping RCTPromiseRejectBlock) {
    UNUserNotificationCenter.current().getNotificationSettings { s in
      switch s.authorizationStatus {
      case .authorized, .provisional, .ephemeral: resolve("granted")
      case .denied: resolve("denied")
      case .notDetermined: resolve("undetermined")
      @unknown default: resolve("unknown")
      }
    }
  }

  /// iOS's own prompt — JS asks only after saying why, in the app, the first time it matters.
  @objc func requestHoldNotice(_ resolve: @escaping RCTPromiseResolveBlock, rejecter reject: @escaping RCTPromiseRejectBlock) {
    UNUserNotificationCenter.current().requestAuthorization(options: [.alert, .sound]) { granted, _ in resolve(granted) }
  }

  /// The server a tap on the note should reopen when that tap LAUNCHED us (iOS had ended the suspended app) — read once.
  @objc func takeHoldNoticeLink(_ resolve: @escaping RCTPromiseResolveBlock, rejecter reject: @escaping RCTPromiseRejectBlock) {
    DispatchQueue.main.async {
      let l = VibeHoldNotice.pendingLink
      VibeHoldNotice.pendingLink = nil
      resolve(l)
    }
  }

  @objc func holdHealing(_ ms: NSNumber) {
    let seconds = max(0, ms.doubleValue) / 1000
    DispatchQueue.main.async { [weak self] in
      guard let self else { return }
      self.heal.hold(now: ProcessInfo.processInfo.systemUptime, seconds: seconds)
      NSLog("[VibePowerModule] self-heal held for %.1f s", seconds)
    }
  }

  /// Main thread, once a second.
  private func healTick() {
    healLock.lock(); let rx = healRx; let played = healPlayed; healLock.unlock()
    let expected = isRunning && !externalAudio && !fmdxAudio && !dataSaverDisconnected && !isMuted && !quiet
    let d = heal.tick(now: ProcessInfo.processInfo.systemUptime, rx: rx, played: played, expected: expected)
    guard d.action != .none else { return }
    let route = AVAudioSession.sharedInstance().currentRoute.outputs
      .map { $0.portType.rawValue }.joined(separator: "+")
    let counters = "rx=\(rx) played=\(played) pkts=\(packetCount) engine=\(audioEngine?.isRunning == true ? 1 : 0)"
                 + " player=\(playerNode?.isPlaying == true ? 1 : 0) route=[\(route)]"
    let what = d.action == .reopenSocket ? "reopening the audio socket"
                                         : "rebuilding engine + player + converter + decoder"
    let line = "SELF-HEAL #\(heal.repairs) \(d.state.rawValue): \(d.reason) — \(what) (attempt \(d.attempt)) · \(counters)"
    NSLog("[VibePowerModule] %@", line)
    VibeCrumbs.log("audio \(line)")
    notePath(line)
    switch d.action {
    case .rebuildPipeline: healRebuildPipeline()
    case .reopenSocket:    healReopenSocket()
    case .none:            break
    }
  }

  /// ★★ RUNG ONE: everything local, nothing on the wire — the same engine teardown/rebuild the
  ///    config-change handler does, plus the audioQ state that could be wedged with it.
  private func healRebuildPipeline() {
    let oldPlayer = playerNode, oldEngine = audioEngine
    playerNode = nil; audioEngine = nil; audioFormat = nil
    bumpHealGen()                    // BEFORE the stop — see healGen
    oldPlayer?.stop(); oldEngine?.stop()
    audioQ.async { [weak self] in
      guard let self else { return }
      self.destroyDecoder()
      self.converter = nil; self.converterInFmt = nil
      self.queuedSeconds = 0
      self.preRoll = 0; self.preRollBufs.removeAll(keepingCapacity: true)
    }
    try? AVAudioSession.sharedInstance().setActive(true)
    startEngine()
  }

  /// ★★ RUNG TWO: the socket. Same uuid — the server sees the same listener come back — and the
  ///    same reopen reviveIfDead does, without its staleness test (packets ARE arriving here).
  private func healReopenSocket() {
    lastPacketAt = Date()
    closeAudioWs()
    if let engine = audioEngine, !engine.isRunning {
      try? AVAudioSession.sharedInstance().setActive(true)
      try? engine.start()
    }
    // ★ play() only on a RUNNING engine — on a stopped one it raises an uncatchable Obj-C
    //   exception (memory watch_audio_playnode_crash).
    if !isMuted, audioEngine?.isRunning == true { playerNode?.play() }
    openAudioWs(baseUrl: currentBase, frequency: currentFreq, mode: currentMode, uuid: currentUuid)
  }

  // MARK: - System volume
  //
  // THE WATCH CONTROLS EXACTLY ONE KNOB: the iPhone's SYSTEM volume.
  //
  // The previous attempt drove an app-level gain (an AVAudioEngine scalar). Delivered
  // loudness is `appGain × systemVolume` — two independent knobs — and the watch could
  // only see and turn one of them. With the phone at 50% system volume the wrist meter
  // read FULL while delivering half loudness, and cranking it did nothing. The missing
  // piece was never control; it was READBACK of the knob that actually matters.
  //
  // So: app gain is not the watch's to touch, and the volume the wrist displays is the
  // volume the phone is really at — including changes it did not make.

  private var volumeObs: NSKeyValueObservation?
  /// Kept in the hierarchy for the life of the engine. Its slider is not settable
  /// until ~100ms after insertion, so it CANNOT be created on demand.
  private var volumeView: MPVolumeView?

  /// Observe the real system volume and forward every change to JS.
  ///
  /// KVO on `outputVolume` catches ALL of them — the hardware buttons, Control Centre,
  /// a Bluetooth headset's own volume rocker — not just the ones the watch asked for.
  /// That is the whole point: the wrist meter can then never disagree with the phone.
  ///
  /// Registered once and left alone. reviveIfDead() restarts the audio ENGINE, but the
  /// AVAudioSession singleton it observes outlives that, so re-registering per restart
  /// would only risk a double-observation.
  private func startVolumeObserver() {
    guard volumeObs == nil else { return }
    let session = AVAudioSession.sharedInstance()
    volumeObs = session.observe(\.outputVolume, options: [.new]) { [weak self] _, change in
      guard let self, let v = change.newValue else { return }
      self.sendEvent(withName: "VibeVolume", body: ["volume": Double(v)])
    }
    // Seed JS with the CURRENT volume — KVO only fires on change, so without this the
    // wrist would show a default until the user happened to touch something.
    sendEvent(withName: "VibeVolume", body: ["volume": Double(session.outputVolume)])
  }

  /// iOS has no public setter for system volume. The sanctioned route is MPVolumeView's
  /// own UISlider: setting it maps through to the active output route (including a
  /// Bluetooth headset's absolute volume) and, unlike other approaches, does NOT raise
  /// the system volume HUD over whatever the user is looking at.
  ///
  /// It must be IN the view hierarchy before first use and stay there — the slider is
  /// not settable for ~100ms after insertion, so an add-adjust-remove cycle per detent
  /// would silently drop the first change of every gesture.
  private func installVolumeView() {
    guard volumeView == nil else { return }
    let scene = UIApplication.shared.connectedScenes
      .compactMap { $0 as? UIWindowScene }
      .first(where: { $0.activationState == .foregroundActive })
      ?? UIApplication.shared.connectedScenes.compactMap { $0 as? UIWindowScene }.first
    guard let window = scene?.windows.first(where: { $0.isKeyWindow }) ?? scene?.windows.first else {
      return
    }
    // Offscreen rather than hidden: an `isHidden` MPVolumeView stops working.
    let v = MPVolumeView(frame: CGRect(x: -4000, y: -4000, width: 100, height: 30))
    v.alpha = 0.01
    v.isUserInteractionEnabled = false
    window.addSubview(v)
    volumeView = v
  }

  /// Set the iPhone's system volume (0…1).
  ///
  /// iOS quantises to 1/16 steps, so the value that lands is the SNAPPED one — and the
  /// KVO observer above then fires with that snapped truth, which is what gets echoed to
  /// the wrist. The watch predicts while the crown turns and adopts this on settle, so
  /// the two can differ for a moment and always converge on the phone's answer.
  @objc func setSystemVolume(_ v: NSNumber) {
    let target = Float(min(1, max(0, v.doubleValue)))
    DispatchQueue.main.async { [weak self] in
      guard let self else { return }
      self.installVolumeView()   // no-op after the first call
      guard let slider = self.volumeView?.subviews.compactMap({ $0 as? UISlider }).first else {
        NSLog("[VibePowerModule] setSystemVolume: no slider — MPVolumeView not ready")
        return
      }
      slider.value = target
      // Some routes ignore a bare `.value` assignment without the control event.
      slider.sendActions(for: .valueChanged)
    }
  }

  /// The phone's current system volume (0…1) — so the watch's first detent can be
  /// applied as a DELTA against the truth rather than against a guess.
  @objc func getSystemVolume(_ resolve: @escaping RCTPromiseResolveBlock,
                             reject: @escaping RCTPromiseRejectBlock) {
    resolve(Double(AVAudioSession.sharedInstance().outputVolume))
  }

  // MARK: - Network path monitoring
  //
  // The 8s staleness window is the right patience for a bumpy link, but it is
  // pure waiting when the OS already KNOWS the path changed underneath us — a
  // WiFi→cellular handover, or a cellular IP change on cell handover. Neither
  // produces a FIN or an RST: the old flow is simply gone, and every socket on it
  // is a zombie that will sit OPEN forever. NWPathMonitor turns that into an
  // event, which makes recovery near-instant instead of near-12-seconds.
  //
  // Cheap: a system callback, not a poll. Nothing here runs per-frame.
  private var pathMonitor: NWPathMonitor?
  private let pathQueue = DispatchQueue(label: "com.vibesdr.path", qos: .utility)
  private var sawFirstPath = false
  private var lastPathIface: NWInterface.InterfaceType?

  private func startPathMonitor() {
    guard pathMonitor == nil else { return }
    sawFirstPath  = false
    lastPathIface = nil
    let m = NWPathMonitor()
    m.pathUpdateHandler = { [weak self] path in
      guard let self, self.isRunning else { return }

      let iface = path.availableInterfaces.first(where: { path.usesInterfaceType($0.type) })?.type

      // The monitor always fires once on start with the CURRENT path. That is a
      // report, not a change — acting on it would revive a healthy socket at the
      // start of every session.
      guard self.sawFirstPath else {
        self.sawFirstPath  = true
        self.lastPathIface = iface
        return
      }

      let satisfied = path.status == .satisfied
      let changed   = iface != self.lastPathIface
      self.lastPathIface = iface

      // An unsatisfied path means there is nothing to reconnect TO yet — wait for
      // it to come back rather than burning a recovery attempt on dead air.
      guard satisfied, changed else { return }

      NSLog("[VibePowerModule] network path changed → %@ — treating sockets as suspect",
            String(describing: iface))
      DispatchQueue.main.async {
        // staleAfter: 0 — the path is gone, so don't spend the 8s window proving it.
        self.reviveIfDead(staleAfter: 0)
        // JS owns the spectrum WS and has the same zombie on the same dead flow.
        self.sendEvent(withName: "VibeNetworkPathChanged", body: nil)
      }
    }
    m.start(queue: pathQueue)
    pathMonitor = m
  }

  private func stopPathMonitor() {
    pathMonitor?.cancel()
    pathMonitor = nil
  }

  /// ★★★ HOW MANY TIMES THE WATCHDOG HAS REOPENED THIS SOCKET WITHOUT A SINGLE PACKET COMING BACK.
  ///     Reset by the first packet. An UberSDR server drops an audio socket whose session it has
  ///     never registered (POST /connection) — accepted at the handshake, closed in the same
  ///     breath — and reopening it can NEVER fix that: only re-registering can, and only JS can do
  ///     that. So the watchdog used to retry every 4 seconds for ever, silently, while the user sat
  ///     in front of a perfect waterfall with no sound (issue #20, the UberSDR-over-LAN case).
  /// ★★ THE RETRY THAT CANNOT WORK MUST ASK FOR HELP. Two dead reopens is the same threshold JS
  ///    already uses for the spectrum socket (REOPENS_BEFORE_RECHECK) — reached here in ~8s.
  private var deadRevives = 0
  private var lastStuckAt = Date.distantPast

  private func reviveIfDead(staleAfter: TimeInterval) {
    // externalAudio (OWRX/Kiwi) has NO native WS to revive — the socket + decode
    // live in JS, which drives its own resume. Reviving here would (re)open a
    // UberSDR audio WS to the stale currentBase = UberSDR audio under the OWRX
    // stream. Only the native Opus engine (startAudioEngine) is the watchdog's.
    guard isRunning, !externalAudio, !fmdxAudio, !dataSaverDisconnected, !quiet else { return }  // FM-DX / data saver own their own WS; quiet = nothing is sent
    let stale  = Date().timeIntervalSince(lastPacketAt)
    // Packet staleness stays the PRIMARY zombie detector — the regression is
    // "state says alive, frames stop", so wsReady/.running is only a secondary cue.
    let wsDead = wsUsingNW ? !wsReady : (wsTask?.state != .running)
    guard stale > staleAfter || wsDead else { return }
    NSLog("[VibePowerModule] watchdog: stale=%.1fs wsDead=%d — reviving audio WS",
          stale, wsDead ? 1 : 0)
    lastPacketAt = Date() // debounce — one revive attempt per window
    // ★ Counted BEFORE the reopen, so the first attempt is 1 and the ask for help lands on the
    //   second failure rather than the third.
    deadRevives += 1
    // ★★★ ASK ON THE FIRST FAILED REOPEN, NOT THE SECOND. A socket the server accepts and drops in
    //     the same breath is not a flaky link — it is a refusal, and no number of reopens will
    //     change the server's mind. At two, the listener sat in silence for sixteen seconds before
    //     anything tried the one cure that works (measured on the device, 19:03:15 → 19:03:31).
    // ★★ Re-registering is cheap and idempotent — one small POST — so the cost of being early is
    //    nothing, and the cost of being late is the whole point of the feature.
    // ★ The 15 s throttle still stops a genuinely unreachable server from being asked repeatedly.
    if deadRevives >= 1 && Date().timeIntervalSince(lastStuckAt) > 15 {
      lastStuckAt = Date()
      notePath("audio STUCK — \(deadRevives) reopens, no packets")
      NSLog("[VibePowerModule] audio stuck after %d reopens — asking JS to re-register", deadRevives)
      sendEvent(withName: "VibeAudioStuck", body: ["reopens": deadRevives])
    }
    closeAudioWs()
    if let engine = audioEngine, !engine.isRunning {
      try? AVAudioSession.sharedInstance().setActive(true)
      try? engine.start()
      // ★ Guarded: play() on an engine that did not start is an uncatchable Obj-C exception.
      if !isMuted, engine.isRunning { playerNode?.play() }
    }
    // SAME uuid — decoders + spectrum WS are keyed to it server-side.
    openAudioWs(baseUrl: currentBase, frequency: currentFreq,
                mode: currentMode, uuid: currentUuid)
  }

  /* ★★★ ADOPT THE SERVER'S DIAL — A CACHE UPDATE, NOT A CONTROL ACTION.
   *
   *  The ONLY non-user-action writer of `currentFreq`, and a pure copy. It used to be written solely
   *  by our own sendTuneCommand, so when anyone else moved a shared dial our value went stale — and
   *  every reconnect and engine restart then re-imposed it.
   *
   *  ★★★ FED BY JS, NOT BY OUR OWN SOCKET. The server sends `config` to SPECTRUM clients only
   *      (`for (auto& c : allSpecClients()) sendConfig(c)` in local_sdr_shim.cpp); this module owns
   *      the AUDIO socket, which never receives one. Parsing our own frames for it would be a
   *      handler that can never fire.
   *  ★★ A STALE CACHE IS NOW HARMLESS, which is what makes JS-fed enough: nothing but a user action
   *     transmits, so the worst a stale copy does is mislabel the lock screen until the next config.
   *     That is why the spectrum socket sleeping in the background no longer costs us the dial.
   *  ★ IT MUST NOT TRANSMIT. Adopting then confirming would make us an owner again — two owners
   *    ping-ponged the Pi 2's dial 96.5 ↔ 96.1 three times a second with nobody touching a device.
   *  ★ Mirror of VibeStreamService.noteServerFreq() — one rule, two readers. */
  @objc func noteServerFreq(_ frequency: Int, mode: String) {
    onMain {
      var changed = false
      if frequency > 0 && frequency != self.currentFreq { self.currentFreq = frequency; changed = true }
      if !mode.isEmpty && mode != self.currentMode { self.currentMode = mode; changed = true }
      guard changed else { return }
      // Stale VTS strings belong to the old dial — fall back to "freq · mode" until JS refills.
      self.npTitleOverride = nil; self.npArtistOverride = nil
      self.updateNowPlaying()
    }
  }

  @objc func sendTuneCommand(_ frequency: Int, mode: String) {
    currentFreq = frequency
    currentMode = mode
    DispatchQueue.main.async { [weak self] in
      guard let self else { return }
      self.pendingTune = (frequency, mode)
      let since = Date().timeIntervalSince(self.lastTuneSentAt)
      if since >= 0.08 {
        self.flushPendingTune()
      } else if self.tuneTimer == nil {
        let t = Timer(timeInterval: 0.08 - since, repeats: false) { [weak self] _ in
          self?.tuneTimer = nil
          self?.flushPendingTune()
        }
        RunLoop.main.add(t, forMode: .common)
        self.tuneTimer = t
      }
      self.updateNowPlaying()
    }
  }

  private func flushPendingTune() {
    guard let t = pendingTune else { return }
    pendingTune = nil
    lastTuneSentAt = Date()
    // ★ 12-18 TEST HOOK (Stuart's zoomed-out lost tune): every tune said in the system log — `log show --predicate
    //   'eventMessage CONTAINS "[VibeTune]"'` — with whether the socket could take it (sendWsTextRaw drops it otherwise).
    let ready = wsUsingNW ? (wsConn != nil && wsReady) : (wsTask?.state == .running)
    NSLog("[VibeTune] send %d %@ ready=%d nw=%d", t.freq, t.mode, ready ? 1 : 0, wsUsingNW ? 1 : 0)
    sendWsJson(["type": "tune", "frequency": t.freq, "mode": t.mode])
    // Drop queued (pre-tune) audio so what you HEAR snaps to the new
    // frequency — fine-tuning SSB through a stale backlog is impossible.
    audioQ.async { [weak self] in
      guard let self else { return }
      /* ★★★ ONLY FLUSH A BACKLOG THAT IS ACTUALLY STALE. This fired at 0.15 s, and the queue sits
       *     comfortably above that in normal running (the upper bound is 0.4 s) — so a stop/play,
       *     which DISCARDS SCHEDULED BUFFERS and is audible, happened on essentially EVERY TUNE,
       *     and on every step of a sweep. Stuart: "the stutter seems to happen around a tuning
       *     event", and "the app sweep tunes slower than the web browser too".
       *  ★★ THE FLUSH ITSELF IS RIGHT and stays — "fine-tuning SSB through a stale backlog is
       *     impossible" is exactly true, and it is why this exists. What was wrong is the
       *     threshold: it has to mean "you would hear the OLD frequency for a noticeable moment",
       *     not "there is a normal amount of audio queued".
       *  ★ 0.35 s is under the 0.4 s bound, so a genuine pile-up after a delivery burst is still
       *    cut, while an ordinary queue is left alone and the tune stays seamless. */
      /* ★ Scales with liveEdgeCap: under DRM the queue legitimately sits deeper, and a fixed
       *  0.35 would flush it on EVERY tune — the very stop/play this threshold was raised to
       *  avoid. Stays 0.05 s under the bound, as it was. */
      // ★★ 12-22 on the Mac's spatial output, the renderer's own queue (its completions run late under load — a stale count
      //    here flushed audio on tunes that had no backlog)
      let qNow = (self.playerNode as? VibeSpatialPlayerNode)?.aheadSeconds() ?? self.queuedSeconds
      if qNow > self.capNow - 0.05 {
        self.queuedSeconds = 0
        self.bumpHealGen()          // the stop below discards buffers; their completions are not "played"
        // ★ Re-arm the cushion. A flush leaves playback hard against the live edge, which is
        //   exactly the state the pre-roll exists to avoid — without this, the first gap after
        //   any tune would underrun again. See scheduleOut.
        self.preRoll = 0
        self.preRollBufs.removeAll(keepingCapacity: true)
        self.upmixer?.reset()   // ★ 12-22 the old station's tail out of SPATIAL SOUND too
        self.h6?.reset(); self.folder?.reset(); self.foldLim.reset()
        let player = self.playerNode
        DispatchQueue.main.async {
          player?.stop()  // discards scheduled buffers
          if !self.isMuted { player?.play() }
        }
      }
    }
  }

  @objc func sendBandwidth(_ low: Int, high: Int) {
    sendWsJson(["type": "tune", "bandwidthLow": low, "bandwidthHigh": high])
  }

  // MARK: - Client noise DSP control

  @objc func setNrMode(_ mode: String) {
    audioQ.async { [weak self] in
      guard let self else { return }
      self.nrModeStr = mode
      // Fresh start on every (re)engage
      if let h = self.nrH { vibe_voicenr_reset(h) }
    }
  }

  /** ★★ The NR's MODE + BAND hint: AM family inside an AM broadcast band → the NR eases off on music (vibe_bands.h). */
  @objc func setNrContext(_ hz: NSNumber, mode: String, lat: NSNumber, lon: NSNumber, havePos: Bool) {
    let on = vibe_nr_broadcast_music(hz.doubleValue, mode, lat.doubleValue, lon.doubleValue, havePos ? 1 : 0) != 0
    audioQ.async { [weak self] in self?.nrMusic = on }
  }

  @objc func setNoiseBlanker(_ on: Bool) {
    audioQ.async { [weak self] in
      guard let self else { return }
      self.nbOn = on
      if let h = self.nbH { vibe_audionb_reset(h) }
    }
  }

  /** Auto notch on/off for network backends (routed here by JS for
   *  UberSDR/OWRX/Kiwi; local/RTL-TCP are handled by the shim). */
  @objc func setNotch(_ on: Bool) {
    audioQ.async { [weak self] in
      guard let self else { return }
      self.notchOn = on
      if !on { for nf in self.notch { nf.reset() } }
    }
  }

  // ── Binaural tuning (V12) — see binauralH. All seven only store atomics in the C++ object. ──
  @objc func setBinaural(_ on: Bool) { vibe_binaural_set_enabled(binauralH, on ? 1 : 0) }
  @objc func setBinauralSource(_ source: NSNumber, deadHz: NSNumber, fullHz: NSNumber) {
    vibe_binaural_set_source(binauralH, source.int32Value, deadHz.floatValue, fullHz.floatValue)
  }
  @objc func setBinauralOffset(_ hz: NSNumber, valid: Bool) {
    vibe_binaural_set_offset(binauralH, hz.floatValue, valid ? 1 : 0)
  }
  @objc func setBinauralStereo(_ hint: NSNumber) { vibe_binaural_set_stereo(binauralH, hint.int32Value) }
  @objc func setBinauralDial(_ hz: NSNumber) { vibe_binaural_set_dial(binauralH, hz.doubleValue) }
  /// The waterfall's coarse SSB cue: the voice's carrier, ABSOLUTE Hz (binauralOffset.ts ssbCoarseCarrier).
  @objc func setBinauralSsbHint(_ carrierHz: NSNumber, valid: Bool) {
    vibe_binaural_set_ssb_hint(binauralH, carrierHz.doubleValue, valid ? 1 : 0)
  }
  /// A SECOND voice the waterfall sees in the passband, ABSOLUTE Hz — native then places each by its own frequency
  /// instead of leaning the whole sound toward one (Stuart on 483: "in between 2 signals").
  @objc func setBinauralSsbHint2(_ carrierHz: NSNumber, valid: Bool) {
    vibe_binaural_set_ssb_hint2(binauralH, carrierHz.doubleValue, valid ? 1 : 0)
  }
  /// GUIDE (kind 0) or SPREAD with its map (1 USB, 2 LSB, 3/4 CW) and the default SSB passband's edges.
  @objc func setBinauralSpread(_ kind: NSNumber, edgeLoHz: NSNumber, edgeHiHz: NSNumber) {
    vibe_binaural_set_spread(binauralH, kind.int32Value, edgeLoHz.floatValue, edgeHiHz.floatValue)
  }

  /// ★★★ THE SCANNER'S SSB PROBE (Stuart 12-21): the binaural engine's SSB estimator, run for the scanner while Binaural
  /// Tuning is off — fed a COPY of the audio (never changes what is heard). sideband +1 USB, −1 LSB, 0 off; the dial
  /// with it (a scanner nudge moves the held answer by the same amount).
  private var ssbProbeOn = false
  @objc func setSsbProbe(_ sideband: NSNumber, dialHz: NSNumber) {
    ssbProbeOn = sideband.intValue != 0
    vibe_binaural_set_ssb_probe(binauralH, sideband.int32Value, dialHz.doubleValue)
  }
  /// [ok, hz, estimates, accepted]: ok 1 + hz when the probe has an answer it trusts (+ = the signal is ABOVE the dial →
  /// tune up); estimates / accepted = the engine's running counts (vibe_binaural_stats 6, 7) — the scanner's TUNING CHECK
  /// line shows them, so "no audio reaching it" and "hearing it but not sure" can be told apart.
  @objc func ssbProbeSync() -> NSArray {
    var hz: Float = 0
    let ok = vibe_binaural_ssb_probe(binauralH, &hz) != 0 && hz.isFinite
    var b = [Float](repeating: 0, count: 13)
    _ = vibe_binaural_stats(binauralH, &b, 13)
    return [ok ? 1 : 0, ok ? Double(hz) : 0, Double(b[6]), Double(b[7])]
  }

  /** Client-side audio squelch gate (network, e.g. Kiwi). JS opens/closes it
   *  from the S-meter level vs the threshold. open=true is the default. */
  @objc func setSquelchOpen(_ open: Bool) {
    audioQ.async { [weak self] in self?.squelchOpen = open }
  }

  /** Forward a raw JSON command over the native audio WS (set_dsp,
   *  set_dsp_params, get_dsp_filters, set_audio_gate, set_squelch — these
   *  are AUDIO-WS message types; the spectrum WS doesn't know them). */
  @objc func sendAudioCommand(_ json: String) {
    sendWsText(json)
  }

  /** audioQ-only. Applies NB → NR to the mono packet-rate feed, in place (vibedsp/voice_clean). */
  private func dspProcessMono(_ samples: inout [Float], sr: Int32) {
    if nrH == nil { nrH = vibe_voicenr_create(sr); nbH = vibe_audionb_create(sr); dspRate = sr
                    vibe_voicenr_set_strength(nrH, clientNrStrength) }
    else if dspRate != sr {
      dspRate = sr
      vibe_voicenr_configure(nrH, sr); vibe_audionb_configure(nbH, sr)
      vibe_voicenr_set_strength(nrH, clientNrStrength)
    }
    let n = Int32(samples.count)
    guard n > 0 else { return }
    samples.withUnsafeMutableBufferPointer { buf in
      guard let p = buf.baseAddress else { return }
      if nbOn { vibe_audionb_process(nbH, p, n) }
      if nrModeStr != "off" { vibe_voicenr_set_broadcast_hint(nrH, nrMusic ? 1 : 0); vibe_voicenr_process(nrH, p, n) }
    }
  }

  @objc func setStep(_ hz: Int) {
    currentStep = hz
  }

  @objc func setMediaSkipMode(_ mode: String) {
    skipMode = mode
  }

  @objc func setMediaSkipEnabled(_ enabled: Bool) {
    onMain {
      guard self.skipAllowed != enabled else { return }
      self.skipAllowed = enabled
      let cc = MPRemoteCommandCenter.shared()
      cc.nextTrackCommand.isEnabled     = !self.fmdxAudio && enabled
      cc.previousTrackCommand.isEnabled = !self.fmdxAudio && enabled
      // Re-composite: the artwork says WHY the skip buttons are gone. ★ Only over a live session —
      // the unmount push must not resurrect a card for a session that has ended.
      if self.audioIsLive { self.updateNowPlaying() }
    }
  }

  /// Car browse tree (bookmarks + band plan) pushed from JS. Cached here for the
  /// CarPlay scene (CPListTemplate) — inert until the CarPlay-audio entitlement
  /// and App Store/TestFlight distribution are in place. See VibeCarPlay.swift.
  @objc func setBrowseItems(_ json: String) {
    VibeCarPlayData.shared.payloadJSON = json
    VibeVoice.setBrowse(json)   // persist for Siri entity resolution (incl. cold)
  }

  // ── Siri voice control ───────────────────────────────────────────────────

  /// JS pushes the default-instance name ('' = none) so the Siri intent can
  /// auto-connect (or tell the user to set a default). Persisted in VibeVoice.
  @objc func setDefaultInstance(_ name: String) { VibeVoice.setDefaultInstance(name) }

  /// JS pushes whether the SDR is connected (app open + live), so the intent can
  /// emit the command now vs stash it for a cold launch.
  @objc func setVoiceConnected(_ connected: Bool) { VibeVoice.setConnected(connected) }

  /// Cold-launch: JS reads the spoken query the intent stashed, once connected.
  @objc func getPendingVoiceQuery(_ resolve: @escaping RCTPromiseResolveBlock,
                                  rejecter _: @escaping RCTPromiseRejectBlock) {
    resolve(VibeVoice.takePending())
  }

  /// The last uncaught ObjC exception, or nil. Local only — see VibeCrashLog.
  @objc func getNativeCrash(_ resolve: @escaping RCTPromiseResolveBlock,
                            rejecter _: @escaping RCTPromiseRejectBlock) {
    resolve(VibeCrashLog.take())
  }

  @objc func clearNativeCrash() { VibeCrashLog.clear() }

  /// Device identifiers for the diagnostics report. No name, no account, no location.
  @objc func getDeviceInfo(_ resolve: @escaping RCTPromiseResolveBlock,
                           rejecter _: @escaping RCTPromiseRejectBlock) {
    resolve([
      "model": VibeCrashLog.hardwareModel(),
      "os": UIDevice.current.systemVersion,
      "systemName": UIDevice.current.systemName,
      // ★★ Which build, exactly (2026-10-07) — the report's header named only "11.0", so builds without
      //    newer report sections could not be told apart. CFBundleVersion is the build number.
      "versionName": Bundle.main.infoDictionary?["CFBundleShortVersionString"] as? String ?? "",
      "versionCode": Bundle.main.infoDictionary?["CFBundleVersion"] as? String ?? "",
      "packageId": Bundle.main.bundleIdentifier ?? "",
    ])
  }

  /// Bridge the Siri intent (which runs separately) to JS via a notification.
  private func startVoiceObserver() {
    NotificationCenter.default.addObserver(
      forName: VibeVoice.note, object: nil, queue: .main
    ) { [weak self] n in
      guard let event = n.userInfo?["event"] as? String,
            let body = n.userInfo?["body"] as? [String: Any] else { return }
      self?.sendEvent(withName: event, body: body)
    }
  }

  @objc func setInstanceName(_ name: String) {
    instanceName = name
    DispatchQueue.main.async { self.updateNowPlaying() }
  }

  @objc func setMuted(_ muted: Bool) {
    // ★ Any explicit mute or unmute settles who muted us — see interruptMuted.
    interruptMuted = false
    isMuted = muted
    VibeDualAudio.primaryMuted = muted   // ★ V12 two servers: ⏸ pauses BOTH — the second voice follows this one
    sendEvent(withName: "VibeMuted", body: ["muted": muted])
    // FM-DX power-saving pause: STOP the MP3 audio stream + release the audio
    // route so it isn't draining battery/network in the background (AirPods out /
    // Bluetooth off). ▶ reopens FM-DX's OWN audio WS + engine — the earlier bug
    // was that pause routed through the UberSDR data-saver path whose resume event
    // only the SDR screen handles, so FM-DX audio never came back. The lightweight
    // /text control WS (JS) is left alone (it self-suspends in the background).
    if fmdxAudio {
      DispatchQueue.main.async {
        if muted {
          self.closeFmdxWs()
          self.playerNode?.stop(); (self.playerNode as? VibeSpatialPlayerNode)?.halt(); self.audioEngine?.stop()
        } else {
          try? AVAudioSession.sharedInstance().setActive(true)
          self.startEngine()
          self.openFmdxWs()
        }
        self.updateNowPlaying()
      }
      return
    }
    // OWRX/Kiwi (external): tuning + WS live in JS, and an OWRX reconnect RESETS
    // the server to its default profile — so we deliberately do NOT offer a
    // play-to-reconnect card here. PAUSE fully releases the media controls
    // (stopExternalAudio → stopEngine clears the now-playing card); JS closes its
    // WS on the VibeMuted event and shows an in-app reconnect prompt instead, so
    // reconnection (and the profile reset) is always a deliberate user action.
    if externalAudio {
      switch externalPauseMode {
      case "resume":
        // Local / RTL-TCP: no server to disconnect. The shim keeps running and
        // pushExternalPcm drops samples while muted, so mute in place and keep the
        // media card (▶ resumes). We must actually pause()/play() the player node:
        // if we only gate the buffers, iOS still sees a "playing" node and springs
        // the lock-screen button back to ▶. updateNowPlaying() reads isMuted so the
        // card reflects the paused state.
        DispatchQueue.main.async {
          if muted { self.playerNode?.pause() }
          else {
            // ★ The session may have been taken by another app while we were muted (that is what
            //   muted us) — reclaim it, exactly as the FM-DX branch above does.
            try? AVAudioSession.sharedInstance().setActive(true)
            try? self.audioEngine?.start(); self.playerNode?.play()
            /* ★★★ AND CHECK THERE IS STILL SOMETHING TO PLAY. A mute-in-place keeps the SOCKET, and
             *  the mute is exactly when iOS suspends us and the server drops it — so unmuting a
             *  player whose stream died is silence for ever (the DAB fault, see laWanted). Only the
             *  native local pump has a socket to check; the OWRX/Kiwi sockets are JS's. */
            self.checkLocalAudioAlive(why: "unmute")
          }
          self.updateNowPlaying()
        }
      case "reconnect":
        // Kiwi: behave like UberSDR — pause disconnects but keeps the card, play
        // reconnects. JS closes/reopens the Kiwi WS off the VibeDataSaver* events.
        DispatchQueue.main.async {
          if muted { self.disconnectForPause() }
          else if self.dataSaverDisconnected { self.resumeFromDataSaver() }
        }
      default:  // "release" — OWRX: pause drops the card; reconnect is manual in-app.
        if muted { DispatchQueue.main.async { self.stopExternalAudio() } }
      }
      return
    }
    // Pause = disconnect, Play = reconnect. The server drops the session almost
    // immediately on suspend anyway, and reconnecting is near-instant, so there's
    // no point keeping a muted-but-streaming state — we just disconnect cleanly
    // and show a "Disconnected" card with a working ▶ button.
    DispatchQueue.main.async {
      if muted {
        /* ★★ beta93 A RECORDING KEEPS THE STREAM (Stuart 11-24: a 90 s recording on the XCover came out 5 s long — APRS
         *  had muted, and pause = disconnect closed the audio WS under the recorder). Paused while recording: the speaker
         *  is silent (isMuted — deliver() skips it) and the recorder keeps writing, as it was built to. */
        if self.recArmed { return }
        self.disconnectForPause()
      } else if self.dataSaverDisconnected {
        self.resumeFromDataSaver()
      }
    }
  }

  private func disconnectForPause() {
    guard !dataSaverDisconnected else { return }
    dataSaverDisconnected = true
    healthTimer?.invalidate(); healthTimer = nil
    closeAudioWs()
    isRunning = false
    playerNode?.stop(); (playerNode as? VibeSpatialPlayerNode)?.halt(); audioEngine?.stop()   // releases the audio route (AirPods)
    // KEEP the media session + remote commands so ▶ reconnects; show it as a
    // clearly "Disconnected" card (handled in updateNowPlaying / refreshArtwork).
    DispatchQueue.main.async {
      self.updateNowPlaying()
      MPNowPlayingInfoCenter.default().playbackState = .paused
    }
    sendEvent(withName: "VibeDataSaverDisconnect", body: [:])
  }

  private func resumeFromDataSaver() {
    guard dataSaverDisconnected else { return }
    // Don't reopen the old session here — a partial reopen lands in a broken
    // half-state (frozen waterfall/zoom, no audio). Hand off to JS, which does a
    // full from-scratch reconnect (new uuid → fresh startAudioEngine, which
    // clears our data-saver state). The flag stays set until then so the
    // watchdog won't revive the stale socket.
    sendEvent(withName: "VibeDataSaverResume", body: [:])
  }

  /// JS calls this when a reconnect attempt fails (server full / rate-limited) so
  /// the lock-screen card tells the user to open the app.
  @objc func setReconnectFailed(_ failed: Bool) {
    reconnectFailed = failed
    if failed { dataSaverDisconnected = false }
    DispatchQueue.main.async { self.updateNowPlaying() }
  }

  @objc func setVolume(_ volume: Double) {
    playerNode?.volume = Float(max(0, min(1, volume)))
  }

  // MARK: - Mac output gain (VOLUME + MUTE, the iPad app on a Mac only)
  //
  // ★★★ ON A MAC THE iPAD APP HAS NO VOLUME OF ITS OWN. macOS gives the app no per-app slider, and
  //     the system volume is everybody's — so the AUDIO popup draws a VOLUME fader and a MUTE key
  //     there (src/services/macAudio.ts), and this is what they turn. ON A MAC ONLY: on an iPhone or
  //     iPad a second volume beside the system one, left low and forgotten, reads as a broken app
  //     (Stuart). So the gain is forced to unity anywhere else, whatever JS sends.
  // ★★ ONE KNOB COVERS EVERY BACKEND. All three ways audio enters — the UberSDR opus socket
  //    (handlePacket), the external PCM/Opus feed (OWRX, Kiwi, VibeServer, the local dongle,
  //    rtl_tcp, SpyServer, DAB — playExternalBuffer) and FM-DX's MP3 (playFmdxPcm) — end in
  //    scheduleOut(), which plays ONLY on `playerNode`, wired to `audioEngine.mainMixerNode` in
  //    startEngine(). So the gain is the main mixer's outputVolume: instant (no queued buffers to
  //    play out at the old level), and MUTE is gain 0 with nothing torn down, so unmute is instant.
  // ★ AFTER the recorder: writeRecording() is handed the buffer before scheduleOut, so a recording
  //   is PRE-volume — turning the Mac down, or muting it, does not quieten what is being saved.
  // ★ Kept here, not on the engine: the engine is rebuilt (route change, self-heal, every backend
  //   switch) and startEngine() re-applies it to each new one.
  // ★ Unrelated to setMuted / isMuted: that is the PAUSE (lock-screen ▶ / interruptions), which
  //   disconnects or stops the player. This never stops anything.
  private var macOutputGain: Float = 1
  private static let runsOnMac: Bool =
    ProcessInfo.processInfo.isiOSAppOnMac || ProcessInfo.processInfo.isMacCatalystApp

  /* ★★ 12-22 SPATIALISE STEREO ON THE MAC (Stuart: AirPods offer it for the app on the iPhone, never on the Mac — the
   *  AVAudioEngine output is not one macOS spatialises). ★★★ THE MAC'S ONLY PATH since 12-22 ~17:10 (Stuart, after 7070–7082
   *  ran clean even at a load of 18: "remove that switch … if people dont want spatial they disable it on the airpods like
   *  they would for any other app"). iPhone / iPad keep the AVAudioPlayerNode — iOS already spatialises it. */
  /* ★★★ 12-22 ~19:10 RETIRED (Stuart: "now we are doing in house multichannel we can go back to our old audio stack"). The
   *  renderer path stuttered inside macOS with our queue never dry (19:02: min 64 ms ahead, no underrun) and flushed itself
   *  3× in 7 s. The Mac is back on the AVAudioEngine output that ran clean all morning, and SPATIAL SOUND rides on it
   *  (macUpmix below). VibeSpatialPlayerNode is kept, unused, until this has run a few days. */
  /* ★★★ 12-22 ~20:40 BACK, AS SPATIAL SOUND ON (Stuart, Apple's renderer on the MacBook speakers v our own H6: "its not even
   *  close apples renderer is fucking incredible it can make these mac speakers do impossible things"). ON = our TUNED 5.1.2
   *  into the renderer (VibeSpatialPlayerNode); OFF = the plain engine output that never glitched. The switch rebuilds
   *  the engine with the right player (setUpmixMode). The 19:02 stutter had the renderer only 64 ms ahead → the cushion
   *  floor is 270 ms with it on (kJitterBase). */
  /* ★★★ 12-22 ~21:00 THE RENDERER IS OUT FOR GOOD (Stuart, 7097 with a 150 ms head-start: "straight away a broken mess";
   *  TEF broke up too — the shared factor was the output). SPATIAL SOUND lives on the plain engine that never glitches. */
  static var spatialOn: Bool { false }
  /* ★★★ 12-22 SPATIAL SOUND ON THE ENGINE, BY OUTPUT (decided at each engine start; a route change rebuilds):
   *   1 = any HEADPHONES (wired, Bluetooth, AirPods): H6, our own virtual speakers ("the sub bass is insanity");
   *   2 = a stereo output that is not headphones (the MacBook's speakers): our TUNED 5.1.2 folded to stereo by US, LFE
   *       IN — macOS's own fold drops the LFE (measured), and Stuart: "the plain 5.1.2 upmix is already adding width and
   *       bass presence";
   *   3 = an output with 8+ channels (HDMI to a receiver): the tuned 5.1.2 as real channels;
   *   0 = OFF: plain stereo. */
  static var spatialPath = 0
  static func decidePath(outCh: Int) -> Int {
    guard runsOnMac, VibeSpatialPlayerNode.upmixMode != 0 else { return 0 }
    let outs = AVAudioSession.sharedInstance().currentRoute.outputs
    let phoneTypes: [AVAudioSession.Port] = [.headphones, .bluetoothA2DP, .bluetoothLE, .bluetoothHFP]
    let p = outCh >= 8 ? 3 : (outs.contains { phoneTypes.contains($0.portType) } ? 1 : 2)
    VibeCrumbs.log("audio route: " + outs.map { "\($0.portType.rawValue) '\($0.portName)'" }.joined(separator: ", ")
                   + ", \(outCh) ch → SPATIAL SOUND " + ["off", "H6 (headphones)", "tuned 5.1.2 folded (speakers)", "tuned 5.1.2 channels"][p])
    return p
  }
  private var h6: VibeSadie?   // ★★★ 12-22 headphones: measured ears in a room (VibeSadie), replacing H6
  private var folder: VibeUpmix51?
  private var foldScratch = [Float]()
  private var foldLim = VibeSpatialLimiter()
  /* ★★★ 12-22 SPATIAL SOUND ON THE ENGINE (Stuart, AVAudioEngine playing our 7.1.4: "this sounds sexy as hell, the bass is
   *  incredible I can hear a banjo or something rear left, Christine McVie is above and behind"). ON = the player runs at
   *  7.1.4 and VibeUpmix51 fills it (the engine's mixer maps it to the output: folded for AirPods, spread on a multichannel
   *  device). OFF = the player is plain STEREO. ★★★ THE SWITCH IS THE ONLY THING THAT CHANGES THE OUTPUT FORMAT (Stuart:
   *  "if I hook my mac up to my atmos system it will see 7.1.4 and not engage its upmixer" — OFF must arrive as stereo so
   *  a receiver runs its own). A tune, a station change, a route change: never. */
  static let macUpmix: Bool = false   // ★ 12-22 ~20:40 superseded by the renderer (spatialOn); kept for HDMI tests
  private var upmixer: VibeUpmix51?
  /** What the player is CONNECTED at right now (audioQ). toPlayer follows this, never the switch directly — a 12-channel
   *  buffer into a stereo-connected player would throw. `upmixSwitching` drops buffers during the reconnect. */
  private var playerIs714 = false
  private var upmixSwitching = false
  private var upmixScratch = [Float]()
  private lazy var fmt714: AVAudioFormat? = {
    guard let lay = AVAudioChannelLayout(layoutTag: kAudioChannelLayoutTag_Atmos_7_1_4) else { return nil }
    return AVAudioFormat(standardFormatWithSampleRate: ENGINE_RATE, channelLayout: lay)
  }()
  private lazy var fmt512: AVAudioFormat? = {
    guard let lay = AVAudioChannelLayout(layoutTag: kAudioChannelLayoutTag_Atmos_5_1_2) else { return nil }
    return AVAudioFormat(standardFormatWithSampleRate: ENGINE_RATE, channelLayout: lay)
  }()
  /** ★★★ 12-22 ONE LAYOUT: 5.1.2, whatever the output (Stuart: "keep it simple make 5.1.2 the default for headphones or hdmi
   *  its just the spatial sound"). HDMI carries it as 8-channel PCM, heights included; for AirPods / headphones / the Mac's
   *  speakers the engine folds it. (7.1.4 stays in VibeUpmix51, unused.) */
  private func spatialFormat(for engine: AVAudioEngine) -> AVAudioFormat? { fmt512 }
  /** The player's multichannel format right now, nil = stereo (audioQ). */
  private var playerMC: AVAudioFormat?
  /** On the Mac: the stereo buffer as the player's fixed 7.1.4 (upmixed when SPATIAL SOUND is on). Elsewhere: unchanged. audioQ. */
  private func toPlayer(_ b: AVAudioPCMBuffer) -> AVAudioPCMBuffer {
    if VibePowerModule.spatialPath == 2, b.format.channelCount == 2, b.format.sampleRate == 48000,
       let src = b.floatChannelData, let o = AVAudioPCMBuffer(pcmFormat: b.format, frameCapacity: b.frameLength), let dst = o.floatChannelData {
      // ★★ our own fold of the tuned 5.1.2 (the engine's, measured, plus the LFE it drops)
      if folder == nil { folder = VibeUpmix51(height: false, top2: true, tuned: true) }
      let n = Int(b.frameLength); o.frameLength = b.frameLength
      if foldScratch.count < n * 8 { foldScratch = [Float](repeating: 0, count: n * 8) }
      foldScratch.withUnsafeMutableBufferPointer { sc in
        folder!.process(l: src[0], r: src[1], frames: n, dst: sc.baseAddress!)
        let k: Float = 0.70710678
        for i in 0..<n {
          let x = sc.baseAddress! + i * 8
          let l = x[0] + k * x[2] + k * x[4] + k * x[6] + x[3], r = x[1] + k * x[2] + k * x[5] + k * x[7] + x[3]
          foldLim.run(l, r, &dst[0][i], &dst[1][i])
        }
      }
      return o
    }
    if VibePowerModule.spatialPath == 1, b.format.channelCount == 2, b.format.sampleRate == 48000,
       let src = b.floatChannelData, let o = AVAudioPCMBuffer(pcmFormat: b.format, frameCapacity: b.frameLength), let dst = o.floatChannelData {
      if h6 == nil { h6 = VibeSadie() }
      guard let sp = h6 else { return b }   // (the filters failed to load: plain stereo)
      o.frameLength = b.frameLength
      sp.process(l: src[0], r: src[1], frames: Int(b.frameLength), outL: dst[0], outR: dst[1])
      return o
    }
    guard VibePowerModule.spatialPath == 3, playerIs714, let f = playerMC, let src = b.floatChannelData,
          let o = AVAudioPCMBuffer(pcmFormat: f, frameCapacity: b.frameLength), let dst = o.floatChannelData else { return b }
    let n = Int(b.frameLength); o.frameLength = b.frameLength
    let inCh = Int(b.format.channelCount)
    let on = inCh == 2 && b.format.sampleRate == 48000
    let nc = Int(f.channelCount)
    if on {
      if upmixer == nil || upmixer!.channels != nc { upmixer = VibeUpmix51(height: nc == 12, top2: nc == 8, tuned: nc == 8) }
      if upmixScratch.count < n * nc { upmixScratch = [Float](repeating: 0, count: n * nc) }
      upmixScratch.withUnsafeMutableBufferPointer { sc in
        upmixer!.process(l: src[0], r: src[1], frames: n, dst: sc.baseAddress!)
        /* ★★ 12-22 −2 dB TRIM (Stuart: "the loudness is what gives it the punch, maybe a 2dB trim to give some headroom") — the
         *  engine's fold sums every channel: Fleetwood Mac came out +7.4 LU over the stereo, peaking −0.3 dBFS. Keep the
         *  loudness, buy 2 dB for hot stations. */
        let g: Float = nc == 8 ? 1 : 0.794328   // 10^(−2/20) — the tuned 5.1.2 carries its own
        for c in 0..<nc { let d = dst[c]; var k = c; for i in 0..<n { d[i] = sc[k] * g; k += nc } }
      }
    } else {
      memcpy(dst[0], src[0], n * 4); memcpy(dst[1], src[inCh > 1 ? 1 : 0], n * 4)
      for c in 2..<nc { memset(dst[c], 0, n * 4) }
    }
    return o
  }
  @objc func setMacOutputGain(_ gain: NSNumber) {
    let g = VibePowerModule.runsOnMac ? Float(max(0, min(1, gain.doubleValue))) : 1
    VibeDualAudio.masterGain = g   // ★ V12 two servers: the Mac fader is the second voice's level too
    onMain {
      self.macOutputGain = g
      if !self.pageDucked && self.pageFade == nil { self.audioEngine?.mainMixerNode.outputVolume = g }
    }
  }

  // MARK: - Breadcrumbs (see VibeCrumbs at the foot of this file)

  /// JS writes a boot breadcrumb. Same file, same format, same clock as the native ones, so the
  /// scene lifecycle and the React/connect sequence interleave in ONE readable timeline — which is
  /// the entire point: the open question is what happens between the scene connecting and a frame
  /// being drawn, and that gap has native on one side of it and JS on the other.
  @objc func breadcrumb(_ line: String) {
    VibeCrumbs.log("js: \(line)")
  }

  /// Read the crumbs back INSIDE the app, so Diagnostics can show them without a cable. The file
  /// is the primary route (devicectl, off a TestFlight build, no signing); this is the fallback
  /// for when Stuart has the phone and not the Mac.
  @objc func getCrumbs(_ resolve: @escaping RCTPromiseResolveBlock,
                       rejecter reject: @escaping RCTPromiseRejectBlock) {
    guard let url = VibeCrumbs.fileURL, let s = try? String(contentsOf: url, encoding: .utf8) else {
      resolve(""); return
    }
    resolve(s)
  }

  @objc func clearCrumbs() {
    if let url = VibeCrumbs.fileURL { try? FileManager.default.removeItem(at: url) }
  }

  /// ★★ V12 2026-10-30: the audio's playout delay, ms — how long after a packet ARRIVES its sound reaches the ear: the
  /// player's queue (queuedSeconds — the 220 ms pre-roll, deeper after a burst, up to liveEdgeCap), anything the pre-roll is
  /// still gathering, and the output's own latency + IO buffer. −1 when no audio is playing (the waterfall then holds
  /// nothing — wfAvSync.ts). Synchronous and cheap: a lock and two AVAudioSession reads. The waterfall polls it at 4 Hz.
  /// ★ Not measured: the server's own encode delay and any difference between the audio and spectrum sockets' transit —
  ///   both are taken as equal.
  @objc func audioPlayoutMs() -> NSNumber {
    guard isRunning, playerNode != nil else { return -1 }
    avLock.lock(); let q = avQueuedPub, pr = avPreRollPub, tgt = avTargetPub; avLock.unlock()
    let s = AVAudioSession.sharedInstance()
    let out = max(0, s.outputLatency) + max(0, s.ioBufferDuration)
    let gathering = pr < tgt ? pr : 0   // the pre-roll's buffers are not on the player yet
    return NSNumber(value: (q + gathering + out) * 1000)
  }

  @objc func getDebugInfoSync() -> String {
    let eng = audioEngine != nil ? "yes" : "no"
    let dec = opusDecoder != nil ? "yes" : "no"
    let ws  = (wsUsingNW ? wsReady : (wsTask?.state == .running)) ? "open" : "closed"
    var b = [Float](repeating: 0, count: 13)
    _ = vibe_binaural_stats(binauralH, &b, 13)
    // crowd = the passband judged to hold more than one signal (each placed by its own frequency, no whole-image lean)
    let bin = b[0] > 0 ? String(format: " bin=src%ld off=%.0f%@%@ pan=%.2f w=%.2f ssb=%ld/%ld drop=%ld spread=%.2f crowd=%.2f",
                                Int(b[1]), b[2], b[3] > 0 ? "" : "?", b[10] > 0 ? "c" : "", b[4], b[5], Int(b[7]), Int(b[6]),
                                Int(b[8]), b[9], b[12]) : ""
    return "run=\(isRunning) pkts=\(packetCount) eng=\(eng) dec=\(dec) sr=\(decoderSampleRate) ws=\(ws) rec=\(recArmed) recbuf=\(Int(recRing.capacitySeconds))\(bin)"
  }

  // MARK: - Recording

  @objc func startRecording(_ frequency: NSNumber, mode: NSString,
                            resolver resolve: @escaping RCTPromiseResolveBlock,
                            rejecter reject: @escaping RCTPromiseRejectBlock) {
    guard isRunning else {
      reject("not_running", "Audio engine is not running", nil); return
    }
    // JS passes the LIVE freq/mode — the native currentFreq/currentMode are only
    // tracked on the UberSDR audio-WS path, so for OWRX (external audio) they're
    // stale; fall back to them only if JS didn't supply a value.
    let freqHz = frequency.intValue > 0 ? frequency.intValue : currentFreq
    let modeStr = (mode as String).isEmpty ? currentMode : (mode as String)
    let df = DateFormatter()
    df.dateFormat = "yyyy-MM-dd'T'HH-mm-ss"
    let mhz  = String(format: "%.4fMHz", Double(freqHz) / 1e6)
    let name = "VibeSDR_\(df.string(from: Date()))_\(mhz)_\(modeStr.uppercased()).m4a"
    let url  = FileManager.default.urls(for: .documentDirectory, in: .userDomainMask)[0]
      .appendingPathComponent(name)
    /* ★★ V12 RECORD BUFFER — the file starts with the buffered audio, then carries on live, in order, and the
     *    audio thread never waits for it. On audioQ: take the ring's snapshot (references, no copy) and arm the
     *    live tap IN THE SAME BLOCK — so not one buffer falls between the two, nor lands in both. Everything after
     *    that is recWriteQ's: open the file, resolve (with how many seconds came from the buffer, so the timer
     *    starts there), write the prefix, then the live buffers audioQ queued behind it meanwhile.
     *  ★ "Recording must always respond instantly regardless of the buffer set" (Stuart): the promise resolves as
     *    soon as the file is open — before the prefix is encoded. */
    audioQ.async { [weak self] in
      guard let self else { reject("gone", "module deallocated", nil); return }
      let prefix = self.recRing.isOn ? self.recRing.snapshot() : []
      let prefixSec = self.recRing.isOn ? self.recRing.seconds : 0
      self.recArmed = true
      let engineRate = self.ENGINE_RATE, engineCh = self.ENGINE_CH
      self.recWriteQ.async {
        do {
          // AAC straight from the hardware encoder; the file format is fixed
          // 48 kHz so tune/mode/BW changes mid-recording need no handling.
          let settings: [String: Any] = [
            AVFormatIDKey:         kAudioFormatMPEG4AAC,
            AVSampleRateKey:       engineRate,
            AVNumberOfChannelsKey: Int(engineCh),
            AVEncoderBitRateKey:   128_000,
          ]
          let f = try AVAudioFile(forWriting: url, settings: settings,
                                  commonFormat: .pcmFormatFloat32, interleaved: false)
          self.recFile = f
          self.recPath = url.path
          NSLog("[VibePowerModule] recording → %@ (%.1f s from the record buffer)", name, prefixSec)
          resolve(["path": url.path, "bufferedSeconds": prefixSec])
          if !prefix.isEmpty { self.recWritePrefix(prefix, format: f.processingFormat) }
        } catch {
          self.recArmed = false
          reject("rec_open", error.localizedDescription, error)
        }
      }
    }
  }

  @objc func stopRecording(_ resolve: @escaping RCTPromiseResolveBlock,
                           rejecter reject: @escaping RCTPromiseRejectBlock) {
    recArmed = false
    // ★ Through audioQ THEN recWriteQ: every live buffer audioQ has already handed over is written before the
    //   file is closed — the end of a recording is not cut off by its own stop.
    audioQ.async { [weak self] in
      guard let self else { resolve(nil); return }
      // ★ The record buffer starts again at the stop (Stuart, 2026-10-18): the next recording never repeats this one.
      self.recRing.clear()
      self.recWriteQ.async {
        let path = self.recPath
        self.recFile = nil  // closing the AVAudioFile finalises the .m4a
        self.recPath = ""
        NSLog("[VibePowerModule] recording stopped: %@", path)
        resolve(path.isEmpty ? nil : path)
      }
    }
  }

  // MARK: - Per-VFO recording (V12)

  /// ★★★ VFO `vfo` (0 = A, 1 = B): its own file from its own stream (VibeVfoTrack). Resolves {path, bufferedSeconds}.
  @objc func startVfoRecording(_ vfo: NSNumber, frequency: NSNumber, mode: NSString,
                               resolver resolve: @escaping RCTPromiseResolveBlock,
                               rejecter reject: @escaping RCTPromiseRejectBlock) {
    let v = vfo.intValue
    guard v >= 0 && v <= 2 else { reject("vfo", "No such VFO", nil); return }   // ★★ V12 2 = EXPORT FOR ANALYSIS's clean minute
    VibeVfoTrack.tracks[v].start(freqHz: frequency.intValue, mode: mode as String, resolve: resolve, reject: reject)
  }
  @objc func stopVfoRecording(_ vfo: NSNumber, resolver resolve: @escaping RCTPromiseResolveBlock,
                              rejecter reject: @escaping RCTPromiseRejectBlock) {
    let v = vfo.intValue
    guard v >= 0 && v <= 2 else { resolve(nil); return }
    VibeVfoTrack.tracks[v].stop(resolve)
  }
  /// The REC BUFFER for both VFOs' own streams (0 = Off). JS sends it while VFO A/B records per VFO.
  @objc func setVfoRecordBuffer(_ seconds: NSNumber) {
    for t in VibeVfoTrack.tracks.prefix(2) { t.setBuffer(seconds.doubleValue) }   // ★ never the clean track: its minute is always fresh
  }
  @objc func clearVfoRecordBuffer(_ vfo: NSNumber) {
    let v = vfo.intValue
    if v == 0 || v == 1 { VibeVfoTrack.tracks[v].clearBuffer() }
  }

  // MARK: - Record buffer (V12)

  /// 0 = Off (frees it), else the seconds to hold (30 / 60). App-wide setting; JS sends it on every screen.
  @objc func setRecordBuffer(_ seconds: NSNumber) {
    let s = max(0, min(120, seconds.doubleValue))
    audioQ.async { [weak self] in
      guard let self, self.recRing.capacitySeconds != s else { return }
      self.recRing.setCapacity(seconds: s)
      NSLog("[VibePowerModule] record buffer %@", s > 0 ? "\(Int(s)) s" : "off")
    }
  }

  /// The retune rule (src/services/recordBuffer.ts) decided the buffered audio is no longer this audio.
  @objc func clearRecordBuffer() {
    audioQ.async { [weak self] in self?.recRing.clear() }
  }

  /** Auto notch (network backends): adaptive line enhancer per channel, applied on the final 48 kHz feed. Runs on
   *  audioQ (single-threaded), so the filter state is safe. Local/RTL-TCP never enable it here (shim already notched).
   *  ★ V12: moved out of scheduleOut so the TRANSCRIBER hears the notched audio too (it was tapped before the notch,
   *  and a muted listener never reached scheduleOut at all). ★ V12 record buffer: now BEFORE the recorder too (deliver()),
   *  so a recording is what the listener heard — it used to be written un-notched. */
  @inline(__always) private func applyNotch(_ buf: AVAudioPCMBuffer) {
    guard notchOn, let chans = buf.floatChannelData else { return }
    let nch = Int(buf.format.channelCount)
    while notch.count < nch { notch.append(AutoNotch()) }
    let n = Int(buf.frameLength)
    for c in 0..<nch { notch[c].process(chans[c], n) }
  }

  /** audioQ-only — called from handlePacket with the converted 48 kHz buffer. */
  /// ★ V12: the on-device transcriber hears what the listener hears — post-NR, squelch applied
  ///   (VibeTranscriber.swift). audioQ; a copy and a hand-off, nothing more.
  @inline(__always) private func tapTranscriber(_ buf: AVAudioPCMBuffer) {
    if VibeTranscribeTap.shared.armed { VibeTranscribeTap.shared.feed(buf, silent: !squelchOpen) }
  }

  /// audioQ: hand the buffer to the writer. No copy — every buffer here is freshly made by convertTo48k (or the
  /// packet's own) and nothing writes to it after deliver(); the player only reads it, as the encoder does.
  private func writeRecording(_ buf: AVAudioPCMBuffer) {
    recWriteQ.async { [weak self] in self?.recWrite(buf) }
  }

  /// recWriteQ only.
  /// ★★ 12-12 HEADROOM (RecordHeadroom, RecordBufferRing.swift): −3 dB + a soft guard below −1 dBFS, into a COPY —
  ///   the buffer handed over is the one the speaker plays, and live playback must not change.
  private func recWrite(_ buf: AVAudioPCMBuffer) {
    guard let f = recFile else { return }
    let n = Int(buf.frameLength)
    guard let src = buf.floatChannelData,
          let out = AVAudioPCMBuffer(pcmFormat: buf.format, frameCapacity: AVAudioFrameCount(max(n, 1))),
          let dst = out.floatChannelData else { return }
    out.frameLength = AVAudioFrameCount(n)
    for c in 0..<Int(buf.format.channelCount) { RecordHeadroom.apply(src[c], dst[c], n) }
    do { try f.write(from: out) }
    catch {
      NSLog("[VibePowerModule] rec write error: %@", error.localizedDescription)
      recArmed = false
      recFile  = nil
    }
  }

  /// recWriteQ only: the record buffer's prefix, oldest first, converted back to the file's float stereo.
  private func recWritePrefix(_ chunks: [RecordBufferRing.Chunk], format: AVAudioFormat) {
    for c in chunks {
      guard recFile != nil else { return }
      guard let b = AVAudioPCMBuffer(pcmFormat: format, frameCapacity: AVAudioFrameCount(c.frames)),
            let ch = b.floatChannelData else { continue }
      b.frameLength = AVAudioFrameCount(c.frames)
      let l = ch[0], r = format.channelCount > 1 ? ch[1] : ch[0]
      c.samples.withUnsafeBufferPointer { s in
        if c.channels == 2 {
          for i in 0..<c.frames { l[i] = Float(s[i * 2]) / 32768; r[i] = Float(s[i * 2 + 1]) / 32768 }
        } else {
          for i in 0..<c.frames { let v = Float(s[i]) / 32768; l[i] = v; r[i] = v }
        }
      }
      recWrite(b)
    }
  }

  /** ★★ THE ONE TAIL EVERY BACKEND'S 48 kHz BUFFER RUNS (UberSDR Opus, the external PCM/Opus feed, FM-DX), audioQ.
   *  Order matters and each step says why:
   *   1. auto notch (network backends) — the listener hears it, the transcriber and the recording get it too;
   *   2. the TRANSCRIBER — before squelch (it takes the gate as a flag) and before binaural (plain audio for ASR);
   *   3. squelch — closed = silence, as the speaker has always played it;
   *   4. BINAURAL — what the listener hears. Run when someone is listening OR a recording / the record buffer is,
   *      so a paused listener's recording keeps it (Stuart, 2026-10-18) — and only ever once per buffer;
   *   5. the recorder and the record buffer — so a file is exactly what was heard, before volume;
   *   6. the speaker, unless paused. */
  @inline(__always) private func deliver(_ buf: AVAudioPCMBuffer) {
    applyNotch(buf)
    tapTranscriber(buf)
    if !squelchOpen, let chans = buf.floatChannelData {
      let nch = Int(buf.format.channelCount)
      let n = Int(buf.frameLength)
      for c in 0..<nch { memset(chans[c], 0, n * MemoryLayout<Float>.size) }
    }
    let ringOn = recRing.isOn
    // ★ vibe_binaural_enabled reads ACTIVE, not the switch: turned off, it stays 1 until the lean has centred and
    //   the SSB/CW spread's constant 10.7 ms delay has crossfaded out — stopping mid-glide would click.
    if (!isMuted || recArmed || ringOn), vibe_binaural_enabled(binauralH) != 0,
       buf.format.channelCount == 2, let chans = buf.floatChannelData {
      vibe_binaural_process_planar(binauralH, chans[0], chans[1], Int32(buf.frameLength), Int32(buf.format.sampleRate))
    }
    // ★★★ The scanner's SSB probe: a copy, only while binaural is not running (then its own lean's answer is read).
    else if ssbProbeOn, let chans = buf.floatChannelData {
      vibe_binaural_probe_feed_planar(binauralH, chans[0], buf.format.channelCount == 2 ? chans[1] : chans[0],
                                      Int32(buf.frameLength), Int32(buf.format.sampleRate))
    }
    if sideOn { sideFeed(buf) }   // ★★ 12-12 the TEF screen's measured stereo (the web's measureSide)
    if anaOn || anaCards { anaFeed(buf) }   // ★★ 12-10 (+ 12-22 the native audio cards) the TEF / FM-DX screen's hi-fi analyser (only while it is on screen)
    if recArmed { writeRecording(buf) }
    if ringOn, let chans = buf.floatChannelData {
      recRing.append(left: chans[0], right: buf.format.channelCount > 1 ? chans[1] : nil, frames: Int(buf.frameLength))
    }
    // ★★ V12 TWO SERVERS (VibeDualAudio.swift): this server folded to mono and placed in its ear — AFTER the recorder and
    //   the record buffer, so a recording is this server as it is, not half of a pair. One Bool read when not paired.
    if !isMuted { VibeDualAudio.primary.process(buf) }
    if !isMuted { scheduleOut(buf) }
  }

  // MARK: - Location (one-shot, for nearest-first instance sorting)
  // navigator.geolocation doesn't exist in React Native — the JS picker
  // never prompted and the directory fell back to IP geolocation (wildly
  // wrong on cellular). NSLocationWhenInUseUsageDescription is in Info.plist.

  private var locManager: CLLocationManager?
  private var locResolve: RCTPromiseResolveBlock?

  @objc func getLocation(_ resolve: @escaping RCTPromiseResolveBlock,
                         rejecter reject: @escaping RCTPromiseRejectBlock) {
    DispatchQueue.main.async {
      self.locResolve?(nil)  // settle any stale request
      self.locResolve = resolve
      let mgr = self.locManager ?? CLLocationManager()
      self.locManager = mgr
      mgr.delegate = self
      mgr.desiredAccuracy = kCLLocationAccuracyKilometer
      switch mgr.authorizationStatus {
      case .notDetermined:
        mgr.requestWhenInUseAuthorization()  // continues in the delegate
      case .authorizedWhenInUse, .authorizedAlways:
        mgr.requestLocation()
      default:
        self.locResolve = nil
        resolve(nil)  // denied — picker falls back to unsorted/IP order
      }
    }
  }

  /** Half-height iOS share sheet (medium detent, grabber to expand) — skin
   *  parity with the web navigator.share card. Unlike the skin, no save-mode
   *  workaround is needed: the audio WS is native, so presenting the sheet
   *  can't defocus/kill the connection. */
  @objc func shareRecording(_ path: String) {
    DispatchQueue.main.async {
      let url = URL(fileURLWithPath: path)
      guard FileManager.default.fileExists(atPath: path) else {
        NSLog("[VibePowerModule] shareRecording: missing file %@", path); return
      }
      guard let scene = UIApplication.shared.connectedScenes
              .compactMap({ $0 as? UIWindowScene })
              .first(where: { $0.activationState == .foregroundActive })
              ?? UIApplication.shared.connectedScenes.compactMap({ $0 as? UIWindowScene }).first,
            let root = (scene.windows.first(where: { $0.isKeyWindow }) ?? scene.windows.first)?
              .rootViewController else {
        NSLog("[VibePowerModule] shareRecording: no root VC"); return
      }
      var top = root
      while let presented = top.presentedViewController { top = presented }
      let avc = UIActivityViewController(activityItems: [url], applicationActivities: nil)
      if let sheet = avc.sheetPresentationController {
        sheet.detents = [.medium(), .large()]
        sheet.selectedDetentIdentifier = .medium
        sheet.prefersGrabberVisible = true
      }
      // ★★★ ANCHOR IT, OR IT CRASHES ON iPad. A UIActivityViewController is ALWAYS
      // UIModalPresentationPopover on a regular-width device, and presenting a popover
      // with no sourceView/sourceRect and no barButtonItem raises an uncatchable
      // ObjC exception inside -[UIPopoverPresentationController
      // presentationTransitionWillBegin]. The sheetPresentationController block above
      // only ever applies on iPhone, so iPad had NOTHING set.
      // ★ Real crash, TestFlight 9.0.1 (8) on an iPad17,1 running iOS 26.5.2, reported
      //   as "crashed after stopping a 30 second recording" — which is exactly when the
      //   share sheet is offered. Present from the centre with no arrow: we are called
      //   from JS and have no sensible source rect to point at.
      if let pop = avc.popoverPresentationController {
        pop.sourceView = top.view
        pop.sourceRect = CGRect(x: top.view.bounds.midX, y: top.view.bounds.midY, width: 1, height: 1)
        pop.permittedArrowDirections = []
      }
      top.present(avc, animated: true)
    }
  }

  // MARK: - Native WebSocket

  /// Open the native audio WS. NWConnection first (see the toggle), with a per-server fallback to
  /// URLSession when it cannot reach the host at all — see wsForceURLSession.
  private func openAudioWs(baseUrl: String, frequency: Int, mode: String, uuid: String) {
    if Self.useNWConnectionAudioWs {
      openAudioWsNW(baseUrl: baseUrl, frequency: frequency, mode: mode, uuid: uuid)
    } else {
      openAudioWsURLSession(baseUrl: baseUrl, frequency: frequency, mode: mode, uuid: uuid)
    }
  }

  /// Tear down whichever transport is live (both calls are no-ops if nil).
  private func closeAudioWs() {
    wsTask?.cancel(with: .goingAway, reason: nil); wsTask = nil; wsSession = nil
    wsConn?.cancel(); wsConn = nil; wsReady = false
  }

  // ── Shared per-packet handling (identical semantics for both transports) ──
  // Returns true if the socket was cycled (sr-flip) so the caller stops re-arming
  // the now-superseded receive loop.
  private func onAudioData(_ data: Data) -> Bool {
    packetCount += 1
    lastPacketAt = Date()
    healLock.lock(); healRx &+= 1; healLock.unlock()
    // ★ A packet is the only proof the session is real. Everything else — a 101, a .ready — is
    //   equally true of a socket the server is about to drop.
    deadRevives = 0
    /* ★★★ NO TUNE ON CONNECT. A client nobody touched must not move the radio — see audioWsURL().
     *  This asserted `currentFreq` on the first connect of each session, and "each session" included
     *  every engine restart, which is the half the reconnect fix did not cover. */
    /* ★★★ BUT THE REST OF THE SESSION STATE IS REPLAYED HERE, AND ONLY HERE. A packet is the only
     *  proof the session is real (see above) — a send into the handshake window is lost with no
     *  error, which is how the old `wsNeedsTuneAssert` came to exist. It is used for this now.
     *  ★★ This is NOT a tune: `replaySessionCommands` never sends one, and frequency/mode ride the
     *     URL. Squelch, the SNR gate, server NR, AGC and mute are per-listener settings on
     *     UberSDR's own VFO — no shared dial can move as a result. NOT yet tested on a receiver. */
    if wsNeedsTuneAssert {
      wsNeedsTuneAssert = false
      replaySessionCommands()
    }
    // Header sample-rate flip → server's per-WS opus encoder is now mismatched
    // (see wsBaseSr note) — cycle the socket for a fresh encoder. 3-packet
    // confirmation + 4s cooldown so stragglers around the flip can't storm.
    if data.count > 21 {
      let b = [UInt8](data.prefix(12))
      let sr = Int32(b[8]) | Int32(b[9]) << 8 | Int32(b[10]) << 16 | Int32(b[11]) << 24
      if sr >= 8000 && sr <= 96000 {
        if wsBaseSr == 0 {
          wsBaseSr = sr
        } else if sr != wsBaseSr {
          srFlipCount += 1
          if srFlipCount >= 3, Date().timeIntervalSince(lastSrCycleAt) > 4 {
            NSLog("[VibePowerModule] sample rate %d→%d — cycling WS for a fresh server encoder", wsBaseSr, sr)
            lastSrCycleAt = Date()
            closeAudioWs()                  // bumps to no live socket
            openAudioWs(baseUrl: currentBase, frequency: currentFreq,
                        mode: currentMode, uuid: currentUuid)  // NW: bumps wsGen
            return true                     // new receive loop owns the socket now
          }
        } else {
          srFlipCount = 0
        }
      }
    }
    if packetCount <= 3 {
      NSLog("[VibePowerModule] ws pkt#%d len=%d", packetCount, data.count)
      // ★ The FIRST packet is the one that matters: it separates "the socket never delivered" from
      //   "audio arrived and something downstream ate it", and those have opposite cures.
      if packetCount == 1 { notePath("first audio packet (\(data.count) B)") }
    }
    // Recording must keep decoding through mutes (file taps the converter feed);
    // playback gating happens after conversion.
    if !isMuted || recArmed || VibeTranscribeTap.shared.armed {
      audioQ.async { self.handlePacket(data) }
    }
    return false
  }

  /// ★★★ WHICH TRANSPORT THIS BASE URL HAS EARNED. Neither is right everywhere:
  ///
  ///  - URLSessionWebSocketTask regressed on iOS 27 beta for the TUNNEL stream — task reports
  ///    `.running`, frames stop, audio dies (c9fd37e8, 26 June). That is why NWConnection became
  ///    the default.
  ///  - NWConnection, on this device, cannot reach a plain `ws://` on a PRIVATE address: the
  ///    connection is aborted at connect (POSIX 53) and never reaches the handshake, while a
  ///    `fetch` to the SAME host and port, at the same moment, succeeds — which is proven every
  ///    time, because the preflight that opens the audio gate is exactly that fetch. Symptom:
  ///    UberSDR over a LAN address has no sound while the tunnel is perfect, OWRX-over-LAN is fine
  ///    (its audio is a JS socket) and the waterfall never falters (Stuart, 2026-08-18).
  ///
  /// ★★ SO CHOOSE PER CONNECTION, AND LET IT PROVE ITSELF. The first attempt uses NWConnection; a
  ///    connect-time abort falls back to URLSession for THIS base URL and remembers it, so a
  ///    reconnect does not pay the timeout again. A static toggle could only ever be wrong for one
  ///    of the two cases — and it was, for eight weeks.
  private var wsForceURLSession = Set<String>()
  /// ★★★ WHICH TRANSPORT IS LIVE RIGHT NOW — not which one is compiled in. Three places asked the
  ///     STATIC toggle instead: the watchdog's "is it dead" test, the debug line, and the TEXT SEND
  ///     that carries every tune and DSP command. On a URLSession socket they would all have read
  ///     the NWConnection's state: `wsReady` is never set there, so the watchdog would have
  ///     reopened a perfectly healthy socket every four seconds and no tune would ever have been
  ///     sent — "audio works but tuning does nothing", a fault we have chased before.
  /// ★★ A fallback is not finished when the connection succeeds. Everything that ASKS about the
  ///    connection has to move with it.
  private var wsUsingNW = true

  // ── Transport A: Network.framework (iOS 27-safe, default) ────────────────
  private func openAudioWsNW(baseUrl: String, frequency: Int, mode: String, uuid: String) {
    // ★ Already learned that this server needs the other transport — go straight there.
    if wsForceURLSession.contains(baseUrl) {
      notePath("using URLSession transport (learned) for \(baseUrl)")
      openAudioWsURLSession(baseUrl: baseUrl, frequency: frequency, mode: mode, uuid: uuid)
      return
    }
    guard let url = audioWsURL(baseUrl: baseUrl, frequency: frequency, mode: mode, uuid: uuid) else {
      NSLog("[VibePowerModule] bad WS URL from base: %@", baseUrl); return
    }
    NSLog("[VibePowerModule] opening audio WS (NWConnection): %@", VibePowerModule.redactURL(url))
    wsUsingNW = true
    wsNeedsTuneAssert = true
    wsBaseSr = 0
    srFlipCount = 0
    wsReady = false
    wsGen &+= 1
    let gen = wsGen

    let params = VibePowerModule.socketParams(for: url)   // tunnel cert valid → default trust; a pin only if the user made one
    let wsOpts = NWProtocolWebSocket.Options()
    wsOpts.autoReplyPing = true                        // answer server pings natively
    params.defaultProtocolStack.applicationProtocols.insert(wsOpts, at: 0)

    let conn = NWConnection(to: .url(url), using: params)
    wsConn = conn
    conn.stateUpdateHandler = { [weak self] state in
      guard let self, self.isRunning, self.wsGen == gen else { return }
      switch state {
      case .ready:
        self.wsReady = true
        NSLog("[VibePowerModule] audio WS ready")
        self.notePath("audio WS ready")
        self.wsReceive(conn, gen: gen)
      case .waiting(let err):
        // Path not satisfiable yet (e.g. just after airplane-mode off). NWConnection
        // auto-retries toward .ready; don't reconnect here — the watchdog covers a
        // stuck wait via packet staleness.
        NSLog("[VibePowerModule] audio WS waiting: %@", "\(err)")
        self.notePath("audio WS waiting: \(err)")
        // ★★★ .waiting IS NOT ALWAYS "NOT YET". For a plain ws:// on a private address this state
        //     is terminal in practice: NWConnection retries for ever and never connects, so the
        //     watchdog reopened it every four seconds and the listener simply had no sound. Take
        //     the abort as the answer it is, and try the transport that CAN reach this server —
        //     the same one the preflight fetch just used successfully.
        // ★ Only for this base, only once: the flag makes every later reconnect go straight there.
        if !self.wsForceURLSession.contains(baseUrl) {
          self.wsForceURLSession.insert(baseUrl)
          self.notePath("NWConnection aborted — falling back to URLSession for \(baseUrl)")
          NSLog("[VibePowerModule] NWConnection cannot reach %@ — falling back to URLSession", baseUrl)
          conn.cancel()
          DispatchQueue.main.async {
            self.openAudioWsURLSession(baseUrl: baseUrl, frequency: frequency, mode: mode, uuid: uuid)
          }
        }
      case .failed(let err):
        self.wsReady = false
        NSLog("[VibePowerModule] audio WS failed: %@ — reconnecting in 2s", "\(err)")
        self.notePath("audio WS FAILED \(err)")
        self.scheduleAudioWsReconnect(gen: gen)
      case .cancelled:
        self.wsReady = false
      default:
        break
      }
    }
    conn.start(queue: wsQueue)
  }

  private func wsReceive(_ conn: NWConnection, gen: Int) {
    conn.receiveMessage { [weak self] (data, context, _, error) in
      guard let self, self.isRunning, self.wsGen == gen, self.wsConn === conn else { return }
      if let error {
        NSLog("[VibePowerModule] audio WS receive error: %@ — reconnecting", "\(error)")
        self.scheduleAudioWsReconnect(gen: gen); return
      }
      let op = (context?.protocolMetadata(definition: NWProtocolWebSocket.definition)
                as? NWProtocolWebSocket.Metadata)?.opcode
      switch op {
      case .binary:
        if let data, self.onAudioData(data) { return }  // cycled → superseded loop
        if self.wsGen != gen { return }
      case .text:
        if let data {
          self.sendEvent(withName: "VibeWsText",
                         body: ["text": String(decoding: data, as: UTF8.self)])
        }
      case .close:
        NSLog("[VibePowerModule] audio WS closed by peer — reconnecting")
        self.scheduleAudioWsReconnect(gen: gen); return
      default:
        break   // ping/pong auto-handled; continuation frames coalesced
      }
      self.wsReceive(conn, gen: gen)   // re-arm
    }
  }

  /// Idempotent 2s reconnect (a receive error, .failed and a peer .close can all
  /// route here; the wsGen guard makes it fire at most once per generation).
  private func scheduleAudioWsReconnect(gen: Int) {
    DispatchQueue.main.asyncAfter(deadline: .now() + 2) { [weak self] in
      guard let self, self.isRunning, self.wsGen == gen else { return }  // superseded → drop
      // SAME uuid — decoders + spectrum WS are keyed to it server-side.
      self.openAudioWs(baseUrl: self.currentBase, frequency: self.currentFreq,
                       mode: self.currentMode, uuid: self.currentUuid)
    }
  }

  // ══ LOCAL AUDIO PUMP (VibeServer / local hardware /ws/audio) ═══════════════
  //
  // ★★★ WHY THIS EXISTS: iOS used to read this socket in JAVASCRIPT. Every packet arrived in JS,
  // was base64-encoded there and pushed across the bridge — about fifty crossings a second at Opus
  // rates, and roughly twenty-three times the bytes with uncompressed audio (~187 KB/s against
  // ~8). Android has never done that: VibeStreamService opens the socket in Kotlin and hands PCM
  // straight to the engine. This is that, for iOS.
  // ★★ It matters most where there is least headroom. Stuart: "every time we have any real issues
  // it always seems to be JS being starved… gotta think of our users on ancient low end devices."
  // ★ Same NWConnection + NWProtocolWebSocket transport as the UberSDR audio socket above, for the
  //   same reason it was chosen there: URLSessionWebSocketTask regressed on the iOS 27 beta.
  // ★ Frame layout, identical to Android's parser (they must not drift):
  //     [0] channels · [1] format · [2..5] rate, LE · then payload
  //     format 0 = raw int16 PCM · 1 = IMA-ADPCM mono · 2 = ADPCM mid/side · 3 = Opus
  //   ★★ EVERY format is decoded, including ADPCM. Dropping the ones we do not expect would be
  //   silent audio loss on an older server — and as the Android note puts it, silence is a bug you
  //   go and look for, a buzz is one you blame on the radio.

  private var laConn: NWConnection?
  private var laGen  = 0
  private var laTune: String = ""
  private var laBytes = 0            // since the last report
  /// ★ An engine start has been asked for on main and has not landed yet. Without it every frame
  ///   arriving in that window queues another start — see onLocalAudioFrame.
  private var laEngineStarting = false
  private var laBytesAt = Date.distantPast
  /* ★★★ THE LOCAL PUMP NEVER REOPENED ITS SOCKET — the DAB "resumed but silent" fault (Stuart,
   *  2026-10-01, Sony Bravia / VibeServer Lite, shared dial, DAB). Twitter took the audio session;
   *  the interruption MUTED this path (external "resume" mode mutes in place); iOS then suspended
   *  the app and the server lost BOTH sockets. The DAB tuning screen on return is the proof: the
   *  shim tears the ensemble down only when NOBODY is left (`bothGone` in local_sdr_shim.cpp) and
   *  re-enters the remembered block when somebody arrives. The spectrum socket is JS's and came
   *  back; this one is native, and on an error, a `.failed` or a server close it simply RETURNED.
   *  Tap to unmute then restarted a player with nothing to play, for ever — "only leaving the
   *  server and entering again fixed it", because that remount is the only thing that ever called
   *  startLocalAudio again.
   *  ★★ The UberSDR socket has always had scheduleAudioWsReconnect. This pump was written for a
   *     dongle on LOOPBACK, which does not drop, and was never revisited when the same call began
   *     carrying every remote VibeServer's audio. One place updated, the other left behind.
   *  ★ What the pump now remembers so it can come back by itself — see openLocalAudioConn. */
  /// startLocalAudio has been asked for and stopLocalAudio has not — the ONLY licence to reconnect.
  private var laWanted = false
  /// The socket's full URL, kept so a reopen reaches the same radio with the same credentials.
  private var laUrl: URL?
  /// ★★★ MAY A REOPEN SAY `tune`? Only where the FIRST open was allowed to — JS sends an EMPTY
  ///     initial tune on a SHARED DIAL. Recovery is not a user action (the shared-dial contract), so
  ///     a reopened socket on a room's dial says nothing; on the listener's own dial it restates
  ///     their tune exactly as the first hello did.
  private var laAssert = false
  /// The server refused or ended this listener (busy, evicted, cooldown…). JS shows the card and
  /// owns the next step; reconnecting into a refusal is the reconnect war the shim warns about.
  private var laTerminal = false
  /// Consecutive reopens with no audio since — drives the back-off; the first frame clears it.
  private var laRetries = 0
  /// Bumped by every liveness check, so only the latest one's deferred verdict acts.
  private var laReviveGen = 0
  /// systemUptime of the last binary frame. Written on wsQueue, read on main — laLock.
  private var laLastFrameAt: TimeInterval = 0
  private let laLock = NSLock()
  private func laFrameStamp() -> TimeInterval { laLock.lock(); defer { laLock.unlock() }; return laLastFrameAt }
  /// The shim's refusals and endings on this socket — see scheduleLocalAudioReconnect. The same
  /// terminal cases VibeServerWsClient meets on the spectrum socket and answers with `refused`.
  /// ★ One rule, two readers: Android's VibeStreamService.LA_TERMINAL_TYPES — change both.
  private static let laTerminalTypes: Set<String> = [
    "busy", "evicted", "kicked", "banned", "cooldown", "session_expired", "elsewhere",
    "needs_codec", "idle_closed",
  ]
  private static let adpcmStep: [Int] = [
    7,8,9,10,11,12,13,14,16,17,19,21,23,25,28,31,34,37,41,45,50,55,60,66,73,80,
    88,97,107,118,130,143,157,173,190,209,230,253,279,307,337,371,408,449,494,
    544,598,658,724,796,876,963,1060,1166,1282,1411,1552,1707,1878,2066,2272,
    2499,2749,3024,3327,3660,4026,4428,4871,5358,5894,6484,7132,7845,8630,9493,
    10442,11487,12635,13899,15289,16818,18500,20350,22385,24623,27086,29794,32767]
  private static let adpcmIndex: [Int] = [-1,-1,-1,-1,2,4,6,8,-1,-1,-1,-1,2,4,6,8]

  @objc func startLocalAudio(_ host: String, port: NSNumber, initialTune: String, authSuffix: String,
                             wsBase: String) {
    let p = port.intValue
    if p <= 0 { return }
    let h = host.isEmpty ? "127.0.0.1" : host
    // authSuffix arrives as "&a=b&c=d" (built to append to an existing query); /ws/audio has no
    // query of its own, so the leading & becomes a ?.
    var q = ""
    if !authSuffix.isEmpty {
      q = "?" + (authSuffix.hasPrefix("&") ? String(authSuffix.dropFirst()) : authSuffix)
    }
    // ★★★ A FULL ws BASE WHEN WE HAVE ONE, because host+port CANNOT EXPRESS what this must now
    //     reach. A multi-radio VibeServer puts every radio behind `/r/<id>/…`, and a public one is
    //     served over https (so wss). Rebuilding "ws://host:port" here dropped BOTH: the audio
    //     socket went to the front door, which owns no radio, so the waterfall was perfect and
    //     there was no sound whatsoever (Stuart, 2026-08-12). The host:port form stays for local
    //     hardware on loopback, which has neither a prefix nor TLS.
    let base = wsBase.isEmpty ? "ws://\(h):\(p)"
                             : (wsBase.hasSuffix("/") ? String(wsBase.dropLast()) : wsBase)
    guard let url = URL(string: "\(base)/ws/audio\(q)") else { return }
    laTune = initialTune
    laUrl = url
    laAssert = !initialTune.isEmpty
    laTerminal = false
    laRetries = 0
    laWanted = true
    // ★★ THE ENGINE STARTS ON THE FIRST PACKET, NOT HERE — see onLocalAudioFrame. Starting it at
    //    connect left it running and pulling with nothing arriving yet, and that window is audible:
    //    a stutter on connect that settles once the stream catches up (Stuart, build 58).
    //    ★ This is also what iOS did BEFORE this pump existed — the JS reader called
    //      startExternalAudio on its first packet — so the AV session, remote commands, Now Playing
    //      and the volume observer are all set up at exactly the moment they always were. Deferring
    //      restores the arrangement background media controls were verified against; it does not
    //      invent a new one. (Android starts it upfront, which is why I copied that first.)
    openLocalAudioConn(reconnect: false)
  }

  /// The same socket address with a new query — a renewed admin ticket for the NEXT open only. The
  /// socket that is open now is left alone (the server decided admin when it accepted it).
  @objc func refreshLocalAudioAuth(_ authSuffix: String) {
    guard let cur = laUrl?.absoluteString, let r = cur.range(of: "/ws/audio") else { return }
    let q = authSuffix.isEmpty ? "" : "?" + (authSuffix.hasPrefix("&") ? String(authSuffix.dropFirst()) : authSuffix)
    if let url = URL(string: String(cur[..<r.lowerBound]) + "/ws/audio" + q) { laUrl = url }
  }

  /// Open (or reopen) the local audio socket to `laUrl`. `reconnect` = recovery, not a start: the
  /// hello `tune` is then sent only where the first open was allowed to send one (see laAssert).
  private func openLocalAudioConn(reconnect: Bool) {
    guard let url = laUrl else { return }
    stopLocalAudioConn()
    laGen &+= 1
    let gen = laGen
    if reconnect { notePath("local audio socket reopening") }
    // ★★★ TLS WHEN THE URL SAYS wss, AND THIS WAS HARDCODED `.tcp`. A VibeServer reached through
    //     its Cloudflare tunnel is wss on 443, so a plain-TCP NWConnection opened the socket and
    //     then spoke unencrypted WebSocket at a TLS endpoint: no handshake ever completed, the
    //     connection sat in `.waiting`, and NOTHING reached the server's log because nothing
    //     arrived. To the listener that is "no audio" — and no TUNING either, because tuning and
    //     every control ride this same socket — while the waterfall plays perfectly, since the
    //     spectrum socket is opened in JavaScript by React Native, which has always done TLS.
    //     Exactly the report: "still playing audio but not tuning", and on a fresh connect no
    //     audio at all (Stuart, 2026-08-23, on TestFlight against the XCover).
    //  ★★ THE OTHER TWO NWConnection SITES IN THIS FILE ALREADY DO THIS — line ~646 (FM-DX) and
    //     ~1558 (UberSDR audio); all three now share socketParams(for:). This one was written for the LOCAL
    //     shim on loopback, where plain ws is all there is, and never revisited when the same call
    //     started being pointed at a public tunnelled server. One place updated, the others quietly
    //     left behind — the same shape as the audio-socket bug this pump was built to fix.
    //  ★ Android was unaffected throughout: OkHttp reads the scheme from the URL, so there was
    //    never a decision to forget.
    let params = VibePowerModule.socketParams(for: url)   // ★ wss → TLS (+ the server's pin, GitHub #52)
    let wsOpts = NWProtocolWebSocket.Options()
    wsOpts.autoReplyPing = true
    params.defaultProtocolStack.applicationProtocols.insert(wsOpts, at: 0)
    let conn = NWConnection(to: .url(url), using: params)
    laConn = conn
    conn.stateUpdateHandler = { [weak self] state in
      guard let self, self.laGen == gen else { return }
      switch state {
      case .ready:
        NSLog("[VibePowerModule] local audio WS ready: %@", VibePowerModule.redactURL(url))
        self.sendEvent(withName: "VibeLocalAudioState", body: ["state": reconnect ? "ready (reopened)" : "ready"])
        self.clientNrConnectionOpen()   // ★★★ b101: values must arrive on THIS connection before NR runs here
        // ★★ The hello. A REOPEN on a shared dial says nothing — see laAssert.
        if !self.laTune.isEmpty && (!reconnect || self.laAssert) { self.sendLocalTune(self.laTune) }
        self.laReceive(conn, gen: gen)
      case .failed(let err):
        NSLog("[VibePowerModule] local audio WS failed: %@", "\(err)")
        self.sendEvent(withName: "VibeLocalAudioState", body: ["state": "failed: \(err)"])
        self.scheduleLocalAudioReconnect(gen: gen, why: "failed: \(err)")
      // ★★ WAITING IS THE ONE THAT WAS INVISIBLE. NWConnection sits in .waiting on a refused or
      //    unreachable endpoint and RETRIES QUIETLY — no failure, no bytes, nothing in the server's
      //    log because nothing ever completed a handshake. It presents to the user as "no audio"
      //    with everything else working, which is exactly the report.
      case .waiting(let err):
        NSLog("[VibePowerModule] local audio WS waiting: %@", "\(err)")
        self.sendEvent(withName: "VibeLocalAudioState", body: ["state": "waiting: \(err)"])
      case .cancelled:
        self.sendEvent(withName: "VibeLocalAudioState", body: ["state": "cancelled"])
      default:
        break
      }
    }
    conn.start(queue: wsQueue)
  }

  /* ★★★ A DEAD SOCKET IS REOPENED — ONCE PER DEATH, WITH A BACK-OFF.
   *  Reached from `.failed`, a receive error, a server close and the end of the stream, several of
   *  which can fire for ONE death: the first to land on main bumps laGen and the rest find a stale
   *  generation. Main, because laGen/laConn are otherwise touched there and on the bridge queue —
   *  never on wsQueue, where these callbacks arrive.
   *  ★★ NOT after a refusal. The shim tells a refused or ended listener WHY on this socket (busy,
   *     evicted, cooldown…) and every client treats that as terminal; retrying would hammer a busy
   *     radio and disturb whoever now holds it. JS shows the card and owns the next step.
   *  ★ Same URL, same session id, same credentials — the server re-affirms our slot rather than
   *    meeting a stranger (see the session-identity note in SDRScreen). */
  private func scheduleLocalAudioReconnect(gen: Int, why: String) {
    DispatchQueue.main.async { [weak self] in
      guard let self, self.laWanted, self.laGen == gen else { return }
      self.laGen &+= 1                      // supersede this connection's remaining callbacks
      let next = self.laGen
      self.laConn?.cancel()
      self.laConn = nil
      if self.laTerminal {
        NSLog("[VibePowerModule] local audio socket ended (%@) after a refusal — not reopening", why)
        self.notePath("local audio socket ended after a refusal — not reopening")
        return
      }
      let attempt = self.laRetries
      self.laRetries += 1
      let delay = min(15.0, 2.0 * pow(2.0, Double(min(attempt, 3))))   // 2, 4, 8, 15, 15…
      NSLog("[VibePowerModule] local audio socket lost (%@) — reopening in %.0f s", why, delay)
      self.notePath("local audio socket lost (\(why)) — reopening in \(Int(delay)) s")
      VibeCrumbs.log("audio local socket lost (\(why)) — reopening in \(Int(delay)) s")
      DispatchQueue.main.asyncAfter(deadline: .now() + delay) { [weak self] in
        guard let self, self.laWanted, self.laGen == next else { return }
        self.openLocalAudioConn(reconnect: true)
      }
    }
  }

  /** ★★★ IS THE LOCAL AUDIO SOCKET ACTUALLY DELIVERING? Asked at the moments a person would find a
   *  dead one — the app coming back to the front (JS), and an unmute (the banner, the lock-screen ▶,
   *  an interruption ending). The server sends a frame every ~20 ms whether or not we play it —
   *  frames keep arriving while muted, feedExternal* just drops them — so two seconds of NOTHING
   *  after asking is a dead or half-open socket: iOS suspended us, the server reaped the session,
   *  and a TCP flow that was never closed never says so. Reopen it once; a further death is
   *  scheduleLocalAudioReconnect's.
   *  ★ Deferred, never judged on the spot: the instant we return to the foreground the last frame is
   *    necessarily old even on a healthy socket, and a reopen it did not need costs a gap.
   *  ★ A reopen during a DAB re-acquisition is harmless — the spectrum socket still holds our place,
   *    so the server is never left with nobody and does not tear the ensemble down. */
  @objc func reviveLocalAudio() {
    DispatchQueue.main.async { [weak self] in self?.checkLocalAudioAlive(why: "app returned to the foreground") }
  }

  /// Main thread.
  private func checkLocalAudioAlive(why: String) {
    guard laWanted, !laTerminal else { return }
    laReviveGen &+= 1
    let rg = laReviveGen
    let asked = ProcessInfo.processInfo.systemUptime
    DispatchQueue.main.asyncAfter(deadline: .now() + 2.0) { [weak self] in
      guard let self, self.laWanted, !self.laTerminal, self.laReviveGen == rg else { return }
      if self.laFrameStamp() >= asked { return }          // frames are flowing — nothing to do
      NSLog("[VibePowerModule] no local audio for 2 s after: %@ — reopening the socket", why)
      self.notePath("no local audio 2 s after \(why) — reopening the socket")
      VibeCrumbs.log("audio local socket silent after \(why) — reopening")
      self.laRetries = 0
      self.openLocalAudioConn(reconnect: true)
    }
  }

  /// ★★ V12 TWO SERVERS: say something on the local audio socket WITHOUT it becoming the tune a reopen repeats — the
  /// card's "I'm still here" (a ping) on a background server. A person's tap, never automatic.
  @objc func sendLocalText(_ json: String) {
    guard let conn = laConn, let data = json.data(using: .utf8) else { return }
    let meta = NWProtocolWebSocket.Metadata(opcode: .text)
    let ctx  = NWConnection.ContentContext(identifier: "text", metadata: [meta])
    conn.send(content: data, contentContext: ctx, isComplete: true, completion: .contentProcessed { _ in })
  }

  /* ★★ V12 PRESENCE — THE GOODBYE AT TERMINATION (Stuart 2026-11-24: "i also closed down the app a minute ago but its
   *  still holding a slot"). A VibeServer holds a session whose sockets all drop for three minutes, because a suspended
   *  phone looks the same as a closed app. JS says `leave` when the person leaves the server screen (VibeServerWsClient
   *  .destroy), but a QUIT — swiped from the switcher while still running (background audio), or the Mac app quitting —
   *  never reaches JS, and in the background JS has already closed its spectrum socket anyway. So the audio pump says
   *  it here, on the one VibeServer socket still open, and the server releases the place at once.
   *  ★ applicationWillTerminate ONLY — never sceneDidDisconnect, which iOS also does on its own account to a running
   *    app (see VibeWatchModule.sceneDisconnected); a goodbye there would end a session that is still listening.
   *  ★ Bounded: waits at most 0.4 s for the frame to be handed to the network (the completion runs on wsQueue, so the
   *    main thread waiting here cannot deadlock it). A suspended app never runs this — that is the case the hold is for.
   *  Main thread. */
  @objc static func goodbyeAtTermination() {
    guard let m = shared, m.laWanted, let conn = m.laConn,
          let data = "{\"type\":\"leave\"}".data(using: .utf8) else { return }
    m.laWanted = false   // ★ nothing reopens it now
    let done = DispatchSemaphore(value: 0)
    let meta = NWProtocolWebSocket.Metadata(opcode: .text)
    let ctx  = NWConnection.ContentContext(identifier: "leave", metadata: [meta])
    conn.send(content: data, contentContext: ctx, isComplete: true, completion: .contentProcessed { _ in done.signal() })
    let sent = done.wait(timeout: .now() + 0.4) == .success
    NSLog("[VibePowerModule] terminating — told the server we are leaving (%@)", sent ? "sent" : "timed out")
  }

  /** ★ beta73: the server's own dial becomes the hello a reconnect replays — NOT sent (LocalAudioPlayer's
   *  serverDial effect). A replayed stale tune put an ISM band back on an old frequency after every background. */
  @objc func noteLocalTune(_ json: String) {
    if !json.isEmpty && laAssert { laTune = json }   // ★ a shared dial replays nothing anyway (laAssert)
  }

  @objc func sendLocalTune(_ json: String) {
    laTune = json
    guard let conn = laConn, let data = json.data(using: .utf8) else { return }
    let meta = NWProtocolWebSocket.Metadata(opcode: .text)
    let ctx  = NWConnection.ContentContext(identifier: "tune", metadata: [meta])
    conn.send(content: data, contentContext: ctx, isComplete: true, completion: .contentProcessed { _ in })
  }

  @objc func stopLocalAudio() {
    // ★ Withdraw the licence to reconnect FIRST, so a reopen already queued finds nothing to do.
    laWanted = false
    // ★ A fresh session starts with a fresh cushion — see scheduleOut's pre-roll.
    audioQ.async { [weak self] in
      self?.preRoll = 0
      self?.preRollBufs.removeAll(keepingCapacity: true)
      self?.queuedSeconds = 0
    }
    stopLocalAudioConn()
    stopExternalAudio()
  }

  private func stopLocalAudioConn() {
    laGen &+= 1              // supersede every in-flight callback
    laConn?.cancel()
    laConn = nil
  }

  private func laReceive(_ conn: NWConnection, gen: Int) {
    conn.receiveMessage { [weak self] (data, context, _, error) in
      guard let self, self.laGen == gen, self.laConn === conn else { return }
      // ★★★ THIS AND THE TWO EXITS BELOW WERE SILENT RETURNS — the fault described at laWanted.
      if let error { self.scheduleLocalAudioReconnect(gen: gen, why: "receive error: \(error)"); return }
      let op = (context?.protocolMetadata(definition: NWProtocolWebSocket.definition)
                as? NWProtocolWebSocket.Metadata)?.opcode
      // ★ The shim explains a refusal in TEXT on this socket before it closes — note it, so the
      //   close that follows is not retried (laTerminalTypes).
      // ★★ V12 TWO SERVERS: every text frame to JS too — rare (refusals, STILL LISTENING?), never audio.
      if op == .text, let data, data.count < 4096, let txt = String(data: data, encoding: .utf8) {
        self.sendEvent(withName: "VibeLocalAudioText", body: ["text": txt])
      }
      if op == .text, let data,
         let obj = try? JSONSerialization.jsonObject(with: data) as? [String: Any],
         let type = obj["type"] as? String, Self.laTerminalTypes.contains(type) {
        NSLog("[VibePowerModule] local audio socket: the server said '%@' — will not reopen", type)
        self.laTerminal = true
      }
      if op == .binary, let data {
        self.laLock.lock(); self.laLastFrameAt = ProcessInfo.processInfo.systemUptime; self.laLock.unlock()
        if self.laRetries != 0 { DispatchQueue.main.async { self.laRetries = 0 } }   // main owns it
        // ★ COUNT EVERY BYTE THAT CROSSED THE LINK, before anything can drop the frame — the JS
        //   reader this replaces counted at exactly this point, and for the same reason.
        //   Reported at ~2 Hz rather than per packet: the meter updates about once a second, and
        //   fifty bridge events a second to feed it would reintroduce what the pump just removed.
        self.laBytes += data.count
        let now = Date()
        if now.timeIntervalSince(self.laBytesAt) >= 0.5 {
          let n = self.laBytes
          self.laBytes = 0
          self.laBytesAt = now
          self.sendEvent(withName: "VibeLocalAudioBytes", body: ["bytes": n])
        }
        self.onLocalAudioFrame(data)
      }
      if op == .close { self.scheduleLocalAudioReconnect(gen: gen, why: "closed by the server"); return }
      // ★ End of stream with no close frame — a peer that simply went away. Re-arming here would
      //   wait on a connection that can never deliver again.
      if let ctx = context, ctx.isFinal {
        self.scheduleLocalAudioReconnect(gen: gen, why: "stream ended"); return
      }
      self.laReceive(conn, gen: gen)
    }
  }

  private func onLocalAudioFrame(_ raw: Data) {
    // ★★ REBASE TO A 0-INDEXED BUFFER FIRST. A Data may be a SLICE whose startIndex is not zero,
    //    and subscripting it as if it were reads the wrong bytes — which here would not crash, it
    //    would just produce noise, and noise gets blamed on the radio. Copying a ~2-8 KB frame is
    //    nothing beside the base64 round trip this whole pump exists to delete.
    let b = [UInt8](raw)
    guard b.count > 6 else { return }
    let channels = Int(b[0]) == 2 ? 2 : 1
    var format   = Int(b[1])
    /* ★★★ b101 FORMAT 6 = format 3/0 with the server's per-frame NR values in front (vibe_nr_side.h) — only ever sent to a
     *  socket that asked (nrside=1). Unwrapped here; the values drive the client NR on audioQ (clientNrProcess). */
    var off = 6
    var side: ClientNrSide? = nil
    if format == ClientNrSide.format {
      guard let p = ClientNrSide.parse(b) else { return }
      side = p; format = p.inner; off = p.payloadOffset
      guard format == 3 || format == 0 else { return }
    }
    if format == 0 || format == 3 { clientNrNoteFrame(hasValues: side != nil) }
    // ★★★ V12 PER-VFO RECORDING (format 5): one VFO's own audio, sent only while this listener records it (or holds a
    //     record buffer for it) — never played; its track decodes and writes it on its own queue (VibeVfoTrack).
    if format == 5 {
      guard b.count > 8 else { return }
      let v = Int(b[6])
      if v >= 0 && v <= 2 { VibeVfoTrack.tracks[v].feed(b) }   // ★★ V12 2 = the clean minute (EXPORT FOR ANALYSIS)
      return
    }
    let rate = Int(b[2]) | (Int(b[3]) << 8) | (Int(b[4]) << 16) | (Int(b[5]) << 24)
    // ★★★ Refused HERE, before the engine start, Opus, PCM and ADPCM paths all see it — a rate at
    //     or above 2^31 used to reach Int32(...) in feedExternalOpus and trap.
    guard VibePowerModule.audioRateOK(Double(rate)) else { return }

    // ★ First audio starts the engine, at the rate the STREAM is actually using rather than an
    //   assumed 48k. feedExternalPcm/Opus both refuse while externalAudio is false, so this must
    //   happen before the feed below, not after it.
    // ★★★ ON MAIN, NEVER ON THIS QUEUE — THIS CRASHED THE APP (Stuart, 2026-08-16, build 134).
    //     `startExternalAudio` begins with `stopEngine()`, which sends `stop()` to the player node
    //     and the engine. This runs on the WS queue, while every other engine lifecycle call in
    //     this file hops to main — the mute path, the route-change observer, the config-change
    //     restart. So two threads tore at one AVAudioEngine, and AVFAudio aborted inside its own
    //     attach/engine lock:
    //         std::__1::recursive_mutex::lock()  →  __throw_system_error  →  abort
    //         AVAudioNodeImplBase::GetAttachAndEngineLock()  ←  -[AVAudioPlayerNode stop]
    //     ★★ AND IT IS UNCATCHABLE. That is a C++ exception thrown through Objective-C frames, so
    //        it terminates rather than surfacing anywhere Swift could `try`. Exactly the property
    //        that makes the sibling `play()`-on-a-stopped-engine crash unfixable after the fact:
    //        the ONLY defence is never to make the call from two threads.
    // ★ The frame that discovers the engine is missing is dropped rather than fed into one that
    //   does not exist yet. It is a few milliseconds at the very start of a stream, and inaudible;
    //   `laEngineStarting` stops the next thousand frames each asking for their own engine while
    //   the first request is still in flight.
    if !externalAudio {
      if !laEngineStarting {
        laEngineStarting = true
        let r = rate
        DispatchQueue.main.async {
          self.startExternalAudio(NSNumber(value: r), pauseMode: "resume")
          self.laEngineStarting = false
        }
      }
      return
    }

    switch format {
    case 3:
      feedExternalOpus(Data(b[off...]), sampleRate: rate, channels: channels, nrSide: side)
    case 0:
      if let side {   // ★★★ b101: the values' PCM is processed on audioQ (the NR's one thread), then fed as before
        var pcm = [Int16](repeating: 0, count: (b.count - off) / 2)
        for i in 0..<pcm.count { pcm[i] = Int16(bitPattern: UInt16(b[off + 2*i]) | (UInt16(b[off + 2*i + 1]) << 8)) }
        let st = channels == 2
        audioQ.async { [weak self] in
          guard let self else { return }
          pcm.withUnsafeMutableBufferPointer { bp in self.clientNrProcess(bp.baseAddress!, frames: bp.count / (st ? 2 : 1), ch: st ? 2 : 1, sr: Int32(rate), side: side) }
          pcm.withUnsafeBufferPointer { buf in self.feedExternalPcm(Data(buffer: buf), sampleRate: Double(rate), stereo: st) }
        }
      } else {
        feedExternalPcm(Data(b[off...]), sampleRate: Double(rate), stereo: channels == 2)
      }
    case 1, 2:
      guard b.count > 8 else { return }
      let count = Int(b[6]) | (Int(b[7]) << 8)
      guard count > 0 else { return }
      let nb = (count + 1) / 2
      let mid = adpcmDecode(b, offset: 8, count: count)
      var pcm: [Int16]
      if format == 2 && b.count >= 8 + 4 + nb + 4 + nb {
        let side = adpcmDecode(b, offset: 8 + 4 + nb, count: count)
        pcm = [Int16](repeating: 0, count: count * 2)
        for i in 0..<count {
          let m = Int(mid[i]), sd = Int(side[i])
          pcm[i*2]   = Int16(max(-32768, min(32767, m + sd)))
          pcm[i*2+1] = Int16(max(-32768, min(32767, m - sd)))
        }
      } else {
        pcm = mid
      }
      pcm.withUnsafeBufferPointer { buf in
        feedExternalPcm(Data(buffer: buf), sampleRate: Double(rate), stereo: format == 2)
      }
    default:
      break   // an unknown format is dropped, never guessed at — see the note above
    }
  }

  /// IMA-ADPCM, ported from VibeStreamService.adpcmDecodeBlock. The two MUST stay identical.
  private func adpcmDecode(_ b: [UInt8], offset off: Int, count: Int) -> [Int16] {
    guard b.count >= off + 4 else { return [] }
    var predictor = Int(Int16(truncatingIfNeeded: Int(b[off]) | (Int(b[off+1]) << 8)))
    var index = max(0, min(88, Int(b[off+2])))
    var out = [Int16](repeating: 0, count: count)
    var bi = off + 4
    var s = 0
    while s < count && bi < b.count {
      let byte = Int(b[bi]); bi += 1
      var half = 0
      while half < 2 && s < count {
        let nib = (half == 0) ? (byte & 0x0F) : ((byte >> 4) & 0x0F)
        let step = VibePowerModule.adpcmStep[index]
        var diff = step >> 3
        if nib & 1 != 0 { diff += step >> 2 }
        if nib & 2 != 0 { diff += step >> 1 }
        if nib & 4 != 0 { diff += step }
        if nib & 8 != 0 { diff = -diff }
        predictor = max(-32768, min(32767, predictor + diff))
        index = max(0, min(88, index + VibePowerModule.adpcmIndex[nib]))
        out[s] = Int16(predictor); s += 1
        half += 1
      }
    }
    return out
  }

  // ── Transport B: URLSessionWebSocketTask (legacy, iOS 26 path) ───────────
  private func openAudioWsURLSession(baseUrl: String, frequency: Int, mode: String, uuid: String) {
    guard let url = audioWsURL(baseUrl: baseUrl, frequency: frequency, mode: mode, uuid: uuid) else {
      NSLog("[VibePowerModule] bad WS URL from base: %@", baseUrl); return
    }
    NSLog("[VibePowerModule] opening audio WS (URLSession): %@", VibePowerModule.redactURL(url))
    wsUsingNW = false
    // ★ GitHub #52: the delegate answers ONLY server-trust challenges, and hands every one back to the system unless
    //   it is a refused certificate matching this host:port's pin (VibeTlsSessionDelegate).
    let session = URLSession(configuration: .default, delegate: VibeTlsSessionDelegate(), delegateQueue: nil)
    wsSession = session
    let task = session.webSocketTask(with: url)
    wsTask = task
    wsNeedsTuneAssert = true
    wsBaseSr = 0
    srFlipCount = 0
    task.resume()
    receiveLoopURLSession(task: task)
  }

  private func audioWsURL(baseUrl: String, frequency: Int, mode: String, uuid: String) -> URL? {
    var s = baseUrl.trimmingCharacters(in: .whitespaces)
    if s.hasPrefix("https://") { s = "wss://" + s.dropFirst(8) }
    else if s.hasPrefix("http://") { s = "ws://" + s.dropFirst(7) }
    s = s.trimmingCharacters(in: CharacterSet(charactersIn: "/"))
    /* ★★★ THE URL NEVER STATES A FREQUENCY — NOT EVEN ON A FIRST CONNECT. It used to state one when
     *  `wsEverConnected` was false, and startAudioEngine cleared that flag, so an ENGINE RESTART
     *  re-imposed this client's stale copy on a dial somebody else was using. Measured 2026-09-20:
     *  a tune to 97.2 on the iPhone snapped back to the Mac's stale 96.6 within 10 ms, twice.
     *  ★★ Stuart: "The app should have always taken the servers word as gospel and never tried to
     *     force itself." The server owns the dial; we adopt it. Only a USER ACTION transmits.
     *  ★ Mirror of VibeStreamService.wsUrl() — one rule, two readers: change both or neither. */
    /* ★★★ …EXCEPT THAT THIS ENGINE ONLY EVER TALKS TO UberSDR (2026-09-22). `/ws?` is UberSDR's audio
     *  endpoint — a VibeServer serves /ws/audio through LocalAudioPlayer and never sees this socket —
     *  and UberSDR gives EVERY listener their OWN VFO, tuned from this URL at session start. With no
     *  frequency it started us on its default (FT8) while the app showed the remembered MW tune.
     *  Stuart: "it says I am tuned to the MW band yet the audio is FT8". There is no shared dial on
     *  UberSDR to protect, so the frequency goes back in. Nothing else of 3a23642a is undone.
     *  ★ Mirror of VibeStreamService.wsUrl() — one rule, two readers: change both or neither. */
    var path = "/ws?user_session_id=\(uuid)&format=opus&version=2"
    if currentFreq > 0 {
      path += "&frequency=\(currentFreq)&mode=\(currentMode)"
    }
    /* ★★★ AND THE FILTER, FOR THE SAME REASON THE FREQUENCY IS HERE. The server reads
     *  `bandwidthLow`/`bandwidthHigh` from this query (websocket.go ~650-672) and applies them as
     *  ONE command with the channel create (~779, and the comment there explains why it must be
     *  one: radiod's per-channel queue holds a single entry). Sent afterwards as a message it still
     *  lands, but the session opens on the mode default first — and if the socket dies before we
     *  send, a custom filter is simply gone while the UI still shows it.
     *  ★★ Bandwidth is the ONLY other thing on this URL that the reopen used to lose outright; the
     *     rest is replayed (see replaySessionCommands). `min_snr` joins it because it is a query
     *     parameter too (~683) and a gate that opens late is audible.
     *  ★ Wide-IQ modes (iq48/96/192/384) ignore URL bandwidth server-side (~677), so no special
     *    case is needed here — the server drops it.
     *  ★ Mirror of VibeStreamService.wsUrl() — one rule, two readers: change both or neither. */
    wsSessionLock.lock()
    let bw = wsSessionBw
    let minSnr = wsSessionMinSnr
    wsSessionLock.unlock()
    /* ★★★ AND ONLY WITHIN THE SERVER'S RANGE, OR THERE IS NO SESSION AT ALL. UberSDR does not
     *  ignore an out-of-range bandwidth on the URL — it REFUSES THE CONNECTION and returns
     *  ("bandwidthLow %d Hz out of range (±12000 Hz)", websocket.go:648-666). So a remembered wide
     *  filter would cost the listener their audio entirely, which is far worse than the default
     *  filter this is here to preserve. Out of range: leave it off and let the mode default stand.
     *  ★ A bypass password lifts the limit server-side, but we cannot know that from here. */
    if let bw, abs(bw.low) <= 12_000, abs(bw.high) <= 12_000 {
      path += "&bandwidthLow=\(bw.low)&bandwidthHigh=\(bw.high)"
    }
    // -999 is the server's "disabled", which is also its default — nothing to restate.
    if let minSnr, minSnr > -999 {
      path += "&min_snr=\(minSnr)"
    }
    // ★★★ NAME OURSELVES HERE TOO, BECAUSE THIS SOCKET USUALLY ARRIVES FIRST. The JS client delays
    //     the spectrum socket a second to let the session register, so it is THIS one that claims
    //     the occupant slot — and it was anonymous, so the server stamped an empty agent and the
    //     owner's admin page listed a VibeSDR session as "browser / unknown" while the connection
    //     log, written from the spectrum socket, named it correctly (Stuart, 2026-08-14). A query
    //     parameter is the only thing a WebSocket client can always control; the header is not ours
    //     to set (see UberSDRClient's CLIENT_Q).
    // ★ Same shape as the JS USER_AGENT — operators write filter rules against this string, so only
    //   the version may move.
    let ver = (Bundle.main.infoDictionary?["CFBundleShortVersionString"] as? String) ?? "10"
    if let c = "VibeSDR/\(ver) (+https://vibesdr.net)"
        .addingPercentEncoding(withAllowedCharacters: .alphanumerics) {
      path += "&client=\(c)"
    }
    if !bypassPassword.isEmpty,
       let pw = bypassPassword.addingPercentEncoding(withAllowedCharacters: .urlQueryAllowed) {
      path += "&password=\(pw)"
    }
    // ★ Already percent-safe and already carrying its leading '&' — it is the same string the
    //   spectrum socket appends, built once in JS so the two cannot disagree about the credential.
    path += adminSuffix
    return URL(string: s + path)
  }

  private func receiveLoopURLSession(task: URLSessionWebSocketTask) {
    task.receive { [weak self] result in
      guard let self, self.isRunning, self.wsTask === task else { return }
      switch result {
      case .success(let msg):
        switch msg {
        case .data(let data):
          if self.onAudioData(data) { return }   // cycled → new receive loop owns
        case .string(let text):
          // dsp_filters / dsp_status / dsp_error etc. — JS owns the server-NR
          // UI, so forward every text message up as an event.
          self.sendEvent(withName: "VibeWsText", body: ["text": text])
        @unknown default: break
        }
        self.receiveLoopURLSession(task: task)

      case .failure(let err):
        NSLog("[VibePowerModule] ws error: %@ — reconnecting in 2s", err.localizedDescription)
        guard self.isRunning else { return }
        DispatchQueue.main.asyncAfter(deadline: .now() + 2) {
          // ★ `wsUsingNW`, not the compile-time toggle: this reconnect belongs to whichever
          //   transport is LIVE. Asking the static flag disabled it entirely for a socket that had
          //   fallen back to URLSession — the fallback would have worked once and never recovered.
          guard self.isRunning, !self.wsUsingNW else { return }
          // MUST reconnect with the SAME session uuid — audio extensions
          // (decoders) and the spectrum WS are keyed to it server-side. A
          // fresh UUID here silently orphans them ("no active audio session").
          self.openAudioWs(
            baseUrl: self.currentBase,
            frequency: self.currentFreq,
            mode: self.currentMode,
            uuid: self.currentUuid
          )
        }
      }
    }
  }

  /// Transport-agnostic text send (tune asserts, DSP commands). No-op unless the
  /// active socket is connected.
  private func sendWsText(_ text: String) {
    // ★★ Capture BEFORE the connected-guards below: a command sent while the socket is down is
    //    exactly the one that must survive to the next one, and both branches drop it silently.
    noteSessionCommand(text)
    sendWsTextRaw(text)
  }

  /// The send itself, without the session-state capture — so a replay does not re-record what it
  /// is replaying.
  private func sendWsTextRaw(_ text: String) {
    if wsUsingNW {
      guard let conn = wsConn, wsReady, let data = text.data(using: .utf8) else { return }
      let md  = NWProtocolWebSocket.Metadata(opcode: .text)
      let ctx = NWConnection.ContentContext(identifier: "send", metadata: [md])
      conn.send(content: data, contentContext: ctx, isComplete: true,
                completion: .contentProcessed { err in
                  if let err { NSLog("[VibePowerModule] ws send error: %@", "\(err)") }
                })
    } else {
      guard let task = wsTask, task.state == .running else { return }
      task.send(.string(text)) { err in
        if let err { NSLog("[VibePowerModule] ws send error: %@", err.localizedDescription) }
      }
    }
  }

  /* ★★★ THE SESSION STATE IS WHAT WE LAST SAID, NOT A NEW API. Deliberately captured here rather
   *  than by asking JS to re-send on reconnect: the JS side does not know when native reopens the
   *  socket (the sr-flip cycle and the watchdog are native-only), and a second source of truth is
   *  how the tune ended up with two stale copies fighting over one dial (see _routeTune's note in
   *  UberSDRWsClient.ts).
   *  ★★ Only UberSDR's `/ws?` audio socket reaches here. A VibeServer serves /ws/audio through
   *     LocalAudioPlayer and never opens this one, so none of this can touch a shared dial — and
   *     note that NOTHING here replays a `tune`: frequency and mode ride the URL, and no re-assert
   *     is reintroduced (see audioWsURL). */
  private func noteSessionCommand(_ text: String) {
    guard let d = text.data(using: .utf8),
          let obj = (try? JSONSerialization.jsonObject(with: d)) as? [String: Any],
          let type = obj["type"] as? String else { return }
    wsSessionLock.lock()
    defer { wsSessionLock.unlock() }
    switch type {
    case "tune":
      // Frequency/mode are held in currentFreq/currentMode and go out on the URL. A `tune` that
      // carries filter edges is the bandwidth command (sendBandwidth) — that half we must keep.
      if let low = obj["bandwidthLow"] as? Int, let high = obj["bandwidthHigh"] as? Int {
        wsSessionBw = (low, high)
      }
    case "set_audio_gate":
      if let v = obj["min_snr"] as? Double { wsSessionMinSnr = v }
      else if let v = obj["min_snr"] as? Int { wsSessionMinSnr = Double(v) }
      wsSessionCmds[type] = text
    case "set_squelch", "set_agc", "set_dsp", "set_dsp_params", "set_mute", "set_min_margin":
      wsSessionCmds[type] = text
    default:
      // ★ `ping`, `get_dsp_filters` and anything else are one-shot questions, not state. Replaying
      //   them would be noise at best. An unrecognised command is NOT remembered on purpose: a
      //   guess at what is state is worse than a known gap.
      break
    }
  }

  /// Replay the session state the URL could not carry. Called once per socket, from the first
  /// audio packet — a 101 and a `.ready` are equally true of a socket the server is about to drop,
  /// and a send into that window is lost with no error.
  private func replaySessionCommands() {
    wsSessionLock.lock()
    let cmds = wsSessionCmds
    wsSessionLock.unlock()
    guard !cmds.isEmpty else { return }
    // ★ Fixed order, not dictionary order: `set_dsp_params` means nothing until the filter it
    //   belongs to has been selected by `set_dsp`.
    for type in ["set_mute", "set_agc", "set_squelch", "set_audio_gate",
                 "set_min_margin", "set_dsp", "set_dsp_params"] {
      if let t = cmds[type] { sendWsTextRaw(t) }
    }
    NSLog("[VibePowerModule] replayed %d session command(s) on the new audio WS", cmds.count)
  }

  private func sendWsJson(_ obj: [String: Any]) {
    guard let data = try? JSONSerialization.data(withJSONObject: obj),
          let str  = String(data: data, encoding: .utf8) else { return }
    sendWsText(str)
  }

  // MARK: - Engine

  /// ★★★ ENGINE LIFECYCLE IS MAIN-THREAD ONLY, and this is the net rather than the rule. A
  ///     background caller reaching `stop()` while main is rebuilding the engine made AVFAudio
  ///     abort inside its own attach lock — a C++ exception through ObjC frames, so nothing could
  ///     catch it and the app simply died (build 134). One stray call site was enough.
  /// ★★ Rerouted rather than asserted: an assertion would trade a crash for a crash. Every real
  ///    caller is already on main, so this costs nothing and closes the door on the next one.
  private func stopEngine() {
    if !Thread.isMainThread { DispatchQueue.main.async { self.stopEngine() }; return }
    isRunning = false
    // ★ The real audio has gone — whatever was holding the keep-alive may need it again.
    //   See vibeSetRealAudioPlaying: two AVAudioEngines on one session is the fault this avoids.
    vibeSetRealAudioPlaying(false)
    // Reset external mode so switching OWRX→UberSDR doesn't leave us in external
    // mode (which made UberSDR pause take the external release path).
    // startExternalAudio re-sets it true right after its stopEngine() call.
    externalAudio = false
    fmdxAudio = false
    externalPauseMode = "release"
    healthTimer?.invalidate()
    healthTimer = nil
    healTimer?.invalidate()
    healTimer = nil
    stopPathMonitor()
    closeAudioWs()
    closeFmdxWs()
    destroyDecoder()
    recArmed = false
    audioQ.async { [weak self] in
      guard let self else { return }
      self.recWriteQ.async { self.recFile = nil }  // closing the AVAudioFile finalises the .m4a — after queued writes
      self.converter = nil
      self.converterInFmt = nil
      self.dspRate = 0      // force DSP engine rebuild on next session
    }
    playerNode?.stop()
    audioEngine?.stop()
    playerNode  = nil
    audioEngine = nil
    audioFormat = nil
    MPNowPlayingInfoCenter.default().nowPlayingInfo = nil
  }

  private func configureAVSession() {
    do {
      let s = AVAudioSession.sharedInstance()
      try s.setCategory(.playback, mode: .default)
      try s.setActive(true)
      NSLog("[VibePowerModule] AVAudioSession active")
    } catch {
      NSLog("[VibePowerModule] AVAudioSession error: %@", error.localizedDescription)
    }
    NotificationCenter.default.addObserver(
      forName: AVAudioSession.interruptionNotification, object: nil, queue: nil
    ) { [weak self] note in
      guard let self else { return }
      let type = note.userInfo?[AVAudioSessionInterruptionTypeKey] as? UInt
      if type == AVAudioSession.InterruptionType.began.rawValue, self.pageOpen {
        // ★ A page we opened is playing (see setPageOpen): go quiet, disconnect nothing.
        DispatchQueue.main.async {
          self.pageDucked = true
          self.pageFade?.invalidate(); self.pageFade = nil
          self.audioEngine?.mainMixerNode.outputVolume = 0
        }
      } else if type == AVAudioSession.InterruptionType.began.rawValue {
        // Something grabbed the audio session — could be transient (Siri in the
        // car, a phone call) or persistent (a Mac took the shared AirPods). iOS
        // pauses us; sync our state so the UI shows muted. NB this calls
        // disconnectForPause() → isRunning=false, so .ended must NOT gate on it.
        guard self.isRunning else { return }
        DispatchQueue.main.async {
          if !self.isMuted { self.setMuted(true); self.interruptMuted = true }
        }
      } else if type == AVAudioSession.InterruptionType.ended.rawValue, self.pageDucked {
        // ★ The page's clip has finished — whatever .shouldResume says, this mute was ours to lift.
        DispatchQueue.main.async { if self.pageDucked { self.pageUnduck() } }
      } else if type == AVAudioSession.InterruptionType.ended.rawValue {
        // Only auto-resume when iOS says the interruption was transient
        // (.shouldResume) — e.g. Siri voice tuning in CarPlay. Without this the
        // Siri interruption disconnected VibeSDR and it sat dead until a manual
        // Play. A persistent takeover (no .shouldResume) still waits for Play.
        let opts = note.userInfo?[AVAudioSessionInterruptionOptionKey] as? UInt ?? 0
        let shouldResume = (opts & AVAudioSession.InterruptionOptions.shouldResume.rawValue) != 0
        guard shouldResume else { return }
        try? AVAudioSession.sharedInstance().setActive(true)
        DispatchQueue.main.async {
          if self.dataSaverDisconnected {
            self.setMuted(false)   // full reconnect, identical to pressing ▶
          } else if self.fmdxAudio && self.isMuted {
            self.setMuted(false)   // FM-DX mutes in place on interruption → unmute to resume
          } else if self.externalAudio && self.externalPauseMode == "resume" && self.isMuted
                    && self.interruptMuted {
            /* ★★ A VibeServer / local dongle mutes IN PLACE on interruption too, and nothing
             *  unmuted it — so the V2.2.1 Siri-in-the-car fix never reached this path, and a
             *  transient interruption left it muted until somebody found the banner. Only when the
             *  INTERRUPTION muted it: a pause the listener chose stays paused. setMuted(false) also
             *  checks the socket survived (checkLocalAudioAlive). */
            self.setMuted(false)
          } else if !self.isMuted && !self.quiet {
            try? self.audioEngine?.start(); self.playerNode?.play()
          }
        }
      }
    }
    // Car-audio route → gates band-aware auto mode/step on iPhone. Works through
    // the normal media route (CarPlay or car Bluetooth) with no CarPlay
    // entitlement; emits VibeCarConnected on every route change.
    NotificationCenter.default.addObserver(
      forName: AVAudioSession.routeChangeNotification, object: nil, queue: nil
    ) { [weak self] _ in self?.emitCarConnected(); self?.recheckSpatialRoute() }
    emitCarConnected()
  }

  /** ★★ 12-22 SPATIAL SOUND FOLLOWS THE OUTPUT (Stuart: "I unplug the steelseries and move back to the mac speakers"). The
   *  engine's own configuration-change rebuild normally re-decides; this is the belt to it — on any route change, if
   *  the choice (Apple's renderer ↔ H6) would differ, rebuild the engine the same way. */
  private func recheckSpatialRoute() {
    guard VibePowerModule.runsOnMac, VibeSpatialPlayerNode.upmixMode != 0 else { return }
    onMain {
      guard let e = self.audioEngine else { return }
      let want = VibePowerModule.decidePath(outCh: Int(e.outputNode.outputFormat(forBus: 0).channelCount))
      if want != VibePowerModule.spatialPath { self.rebuildForSpatial(why: "output changed") }
    }
  }

  private func isCarAudioRoute() -> Bool {
    return AVAudioSession.sharedInstance().currentRoute.outputs.contains {
      $0.portType == .carAudio
    }
  }

  private var lastCarConnected: Bool?
  private func emitCarConnected() {
    let connected = isCarAudioRoute()
    if connected == lastCarConnected { return }   // de-dupe route-change spam
    lastCarConnected = connected
    sendEvent(withName: "VibeCarConnected", body: ["connected": connected])
  }

  private func startEngine() {
    // ★ Same rule as stopEngine — attaching a node touches the same lock that stopping one does.
    if !Thread.isMainThread { DispatchQueue.main.async { self.startEngine() }; return }
    /* ★★★ AND THE SILENT KEEP-ALIVE LOOP STANDS DOWN. It exists only to make iOS count us as an
     *   audio app in the seconds before this engine exists; from here on THIS engine does that.
     *   Left running it is a SECOND AVAudioEngine on the same session — see the note in
     *   VibeSilentAudio — which is exactly the sort of contention that produces stutter and
     *   dropouts, and it never stopped while Buddy was on the wrist. */
    vibeSetRealAudioPlaying(true)
    let engine = AVAudioEngine()
    // ★★ 12-22 SPATIALISE STEREO (the Mac's output since 12-22 — spatialOn): the same player node, whose buffers go to the renderer
    //    macOS spatialises instead (VibeSpatialPlayerNode at the foot of this file). OFF = exactly the engine path as before.
    let player: AVAudioPlayerNode = VibePowerModule.spatialOn ? VibeSpatialPlayerNode(mixer: engine.mainMixerNode) : AVAudioPlayerNode()
    // ★★ 12-22 macOS flushed the renderer (an output change): drop the count and gather the cushion again, as after a tune —
    //    7087 carried on against the live edge and ran dry three times in 40 s after AirPods → speakers
    (player as? VibeSpatialPlayerNode)?.onSystemFlush = { [weak self] in
      self?.audioQ.async {
        guard let self else { return }
        self.queuedSeconds = 0; self.bumpHealGen(); self.preRoll = 0; self.preRollBufs.removeAll(keepingCapacity: true)
      }
    }
    VibePowerModule.spatialPath = VibePowerModule.decidePath(outCh: Int(engine.outputNode.outputFormat(forBus: 0).channelCount))
    audioQ.async { self.h6?.reset(); self.folder = nil }   // ★ kept across engine starts: its filters are built once
    if VibePowerModule.spatialOn { audioQ.async { if self.jitterTarget < self.kJitterBase { self.jitterTarget = self.kJitterBase } } }
    engine.attach(player)
    guard let fmt = AVAudioFormat(commonFormat: .pcmFormatFloat32,
                                  sampleRate: ENGINE_RATE,
                                  channels: ENGINE_CH,
                                  interleaved: false) else {
      NSLog("[VibePowerModule] AVAudioFormat init failed"); return
    }
    let mc = VibePowerModule.spatialPath == 3 ? fmt512 : nil
    engine.connect(player, to: engine.mainMixerNode, format: mc ?? fmt)
    audioQ.sync { playerIs714 = mc != nil; playerMC = mc; upmixer = nil }
    if let mc { VibeCrumbs.log("audio out: SPATIAL SOUND \(mc.channelCount == 8 ? "5.1.2" : "7.1.4") — output has \(engine.outputNode.outputFormat(forBus: 0).channelCount) ch") }
    // ★ The Mac VOLUME / MUTE (setMacOutputGain) — every new engine starts at it, or a route change
    //   or a self-heal would put a muted Mac back at full volume. Unity everywhere but a Mac.
    engine.mainMixerNode.outputVolume = pageDucked ? 0 : macOutputGain   // ★ a rebuild mid-clip stays quiet
    do {
      // ★ V12 quiet (setQuiet): built, not started — a reconnect in ADS-B / ISM must not take the output back.
      if !quiet { try engine.start(); player.play() }
      NSLog("[VibePowerModule] engine started %.0fHz %dch", ENGINE_RATE, Int(ENGINE_CH))
      notePath("engine started")
    } catch {
      NSLog("[VibePowerModule] engine start error: %@", error.localizedDescription)
      notePath("engine START FAILED \(error.localizedDescription)"); return
    }
    audioEngine = engine
    playerNode  = player
    audioFormat = fmt

    // Route changes (AirPods connect etc.) still need an engine restart, but
    // the format is fixed so a restart can never disagree with the decoder.
    NotificationCenter.default.addObserver(
      forName: .AVAudioEngineConfigurationChange, object: engine, queue: nil
    ) { [weak self] _ in
      guard let self, self.isRunning, !self.quiet else { return }   // ★ quiet: rebuilt when it ends, never started now
      NSLog("[VibePowerModule] config change — restarting")
      DispatchQueue.main.async {
        self.playerNode?.stop(); (self.playerNode as? VibeSpatialPlayerNode)?.halt(); self.audioEngine?.stop()
        self.playerNode = nil;   self.audioEngine = nil; self.audioFormat = nil
        self.startEngine()
      }
    }
  }

  // MARK: - Packet parsing

  private func handlePacket(_ data: Data) {
    let headerLen = 21
    guard data.count > headerLen else { return }
    let bytes = [UInt8](data)
    let sr = Int32(bytes[8]) | Int32(bytes[9]) << 8 | Int32(bytes[10]) << 16 | Int32(bytes[11]) << 24
    let ch = Int32(bytes[12])
    guard sr >= 8000, sr <= 96000, ch == 1 || ch == 2 else { return }

    // SNR meter = radiod channel SNR = basebandPower − noiseDensity (both dBFS),
    // carried per-packet. This is the demodulator's own channel measurement, so
    // it's independent of the spectrum/zoom — same as UberSDR's meter.
    let bb = Float(bitPattern: UInt32(bytes[13]) | UInt32(bytes[14]) << 8 | UInt32(bytes[15]) << 16 | UInt32(bytes[16]) << 24)
    let nd = Float(bitPattern: UInt32(bytes[17]) | UInt32(bytes[18]) << 8 | UInt32(bytes[19]) << 16 | UInt32(bytes[20]) << 24)
    if bb > -900, nd > -900 {
      let now = ProcessInfo.processInfo.systemUptime
      if now - lastSignalEmit > 0.2 {
        lastSignalEmit = now
        vibeMeterUberSignal(Double(bb - nd), Double(bb))   // ★ 12-17 the native meter takes it directly (meter_core.h), same throttle
        sendEvent(withName: "VibeSignal", body: ["snr": Double(bb - nd), "dbfs": Double(bb)])
      }
    }

    let opusLen = data.count - headerLen
    if opusLen < 3 { return }

    if opusDecoder == nil || decoderSampleRate != sr || decoderChannels != ch {
      initDecoder(sr: sr, ch: ch)
    }
    guard let decoder = opusDecoder else { return }

    let maxSamples = Int(FRAME_SIZE) * Int(ch)
    var pcm16 = [Int16](repeating: 0, count: maxSamples)
    let decoded = data.withUnsafeBytes { raw -> Int32 in
      let ptr = raw.baseAddress!.advanced(by: headerLen).assumingMemoryBound(to: UInt8.self)
      return opus_decode(decoder, ptr, Int32(opusLen), &pcm16, FRAME_SIZE, 0)
    }
    guard decoded > 0 else { return }

    let total = Int(decoded) * Int(ch)
    var pcmF  = [Float](repeating: 0, count: total)
    vDSP_vflt16(&pcm16, 1, &pcmF, 1, vDSP_Length(total))
    var scale: Float = 1.0 / 32768.0
    var pcmFScaled = [Float](repeating: 0, count: total)
    vDSP_vsmul(&pcmF, 1, &scale, &pcmFScaled, 1, vDSP_Length(total))

    // Client noise DSP (NB / NR / NR2) on the mono feed at the packet rate —
    // the recorder downstream captures the processed audio, like the skin.
    if ch == 1 && (nbOn || nrModeStr != "off") {
      dspProcessMono(&pcmFScaled, sr: sr)
    }

    // Packet-rate stereo buffer (mono duplicated to both channels) so the
    // converter only ever resamples 2ch→2ch — no channel-map ambiguity.
    let frameCount = Int(decoded)
    guard let inFmt = AVAudioFormat(commonFormat: .pcmFormatFloat32,
                                    sampleRate: Double(sr),
                                    channels: ENGINE_CH,
                                    interleaved: false),
          let inBuf = AVAudioPCMBuffer(pcmFormat: inFmt,
                                       frameCapacity: AVAudioFrameCount(frameCount))
    else { return }
    inBuf.frameLength = AVAudioFrameCount(frameCount)
    let left  = inBuf.floatChannelData![0]
    let right = inBuf.floatChannelData![1]
    if ch == 1 {
      for i in 0..<frameCount { let v = pcmFScaled[i]; left[i] = v; right[i] = v }
    } else {
      for i in 0..<frameCount { left[i] = pcmFScaled[i*2]; right[i] = pcmFScaled[i*2+1] }
    }

    guard let outBuf = convertTo48k(inBuf) else { return }
    deliver(outBuf)
  }

  /** Resample a packet-rate buffer to the fixed engine format. Runs on
   *  audioQ, same thread as the decoder swap — a rate flip rebuilds the
   *  converter and the very next packet is already correct. */
  private func convertTo48k(_ inBuf: AVAudioPCMBuffer) -> AVAudioPCMBuffer? {
    guard let fmt = audioFormat else { return nil }
    // Only skip conversion when BOTH rate and channel count match — a 48 kHz MONO
    // input (OWRX WFM HD audio) has the engine's rate but not its stereo layout;
    // returning it unconverted scheduled a mono buffer on the stereo node → crash.
    if inBuf.format.sampleRate == fmt.sampleRate && inBuf.format.channelCount == fmt.channelCount { return inBuf }
    if converter == nil || converterInFmt != inBuf.format {
      converter      = AVAudioConverter(from: inBuf.format, to: fmt)
      converterInFmt = inBuf.format
      NSLog("[VibePowerModule] converter %.0f→%.0fHz", inBuf.format.sampleRate, fmt.sampleRate)
    }
    guard let conv = converter else { return nil }
    let ratio  = fmt.sampleRate / inBuf.format.sampleRate
    let outCap = AVAudioFrameCount(Double(inBuf.frameLength) * ratio) + 64
    guard let outBuf = AVAudioPCMBuffer(pcmFormat: fmt, frameCapacity: outCap) else { return nil }
    var fed = false
    var err: NSError?
    let status = conv.convert(to: outBuf, error: &err) { _, outStatus in
      if fed { outStatus.pointee = .noDataNow; return nil }
      fed = true
      outStatus.pointee = .haveData
      return inBuf
    }
    if status == .error {
      NSLog("[VibePowerModule] convert error: %@", err?.localizedDescription ?? "?")
      return nil
    }
    return outBuf.frameLength > 0 ? outBuf : nil
  }

  // Last time ensureRendering() forced a session/engine/player recovery — debounce
  // so a burst of buffers can't thrash setActive.
  private var lastRenderKick: TimeInterval = 0

  /** Make sure the player is ACTUALLY rendering before we schedule real audio.
   *  UberSDR opens its WS ~1s AFTER startEngine, so startEngine's play() runs on
   *  an empty player; on iOS 27 a play()-before-any-buffer leaves the node idle
   *  and it never re-engages when buffers finally arrive (UberSDR-only: OWRX/Kiwi
   *  push PCM immediately so they never hit the gap). The system audio session can
   *  also wedge (observed nominal sample rate 0) and survive an app force-quit —
   *  only a full session rebuild (a phone call, or Kiwi warming it first) cured it.
   *  This applies that rebuild proactively the moment we have a buffer to play. */
  private func ensureRendering() {
    guard isRunning, !quiet else { return }
    let engineDown = !(audioEngine?.isRunning ?? false)
    let playerDown = !(playerNode?.isPlaying ?? false)
    guard engineDown || playerDown else { return }
    let now = ProcessInfo.processInfo.systemUptime
    guard now - lastRenderKick > 2 else { return }   // one rebuild per 2s
    lastRenderKick = now
    NSLog("[VibePowerModule] ensureRendering: engineDown=%d playerDown=%d — rebuilding session",
          engineDown, playerDown)
    DispatchQueue.main.async { [weak self] in
      guard let self, self.isRunning else { return }
      let s = AVAudioSession.sharedInstance()
      // Deactivate→reactivate clears a wedged session (sample-rate 0) that a bare
      // setActive(true) won't — this is what the phone-call teardown did.
      try? s.setActive(false, options: .notifyOthersOnDeactivation)
      try? s.setCategory(.playback, mode: .default)
      try? s.setActive(true)
      if !(self.audioEngine?.isRunning ?? false) { try? self.audioEngine?.start() }
      if !(self.playerNode?.isPlaying ?? false) { self.playerNode?.play() }
    }
  }

  private func scheduleOut(_ buf: AVAudioPCMBuffer) {
    guard let player = playerNode, let fmt = audioFormat else { return }
    if upmixSwitching { return }   // ★ 12-22 the player is being reconnected (SPATIAL SOUND) — this buffer would not fit
    ensureRendering()
    // ★ Squelch and binaural used to be applied here; since V12's record buffer they are in deliver(), BEFORE the
    //   recorder, so a recording is what the listener heard. This now only queues the buffer for the speaker.
    // Live-edge bound: if a delivery burst piles up more than ~0.4s of queued
    // audio, drop instead of scheduling — latency stays bounded instead of
    // accumulating forever (runs on audioQ; queuedSeconds audioQ-only).
    let dur = Double(buf.frameLength) / fmt.sampleRate
    // ★★★ 12-22 the spatial output answers from its clock (VibeSpatialPlayerNode.aheadSeconds) — never a stale count
    let queuedNow = (player as? VibeSpatialPlayerNode)?.aheadSeconds() ?? queuedSeconds
    if queuedNow > capNow {
      capDrops &+= 1
      if capDrops % 50 == 1 { VibeCrumbs.log(String(format: "audio DROP #%d %.0f ms (queue %.0f ms > cap)", capDrops, dur * 1000, queuedNow * 1000)) }
      return
    }
    /* ★★★ 12-14 RE-ARM THE CUSHION WHEN THE PLAYER RUNS DRY. Stuart's crackles on the M5 Pro (645, the Air's RX888
     *  full span), measured in an OBS capture: six ~20 ms SILENT HOLES in 4½ minutes — one packet each, not drops.
     *  The pre-roll below was armed only at start and after a tune's flush; once a delivery hiccup spent it, playback
     *  sat hard against the live edge for good and every later hiccup (a screen stall) was a hole. Now an arrival
     *  that finds nothing queued gathers the 220 ms again: one short pause instead of a run of pops. */
    if preRoll >= jitterTarget && queuedNow <= 0.001 {
      underruns &+= 1
      jitterCleanFor = 0
      if jitterTarget < kJitterMax { jitterTarget = min(kJitterMax, jitterTarget + kJitterStep) }
      VibeCrumbs.log("audio UNDERRUN #\(underruns) — re-arming, jitter target \(Int(jitterTarget * 1000)) ms")
      preRoll = 0
      preRollBufs.removeAll(keepingCapacity: true)
    }
    /* ★★★ A PRE-ROLL, BECAUSE THERE WAS A CEILING ON LATENCY AND NO FLOOR. Buffers were scheduled
     *     the instant they arrived, so playback sat hard against the live edge with nothing
     *     queued — and the FIRST source gap became an underrun.
     *  ★★★ AND THE SOURCE GAPS ARE REAL, EXPECTED, AND NOT OURS. An RTL gain change costs about
     *      40 ms of broken audio at the HARDWARE (measured here, and SDR++ dips on every change
     *      too), so the AGC produces one every time it moves. Stuart, with his hands off the
     *      controls entirely: "the audio is stuttering on agc action it seems. So must be the
     *      buffer." It is.
     *  ★★★ THIS IS WHY THE BROWSER DOES NOT STUTTER ON THE SAME STREAM. WebAudio buffers far more
     *      deeply and rides straight through a 40 ms hole; we had no cushion at all to ride on.
     *      The stream is identical — the difference was entirely on this side.
     *  ★★ 220 ms COSTS 220 ms OF LATENCY, DELIBERATELY. That is the trade a jitter buffer IS, and
     *     it is well under the 0.4 s ceiling above, so the live-edge bound still does its job.
     *     Once playback starts this depth persists: playback runs a fixed distance behind arrival,
     *     so the cushion is there for every later gap, not just the first.
     *  ★ Held on audioQ like everything else here, and released in arrival order. */
    if preRoll < jitterTarget {
      preRoll += dur
      preRollBufs.append(buf)
      guard preRoll >= jitterTarget else { return }
      let held = preRollBufs
      preRollBufs.removeAll(keepingCapacity: true)
      let gen = currentHealGen()
      for b in held {
        let d = Double(b.frameLength) / fmt.sampleRate
        let frames = Int64(b.frameLength)
        queuedSeconds += d
        player.scheduleBuffer(toPlayer(b)) { [weak self] in
          guard let self else { return }
          self.audioQ.async {
            self.queuedSeconds = max(0, self.queuedSeconds - d)
            self.noteCleanPlay(d)
            self.notePlayed(frames, gen: gen)
          }
        }
      }
      return
    }
    queuedSeconds += dur
    let gen = currentHealGen()
    let frames = Int64(buf.frameLength)
    player.scheduleBuffer(toPlayer(buf)) { [weak self] in
      guard let self else { return }
      self.audioQ.async {
        self.queuedSeconds = max(0, self.queuedSeconds - dur)
        self.noteCleanPlay(dur)
        self.notePlayed(frames, gen: gen)
      }
    }
  }

  // MARK: - Opus lifecycle

  private func initDecoder(sr: Int32, ch: Int32) {
    destroyDecoder()
    var err: Int32 = 0
    opusDecoder = opus_decoder_create(sr, ch, &err)
    NSLog("[VibePowerModule] decoder create sr=%d ch=%d err=%d", sr, ch, err)
    decoderSampleRate = sr
    decoderChannels   = ch
  }

  private func destroyDecoder() {
    if let d = opusDecoder { opus_decoder_destroy(d) }
    opusDecoder = nil; decoderSampleRate = 0; decoderChannels = 0
  }

  // MARK: - Lock screen / media controls

  private func updateNowPlaying() {
    refreshArtwork()  // keep the inset glyph/countdown in step with the state
    let mhz = String(format: "%.3f MHz", Double(currentFreq) / 1_000_000)
    // FM-DX pushes its own title from JS; never fall back to the stale UberSDR
    // freq/mode (currentFreq/currentMode belong to the last UberSDR session).
    let fallbackTitle  = fmdxAudio ? "FM-DX" : "\(mhz) \(currentMode.uppercased())"
    let fallbackArtist = instanceName.isEmpty ? currentBase : instanceName
    let title: String
    let artist: String
    if reconnectFailed {
      title  = "Failed to reconnect"
      artist = "Open VibeSDR to reconnect"
    } else if dataSaverDisconnected {
      title  = "Disconnected"
      artist = "VibeSDR — press ▶ to reconnect"
    } else {
      title  = npTitleOverride ?? fallbackTitle
      artist = npArtistOverride ?? fallbackArtist
    }
    // RTL-TCP/local "resume" pause = muted in place (engine kept alive) — that's a
    // paused state for the lock screen even though we're not disconnected.
    let paused = dataSaverDisconnected || reconnectFailed || quiet
              || (externalAudio && externalPauseMode == "resume" && isMuted)
              || (fmdxAudio && isMuted)
    var info: [String: Any] = [
      MPMediaItemPropertyTitle:             title,
      MPMediaItemPropertyArtist:            artist,
      MPMediaItemPropertyAlbumTitle:        "VibeSDR",
      MPNowPlayingInfoPropertyPlaybackRate: paused ? 0.0 : 1.0,
      MPNowPlayingInfoPropertyIsLiveStream: true,
    ]
    if let art = npArtwork { info[MPMediaItemPropertyArtwork] = art }
    let center = MPNowPlayingInfoCenter.default()
    center.nowPlayingInfo = info
    // The lock-screen / Control-Center play-pause button and route arbitration
    // (which device owns the AirPods) follow playbackState, NOT the playbackRate
    // in the info dict. Without this the button springs back to ▶ on pause and
    // iOS keeps grabbing shared AirPods from the Mac because it thinks we're
    // still playing.
    center.playbackState = paused ? .paused : .playing
  }

  /** VTS-aware now-playing strings from JS (empty string clears). */
  @objc func setNowPlaying(_ title: String, artist: String) {
    npTitleOverride  = title.isEmpty ? nil : title
    npArtistOverride = artist.isEmpty ? nil : artist
    DispatchQueue.main.async { self.updateNowPlaying() }
  }

  /** Album art: VibeSDR icon with the server-type logo inset bottom-right
   *  (multi-server prep — type picks the overlay, "ubersdr" for now). */
  // ── ICON & ART colour (Stuart, 2026-10-04: the icon and art were green only, and green drew criticism) ──
  // The art base is drawn in the user's pick — artwork_<colour> in Images.xcassets, made from the same master by
  // assets/brand/colour_icons.py. "green" (or anything unknown) is the shipped artwork_base.
  private var artColour = "green"
  @objc func setArtColour(_ colour: String) {
    guard colour != artColour else { return }
    artColour = colour
    DispatchQueue.main.async { self.lastArtworkKey = ""; self.updateNowPlaying() }
  }

  /// ★ Can THIS device change its icon? The system's own answer. Where it is false the settings row offers the
  /// art alone (AGENTS.md: never a control that does nothing). ▶ UNVERIFIED on a Mac running the iPad app — the
  /// first test build is how we find out whether the Dock icon follows (Stuart, 2026-10-04).
  @objc func appIconSupported(_ resolve: @escaping RCTPromiseResolveBlock, rejecter reject: @escaping RCTPromiseRejectBlock) {
    DispatchQueue.main.async { resolve(UIApplication.shared.supportsAlternateIcons) }
  }

  /// The icon: "green" = the primary (shipped) icon, otherwise AppIcon-<Colour>. iOS shows its own confirmation
  /// alert after every change; apps cannot suppress it. Resolves the name now in use, rejects with the reason.
  @objc func setAppIcon(_ colour: String, resolver resolve: @escaping RCTPromiseResolveBlock,
                        rejecter reject: @escaping RCTPromiseRejectBlock) {
    DispatchQueue.main.async {
      guard UIApplication.shared.supportsAlternateIcons else { reject("unsupported", "This device cannot change its icon", nil); return }
      let name: String? = colour == "green" ? nil : "AppIcon-\(colour.prefix(1).uppercased())\(colour.dropFirst())"
      guard UIApplication.shared.alternateIconName != name else { resolve(colour); return }
      UIApplication.shared.setAlternateIconName(name) { err in
        if let err = err { reject("failed", err.localizedDescription, err) } else { resolve(colour) }
      }
    }
  }

  @objc func setArtwork(_ serverType: String) {
    guard serverType != npArtworkType else { return }
    npArtworkType = serverType
    DispatchQueue.main.async { self.updateNowPlaying() }  // refreshes art + pushes
  }

  /// FM-DX: the resolved station logo URL (radio-browser favicon). Downloaded and
  /// inlaid on the album art. Empty clears it (→ monogram-only art).
  @objc func setStationLogo(_ url: String) {
    let u = url.trimmingCharacters(in: .whitespaces)
    if u == stationLogoUrl { return }
    stationLogoUrl = u
    if u.isEmpty {
      stationLogoImg = nil; lastArtworkKey = ""
      DispatchQueue.main.async { self.updateNowPlaying() }
      return
    }
    guard let link = URL(string: u) else { return }
    URLSession.shared.dataTask(with: link) { [weak self] data, _, _ in
      guard let self, let data, let img = UIImage(data: data), self.stationLogoUrl == u else { return }
      self.stationLogoImg = img
      self.lastArtworkKey = ""   // force a re-composite with the logo
      DispatchQueue.main.async { self.updateNowPlaying() }
    }.resume()
  }

  // Composite the album art with a state-aware bottom-right inset: the server
  // logo while playing, a muted-speaker glyph + minutes-to-disconnect while
  // muted, a disconnected glyph once the data saver has dropped the stream.
  private var lastArtworkKey = ""
  /// Draw an image centred in `rect`, PRESERVING ITS ASPECT RATIO.
  ///
  /// ★ Drawing straight into a square `rect` stretched every non-square mark. The FM-DX
  /// logo is 163x84 (~1.94:1), so its ring was squashed into an ellipse — and that same
  /// stretch was most of the blur too, since it scaled 84px up to 162px vertically. OWRX
  /// (601x512) was subtly squashed for the same reason. Fitting fixes the shape AND leaves
  /// the scale near 1:1, so it costs nothing and there is no reason to draw any other way.
  private func drawAspectFit(_ img: UIImage, in rect: CGRect) {
    guard img.size.width > 0, img.size.height > 0 else { return }
    let s = min(rect.width / img.size.width, rect.height / img.size.height)
    let w = img.size.width * s, h = img.size.height * s
    img.draw(in: CGRect(x: rect.midX - w / 2, y: rect.midY - h / 2, width: w, height: h))
  }

  private func refreshArtwork() {
    guard let base = (artColour == "green" ? nil : UIImage(named: "artwork_\(artColour)")) ?? UIImage(named: "artwork_base")
    else { return }
    let key = "\(artColour)|" + (reconnectFailed ? "fail"
            : dataSaverDisconnected ? "disc"
            : "play-\(npArtworkType)-\(stationLogoImg != nil ? stationLogoUrl : "")-\(skipAllowed ? "" : "shared")")
    guard key != lastArtworkKey else { return }
    lastArtworkKey = key

    let size  = base.size
    let inset = size.width * 0.30
    let pad   = size.width * 0.045
    let rect  = CGRect(x: size.width - inset - pad, y: size.height - inset - pad,
                       width: inset, height: inset)
    let red    = UIColor(red: 0.92, green: 0.32, blue: 0.28, alpha: 1)
    let amber  = UIColor(red: 1.0, green: 0.74, blue: 0.20, alpha: 1)
    let img = UIGraphicsImageRenderer(size: size).image { _ in
      base.draw(in: CGRect(origin: .zero, size: size))
      if reconnectFailed {
        // disconnected glyph + a little exclamation badge bottom-right
        drawSymbol("wifi.slash", in: rect, tint: red)
        let b = CGRect(x: rect.maxX - rect.width * 0.5, y: rect.maxY - rect.height * 0.5,
                       width: rect.width * 0.5, height: rect.height * 0.5)
        drawSymbol("exclamationmark.circle.fill", in: b, tint: amber)
      } else if dataSaverDisconnected {
        drawSymbol("wifi.slash", in: rect, tint: red)
      } else if npArtworkType == "rtltcp", let icon = UIImage(named: "logo_rtltcp") {
        // RTL-TCP icon is black line art → amber-tint it (matches the Android card
        // + the RTL-TCP menu icon) so it reads on the dark album base.
        icon.withTintColor(amber, renderingMode: .alwaysOriginal).draw(in: rect)
      } else if npArtworkType == "fmdx", let icon = UIImage(named: "logo_fmdx") {
        // FM-DX brand mark (green, already coloured) centred on the album base.
        drawAspectFit(icon, in: rect.insetBy(dx: rect.width * 0.05, dy: rect.height * 0.05))
      } else if npArtworkType == "vibeserver", artColour != "green",
                let overlay = UIImage(named: "logo_vibeserver_\(artColour)") {
        // ★ OUR mark follows the ICON & ART colour (Stuart, 2026-10-04); every other server type keeps its own.
        drawAspectFit(overlay, in: rect)
      } else if let overlay = UIImage(named: "logo_\(npArtworkType)") {
        drawAspectFit(overlay, in: rect)
      }
      // The resolved station logo, inlaid bottom-LEFT opposite the server-type mark bottom-right.
      // ★ EVERY server type, not FM-DX alone: the SDR screen now sends the RDS logo on FM and the
      //   DAB service's logo (2026-09-14), and the card showed neither because this branch was
      //   FM-DX only (Stuart, 2026-09-15: "the station logo inlaid into the opposite side").
      if let logo = stationLogoImg {
        let lrect = CGRect(x: pad, y: size.height - inset - pad, width: inset, height: inset)
        let tile = UIBezierPath(roundedRect: lrect, cornerRadius: inset * 0.14)
        UIColor(white: 1.0, alpha: 0.92).setFill(); tile.fill()
        let ip = inset * 0.12
        let box = lrect.insetBy(dx: ip, dy: ip)
        let s = min(box.width / logo.size.width, box.height / logo.size.height)
        let w = logo.size.width * s, h = logo.size.height * s
        logo.draw(in: CGRect(x: box.midX - w / 2, y: box.midY - h / 2, width: w, height: h))
      }

      // FM-DX: SHARED RECEIVER — stamped across the top of the lock-screen artwork.
      //
      // The lock screen is exactly where a listener reaches for the skip button that
      // isn't there, so it is exactly where the reason belongs. One physical tuner,
      // shared by every listener — a skip would change the station for people you cannot
      // see, so it is disabled out of courtesy rather than out of incapacity.
      //
      // A STAMP, not a paragraph: this artwork is displayed at roughly a third of the
      // size it is rendered at, so it has to survive being small. Top-centre keeps it
      // clear of the station logo (bottom-left) and the FM-DX mark (bottom-right).
      //
      // The wording is deliberately the same phrase used by the warning shown when you
      // JOIN an FM-DX server and by the About page — "one tuner, many listeners" — so the
      // three read as one policy rather than as three separate apologies.
      // ★★ And a SHARED DIAL with others listening, whose skip is off for the same reason
      //    (setMediaSkipEnabled) — one policy, one stamp, wherever the skip button is missing.
      if npArtworkType == "fmdx" || !skipAllowed {
        let head = "SHARED RECEIVER"
        let body = "One tuner, many listeners.\nSkip is disabled out of courtesy."

        let para = NSMutableParagraphStyle()
        para.alignment = .center
        para.lineSpacing = size.height * 0.008

        let headAttrs: [NSAttributedString.Key: Any] = [
          .font: UIFont.systemFont(ofSize: size.width * 0.052, weight: .heavy),
          .foregroundColor: amber,
          .kern: size.width * 0.006,
          .paragraphStyle: para,
        ]
        let bodyAttrs: [NSAttributedString.Key: Any] = [
          .font: UIFont.systemFont(ofSize: size.width * 0.038, weight: .medium),
          .foregroundColor: UIColor(white: 1.0, alpha: 0.70),
          .paragraphStyle: para,
        ]

        let w = size.width - pad * 2
        let headH = (head as NSString).boundingRect(
          with: CGSize(width: w, height: .greatestFiniteMagnitude),
          options: .usesLineFragmentOrigin, attributes: headAttrs, context: nil).height
        let bodyH = (body as NSString).boundingRect(
          with: CGSize(width: w, height: .greatestFiniteMagnitude),
          options: .usesLineFragmentOrigin, attributes: bodyAttrs, context: nil).height

        let gap = size.height * 0.012
        var y = pad * 1.2
        (head as NSString).draw(in: CGRect(x: pad, y: y, width: w, height: headH),
                                withAttributes: headAttrs)
        y += headH + gap
        (body as NSString).draw(in: CGRect(x: pad, y: y, width: w, height: bodyH),
                                withAttributes: bodyAttrs)
      }
    }
    npArtwork = MPMediaItemArtwork(boundsSize: img.size) { _ in img }
  }

  private func drawSymbol(_ name: String, in rect: CGRect, tint: UIColor) {
    let cfg = UIImage.SymbolConfiguration(pointSize: rect.height, weight: .semibold)
    guard let sym = UIImage(systemName: name, withConfiguration: cfg)?
            .withTintColor(tint, renderingMode: .alwaysOriginal) else { return }
    // aspect-fit the symbol inside rect
    let s = min(rect.width / sym.size.width, rect.height / sym.size.height)
    let w = sym.size.width * s, h = sym.size.height * s
    sym.draw(in: CGRect(x: rect.midX - w / 2, y: rect.midY - h / 2, width: w, height: h))
  }

  private func setupRemoteCommands() {
    let cc = MPRemoteCommandCenter.shared()

    // Play = unmute
    cc.playCommand.isEnabled = true
    cc.playCommand.removeTarget(nil)
    cc.playCommand.addTarget { [weak self] _ in
      self?.setMuted(false)
      return .success
    }

    // Pause = mute
    cc.pauseCommand.isEnabled = true
    cc.pauseCommand.removeTarget(nil)
    cc.pauseCommand.addTarget { [weak self] _ in
      self?.setMuted(true)
      return .success
    }

    // Skip forward = tune up by step. DISABLED for FM-DX: it's a single shared
    // tuner, so a lock-screen / headphone skip would retune for EVERY listener.
    cc.nextTrackCommand.isEnabled = !fmdxAudio && skipAllowed
    cc.nextTrackCommand.removeTarget(nil)
    cc.nextTrackCommand.addTarget { [weak self] _ in
      guard let self else { return .commandFailed }
      if self.fmdxAudio || !self.skipAllowed { return .commandFailed }
      // External (OWRX/Kiwi): tuning lives in JS — delegate the skip so we don't
      // tune the native UberSDR WS (which resurrects a UberSDR session). JS
      // handles step vs bookmark from its own media-skip setting.
      if self.externalAudio || self.skipMode == "bookmark" {
        self.sendEvent(withName: "VibeSkip", body: ["direction": "next"])
        return .success
      }
      let newFreq = self.snapStep(1)
      self.currentFreq = newFreq
      self.sendWsJson(["type": "tune", "frequency": newFreq])
      // Stale VTS strings (old station name) — fall back until JS catches up
      self.npTitleOverride = nil; self.npArtistOverride = nil
      self.updateNowPlaying()
      self.sendEvent(withName: "VibeTuned", body: ["frequency": newFreq, "mode": self.currentMode])
      return .success
    }

    // Skip back = tune down by step. DISABLED for FM-DX (shared tuner — see above).
    cc.previousTrackCommand.isEnabled = !fmdxAudio && skipAllowed
    cc.previousTrackCommand.removeTarget(nil)
    cc.previousTrackCommand.addTarget { [weak self] _ in
      guard let self else { return .commandFailed }
      if self.fmdxAudio || !self.skipAllowed { return .commandFailed }
      if self.externalAudio || self.skipMode == "bookmark" {
        self.sendEvent(withName: "VibeSkip", body: ["direction": "prev"])
        return .success
      }
      let newFreq = self.snapStep(-1)
      self.currentFreq = newFreq
      self.sendWsJson(["type": "tune", "frequency": newFreq])
      self.npTitleOverride = nil; self.npArtistOverride = nil
      self.updateNowPlaying()
      self.sendEvent(withName: "VibeTuned", body: ["frequency": newFreq, "mode": self.currentMode])
      return .success
    }
  }

  /// Snap a media-control skip to the step grid, matching the VFO drum: an
  /// off-grid frequency lands on the next/previous multiple of the step; an
  /// on-grid one moves exactly one step. direction +1 = up, -1 = down.
  private func snapStep(_ direction: Int) -> Int {
    let s = currentStep
    guard s > 0 else { return max(100_000, currentFreq) }
    let snapped = direction > 0 ? (currentFreq / s + 1) * s
                                : ((currentFreq + s - 1) / s - 1) * s
    return max(100_000, snapped)
  }

  // MARK: - mDNS / Bonjour discovery of networked RTL-TCP servers
  //
  // Browses for `_rtl_tcp._tcp` services on the local network via NWBrowser (the
  // Apple-blessed, App-Store-clean path — no subnet scanning). Each discovered
  // service is resolved to host:port with a short-lived NWConnection, and the
  // friendly name is taken from the service's `name` TXT record when present.
  // Results are pushed to JS as VibeMdnsFound / VibeMdnsLost. Lives here (rather
  // than a separate module) so it compiles in the app target with no pbxproj
  // change — JS reaches it via NativeModules.VibePowerModule.
  private static let rtlTcpServiceType = "_rtl_tcp._tcp"
  // VibeServer advertises its own type so a discovered server is known to speak
  // the compressed protocol (and whether it needs a PIN) before connecting.
  private static let vibeServiceType = "_vibesdr._tcp"

  // ★★★ A BROWSE THAT DIES MUST BE RESTARTED, AND A RESOLVE THAT HANGS MUST GIVE UP (Stuart, 2026-10-20: "sometimes it
  //     wont find a server until I close and open again"). Neither browser had a state handler: an NWBrowser that FAILED
  //     — iOS tears down a suspended app's DNS-SD connection, and mDNSResponder can restart under us — just stopped
  //     reporting, and the list looked healthy and empty until the app was killed. And the resolve (a TCP connection to
  //     the service, to learn its address) waited for ever in .waiting when the name would not resolve — 11.0.4's
  //     responder on the Portable dropped Apple's packed questions — so that server never appeared, and never got a
  //     second try because the browser had already reported it as added. Now:
  //       • a failed browser is restarted 1 s later (only while discovery is still wanted);
  //       • a resolve gets 8 s, and a resolve that fails or times out is tried again twice (3 s, then 10 s later);
  //       • a .changed result (its TXT, e.g. the PIN flag) resolves again;
  //       • all state lives on mdnsQueue — the JS thread only queues work onto it.
  //     JS also restarts the whole browse on return from the background and from SEARCH AGAIN (src/services/mdnsBrowse.ts).
  private var mdnsWanted = false
  private var mdnsGeneration = 0

  @objc(startDiscovery)
  func startDiscovery() {
    mdnsQueue.async { [weak self] in
      guard let self = self else { return }
      self.stopDiscoveryOnQueue()
      self.mdnsWanted = true
      self.mdnsGeneration += 1
      for type in [VibePowerModule.rtlTcpServiceType, VibePowerModule.vibeServiceType] {
        self.startBrowser(type: type, generation: self.mdnsGeneration)
      }
    }
  }

  @objc(stopDiscovery)
  func stopDiscovery() {
    mdnsQueue.async { [weak self] in self?.stopDiscoveryOnQueue() }
  }

  private func stopDiscoveryOnQueue() {
    mdnsWanted = false
    mdnsGeneration += 1
    for b in mdnsBrowsers { b.cancel() }
    mdnsBrowsers.removeAll()
    for conn in mdnsResolvers { conn.cancel() }
    mdnsResolvers.removeAll()
  }

  private func startBrowser(type: String, generation: Int) {
    let params = NWParameters()
    params.includePeerToPeer = true
    let browser = NWBrowser(for: .bonjourWithTXTRecord(type: type, domain: nil), using: params)
    browser.stateUpdateHandler = { [weak self, weak browser] state in
      guard let self = self, case .failed(let err) = state else { return }
      NSLog("[VibeMdns] browser for %@ failed (%@) — restarting", type, "\(err)")
      if let browser = browser {
        browser.cancel()
        self.mdnsBrowsers.removeAll { $0 === browser }
      }
      self.mdnsQueue.asyncAfter(deadline: .now() + 1) { [weak self] in
        guard let self = self, self.mdnsWanted, self.mdnsGeneration == generation else { return }
        self.startBrowser(type: type, generation: generation)
      }
    }
    browser.browseResultsChangedHandler = { [weak self] _, changes in
      guard let self = self else { return }
      for change in changes {
        switch change {
        case .added(let result):
          self.resolveMdns(result, attempt: 0, generation: generation)
        case .changed(_, let result, _):
          self.resolveMdns(result, attempt: 0, generation: generation)
        case .removed(let result):
          if case let .service(name, _, _, _) = result.endpoint {
            self.sendEvent(withName: "VibeMdnsLost", body: ["name": name])
          }
        default:
          break
        }
      }
    }
    browser.start(queue: mdnsQueue)
    mdnsBrowsers.append(browser)
  }

  private func resolveMdns(_ result: NWBrowser.Result, attempt: Int, generation: Int) {
    guard mdnsWanted, mdnsGeneration == generation else { return }
    guard case let .service(serviceName, serviceType, _, _) = result.endpoint else { return }
    let proto = serviceType.contains("vibesdr") ? "vibeserver" : "rtltcp"
    // Friendly name + pin flag from the TXT record.
    var friendly = serviceName
    var pin = false
    if case let .bonjour(txt) = result.metadata {
      if let n = txt["name"], !n.isEmpty { friendly = n }
      if txt["pin"] == "1" { pin = true }
    }
    let conn = NWConnection(to: result.endpoint, using: .tcp)
    mdnsResolvers.append(conn)
    var settled = false
    // ★ One way out, whichever comes first: an address, a failure, or the 8 s timeout. A failure is retried.
    let finish: (Bool) -> Void = { [weak self, weak conn] ok in
      guard let self = self, !settled else { return }
      settled = true
      if let conn = conn { self.dropResolver(conn) }
      if !ok && attempt < 2 {
        self.mdnsQueue.asyncAfter(deadline: .now() + (attempt == 0 ? 3 : 10)) { [weak self] in
          self?.resolveMdns(result, attempt: attempt + 1, generation: generation)
        }
      }
    }
    conn.stateUpdateHandler = { [weak self, weak conn] state in
      guard let self = self, let conn = conn else { return }
      switch state {
      case .ready:
        if let path = conn.currentPath,
           case let .hostPort(host, port) = path.remoteEndpoint {
          var h = "\(host)"
          if let pct = h.firstIndex(of: "%") { h = String(h[..<pct]) }  // strip IPv6 zone id
          h = h.replacingOccurrences(of: "[", with: "").replacingOccurrences(of: "]", with: "")
          if self.mdnsWanted && self.mdnsGeneration == generation {
            self.sendEvent(withName: "VibeMdnsFound",
                           body: ["name": friendly, "host": h, "port": Int(port.rawValue),
                                  "proto": proto, "pin": pin])
          }
          finish(true)
        } else {
          finish(false)
        }
      case .failed, .cancelled:
        finish(false)
      default:
        break        // .waiting: the timeout below decides
      }
    }
    conn.start(queue: mdnsQueue)
    mdnsQueue.asyncAfter(deadline: .now() + 8) { finish(false) }
  }

  private func dropResolver(_ conn: NWConnection) {
    conn.cancel()
    mdnsResolvers.removeAll { $0 === conn }
  }
}

/// Holds the car browse payload pushed from JS (bookmarks + band plan) so a
/// future CarPlay scene (CPListTemplate) can render it. Inert today: VibeSDR
/// ships as a dev-signed sideload, and CarPlay browsing needs Apple's
/// `com.apple.developer.carplay-audio` entitlement + App Store/TestFlight
/// distribution. When that lands, add a CPTemplateApplicationSceneDelegate that
/// reads `payloadJSON` and calls `onTune` (wire it to emit "VibeCarTune" the
/// same way Android Auto's onPlayFromMediaId does). Band-aware auto mode/step
/// already works in the car today via the AVAudioSession car-audio route — it
/// does NOT depend on this.
final class VibeCarPlayData {
  static let shared = VibeCarPlayData()
  private init() {}
  var payloadJSON: String = "{}"
  /// Set by the CarPlay scene once it exists: (frequency, mode, isBand).
  var onTune: ((Double, String?, Bool) -> Void)?
}

// MARK: - Siri voice control (App Intents)

/// UserDefaults-backed glue between the Siri intents (which can run before/around
/// the React layer) and JS. All resolution (frequency parse, bookmark/band match,
/// step/mode synonyms) happens in JS (reusing searchStations); the intent only
/// passes the spoken text + a kind. Live commands post a notification that
/// VibePowerModule forwards to JS; cold-launch commands are stashed for JS to read
/// after it connects to the default instance.
enum VibeVoice {
  static let note = Notification.Name("VibeVoiceCommand")
  private static let d = UserDefaults.standard
  private static let kPending = "vibeVoicePending"     // JSON {kind, query} for cold launch
  private static let kDefault = "vibeDefaultInstance"
  private static let kConnected = "vibeVoiceConnected"
  private static let kBookmarks = "vibeVoiceBookmarks"  // JSON [{name,frequency,mode}] for Siri disambiguation

  static func setDefaultInstance(_ name: String) { d.set(name, forKey: kDefault) }
  static func setConnected(_ c: Bool) { d.set(c, forKey: kConnected) }
  /// Cache the bookmark list (from the car-browse payload) so the Tune intent can
  /// match a spoken name against it natively and, on multiple hits, drive a Siri
  /// spoken pick-list. Persisted to UserDefaults so it survives a cold launch.
  static func setBrowse(_ json: String) {
    guard let data = json.data(using: .utf8),
          let obj = try? JSONSerialization.jsonObject(with: data) as? [String: Any],
          let bms = obj["bookmarks"] as? [[String: Any]] else { return }
    if let out = try? JSONSerialization.data(withJSONObject: bms) {
      d.set(out, forKey: kBookmarks)
    }
  }
  static var hasDefault: Bool { !(d.string(forKey: kDefault) ?? "").isEmpty }
  static var isConnected: Bool { d.bool(forKey: kConnected) }

  /// Fuzzy-match a spoken station name against the cached bookmarks: every word of
  /// the query must appear in the bookmark name (case-insensitive). Frequencies
  /// ("7150") won't match a name, so they fall through to the JS resolver.
  static func allBookmarks() -> [VibeBookmarkEntity] {
    guard let data = d.data(forKey: kBookmarks),
          let arr = try? JSONSerialization.jsonObject(with: data) as? [[String: Any]] else { return [] }
    return arr.compactMap { b in
      guard let name = b["name"] as? String,
            let freq = (b["frequency"] as? NSNumber)?.intValue else { return nil }
      return VibeBookmarkEntity(id: "\(name)|\(freq)", name: name, freq: freq, mode: b["mode"] as? String)
    }
  }

  static func bookmark(id: String) -> VibeBookmarkEntity? { allBookmarks().first { $0.id == id } }

  /// Parse an explicit frequency hint ("11mhz", "909 khz", "at 11 mhz") → Hz. Only
  /// fires when a unit is present, so "Radio 5" is never read as a frequency.
  private static func freqHint(_ s: String) -> Int? {
    guard let re = try? NSRegularExpression(pattern: #"(\d+(?:\.\d+)?)\s*(mhz|khz|hz)\b"#),
          let m = re.firstMatch(in: s, range: NSRange(s.startIndex..., in: s)),
          let nr = Range(m.range(at: 1), in: s), let n = Double(s[nr]) else { return nil }
    let unit = Range(m.range(at: 2), in: s).map { String(s[$0]) } ?? ""
    switch unit {
    case "mhz": return Int(n * 1_000_000)
    case "khz": return Int(n * 1000)
    default:    return Int(n)
    }
  }

  /// Fuzzy-match a spoken station name against the cached bookmarks: every name
  /// word of the query must appear in the bookmark name (case-insensitive). An
  /// explicit frequency hint ("China Radio at 11MHz") narrows the matches to ±1
  /// MHz of that frequency. Returns the matches and whether a hint was present.
  /// Frequencies alone ("7150") won't match a name → fall through to JS.
  static func matchBookmarks(_ query: String) -> (matches: [VibeBookmarkEntity], hinted: Bool) {
    let lower = query.lowercased()
    let hint = freqHint(lower)
    let stop: Set<String> = ["at", "around", "near", "on", "about", "of", "the", "to", "mhz", "khz", "hz"]
    let words = lower.split(whereSeparator: { !$0.isLetter && !$0.isNumber }).map(String.init)
      .filter { w in
        if stop.contains(w) { return false }
        // When a frequency hint is present, drop bare numbers (they're the hint,
        // not part of the name); otherwise keep them ("Radio 5").
        if hint != nil && w.allSatisfy({ $0.isNumber }) { return false }
        return true
      }
    guard !words.isEmpty else { return ([], hint != nil) }
    var out = allBookmarks().filter { e in
      let ln = e.name.lowercased()
      return words.allSatisfy { ln.contains($0) }
    }
    if let h = hint { out = out.filter { abs($0.freq - h) <= 1_000_000 } }
    return (out, hint != nil)
  }

  // Candidate list persisted across the "which frequency?" re-prompt so the spoken
  // answer always has the right options to match (the intent's `target` may not
  // survive the re-run).
  private static let kCandidates = "vibeVoiceCandidates"
  static func setCandidates(_ list: [VibeBookmarkEntity]) {
    let arr = list.map { ["id": $0.id, "name": $0.name, "frequency": $0.freq, "mode": ($0.mode ?? "") as Any] }
    if let data = try? JSONSerialization.data(withJSONObject: arr) { d.set(data, forKey: kCandidates) }
  }
  static func takeCandidates() -> [VibeBookmarkEntity] {
    guard let data = d.data(forKey: kCandidates),
          let arr = try? JSONSerialization.jsonObject(with: data) as? [[String: Any]] else { return [] }
    return arr.compactMap { b in
      guard let id = b["id"] as? String, let name = b["name"] as? String,
            let f = (b["frequency"] as? NSNumber)?.intValue else { return nil }
      let mode = (b["mode"] as? String).flatMap { $0.isEmpty ? nil : $0 }
      return VibeBookmarkEntity(id: id, name: name, freq: f, mode: mode)
    }
  }

  /// Parse a spoken frequency answer → Hz. Mirrors the JS bare-number rule (< 30 =
  /// MHz, else kHz) so "909"→909 kHz, "11.650"→11.650 MHz, "11650"→11650 kHz.
  /// Spaces inside a number ("11 650") are collapsed first.
  static func spokenToHz(_ s: String) -> Int? {
    var lower = s.lowercased()
    // Collapse "11 650" / "11,650" thousands grouping into "11650".
    if let re = try? NSRegularExpression(pattern: #"(\d)[\s,](?=\d{3}\b)"#) {
      lower = re.stringByReplacingMatches(in: lower, range: NSRange(lower.startIndex..., in: lower), withTemplate: "$1")
    }
    guard let re = try? NSRegularExpression(pattern: #"(\d+(?:[.,]\d+)?)\s*(mhz|khz|hz)?"#),
          let m = re.firstMatch(in: lower, range: NSRange(lower.startIndex..., in: lower)),
          let nr = Range(m.range(at: 1), in: lower),
          let n = Double(lower[nr].replacingOccurrences(of: ",", with: ".")) else { return nil }
    let unit = Range(m.range(at: 2), in: lower).map { String(lower[$0]) } ?? ""
    switch unit {
    case "mhz": return Int(n * 1_000_000)
    case "khz": return Int(n * 1000)
    case "hz":  return Int(n)
    default:    return Int(n < 30 ? n * 1_000_000 : n * 1000)
    }
  }

  /// Match the user's spoken frequency to the nearest candidate in the list — we
  /// own this matching because Siri's AppEntity voice disambiguation mis-picks.
  static func pickBySpokenFreq(_ ans: String, among: [VibeBookmarkEntity]) -> VibeBookmarkEntity? {
    guard let hz = spokenToHz(ans) else { return nil }
    return among.min(by: { abs($0.freq - hz) < abs($1.freq - hz) })
  }

  /// Spoken text + kind ("tune" | "mode" | "step"). All resolution (frequency
  /// parse, bookmark/band match, mode/step synonyms) is in JS — the intent just
  /// passes the text. Live commands emit now; cold launch stashes for JS.
  static func handle(query: String, kind: String) -> String {
    let q = query.trimmingCharacters(in: .whitespaces)
    if isConnected {
      NotificationCenter.default.post(name: note, object: nil,
        userInfo: ["event": "VibeVoiceQuery", "body": ["query": q, "kind": kind]])
      switch kind {
      case "step": return "Setting step to \(q)"
      case "mode": return "Switching to \(q)"
      default:     return "Tuning to \(q)"
      }
    }
    // Not running/connected: stash so it applies when VibeSDR is next opened (we
    // no longer foreground the app, to keep tuning unlock-free while listening).
    if hasDefault {
      if let data = try? JSONSerialization.data(withJSONObject: ["kind": kind, "query": q]),
         let s = String(data: data, encoding: .utf8) { d.set(s, forKey: kPending) }
      return "Open VibeSDR to \(kind == "tune" ? "tune to \(q)" : "apply that")."
    }
    return "Open VibeSDR and connect to a server first to use voice control."
  }

  /// Dispatch a specific picked bookmark as an explicit Hz+mode tune (reuses the
  /// JS frequency path) but speaks the friendly station name back.
  static func handleBookmark(_ b: VibeBookmarkEntity) -> String {
    // Space before "hz" is required: JS parses "\(freq) hz" but a glued "\(freq)hz"
    // fails its \bhz\b boundary and misroutes to the band search.
    let q = "\(b.freq) hz" + (b.mode.map { " \($0)" } ?? "")
    if isConnected {
      NotificationCenter.default.post(name: note, object: nil,
        userInfo: ["event": "VibeVoiceQuery", "body": ["query": q, "kind": "tune"]])
      return "Tuning to \(b.name)"
    }
    if hasDefault {
      if let data = try? JSONSerialization.data(withJSONObject: ["kind": "tune", "query": q]),
         let s = String(data: data, encoding: .utf8) { d.set(s, forKey: kPending) }
      return "Open VibeSDR to tune to \(b.name)."
    }
    return "Open VibeSDR and connect to a server first to use voice control."
  }

  static func takePending() -> String? {
    guard let s = d.string(forKey: kPending) else { return nil }
    d.removeObject(forKey: kPending)
    return s
  }
}

/// A bookmark surfaced to Siri for native spoken disambiguation when a name hits
/// several entries (e.g. "Radio 5"). The title is frequency-forward ("909 kHz")
/// so Siri reliably matches the spoken number; the picked entity tunes exactly.
@available(iOS 16.0, *)
struct VibeBookmarkEntity: AppEntity, Identifiable {
  let id: String
  let name: String
  let freq: Int
  let mode: String?

  var freqLabel: String {
    let mhz = Double(freq) / 1_000_000.0
    return mhz >= 1 ? String(format: "%.3f MHz", mhz)
                    : String(format: "%.0f kHz", Double(freq) / 1000.0)
  }

  static var typeDisplayRepresentation: TypeDisplayRepresentation = "Frequency"
  static var defaultQuery = VibeBookmarkQuery()
  var displayRepresentation: DisplayRepresentation {
    DisplayRepresentation(title: "\(freqLabel)", subtitle: "\(name)")
  }
}

@available(iOS 16.0, *)
struct VibeBookmarkQuery: EntityQuery {
  func entities(for identifiers: [String]) async throws -> [VibeBookmarkEntity] {
    identifiers.compactMap { VibeVoice.bookmark(id: $0) }
  }
  func suggestedEntities() async throws -> [VibeBookmarkEntity] { [] }
}

@available(iOS 16.0, *)
struct TuneIntent: AppIntent {
  static var title: LocalizedStringResource = "Tune VibeSDR"
  // false = run in the background without foregrounding the app, so Siri can tune
  // from the lock screen / headphones / CarPlay WITHOUT an unlock (the app is
  // already alive playing audio and receives the command via NotificationCenter).
  static var openAppWhenRun = false
  @Parameter(title: "Station or frequency",
             requestValueDialog: "What frequency or station?") var target: String
  // Set only via native disambiguation when the spoken name matched several
  // bookmarks. Optional so Siri doesn't auto-prompt for it on every invocation.
  @Parameter(title: "Frequency") var pick: VibeBookmarkEntity?

  func perform() async throws -> some IntentResult & ProvidesDialog {
    // If the user already picked from a spoken list, tune that exact bookmark.
    if let chosen = pick {
      let full = VibeVoice.bookmark(id: chosen.id) ?? chosen
      return .result(dialog: IntentDialog(stringLiteral: VibeVoice.handleBookmark(full)))
    }
    // A spoken station name can hit multiple bookmarks (e.g. "Radio 5"). A
    // frequency hint ("China Radio at 11MHz") narrows the list to that vicinity.
    // A frequency or band (no name match) falls through to the JS resolver.
    let (matches, _) = VibeVoice.matchBookmarks(target)
    if matches.count > 1 {
      // Apple-native spoken pick-list — Siri reads the frequencies and the user
      // picks by voice; it manages the multi-turn session cleanly.
      let name = matches.first?.name ?? target
      let chosen = try await $pick.requestDisambiguation(
        among: matches,
        dialog: IntentDialog(stringLiteral: "\(name) has \(matches.count). Which frequency?"))
      let full = VibeVoice.bookmark(id: chosen.id) ?? chosen
      return .result(dialog: IntentDialog(stringLiteral: VibeVoice.handleBookmark(full)))
    }
    if matches.count == 1 {
      return .result(dialog: IntentDialog(stringLiteral: VibeVoice.handleBookmark(matches[0])))
    }
    return .result(dialog: IntentDialog(stringLiteral: VibeVoice.handle(query: target, kind: "tune")))
  }
}

@available(iOS 16.0, *)
struct StepIntent: AppIntent {
  static var title: LocalizedStringResource = "Set VibeSDR step rate"
  // false = run in the background without foregrounding the app, so Siri can tune
  // from the lock screen / headphones / CarPlay WITHOUT an unlock (the app is
  // already alive playing audio and receives the command via NotificationCenter).
  static var openAppWhenRun = false
  @Parameter(title: "Step rate", requestValueDialog: "What step rate?") var rate: String
  func perform() async throws -> some IntentResult & ProvidesDialog {
    .result(dialog: IntentDialog(stringLiteral: VibeVoice.handle(query: rate, kind: "step")))
  }
}

@available(iOS 16.0, *)
struct ModeIntent: AppIntent {
  static var title: LocalizedStringResource = "Set VibeSDR mode"
  // false = run in the background without foregrounding the app, so Siri can tune
  // from the lock screen / headphones / CarPlay WITHOUT an unlock (the app is
  // already alive playing audio and receives the command via NotificationCenter).
  static var openAppWhenRun = false
  @Parameter(title: "Mode", requestValueDialog: "Which mode?") var mode: String
  func perform() async throws -> some IntentResult & ProvidesDialog {
    .result(dialog: IntentDialog(stringLiteral: VibeVoice.handle(query: mode, kind: "mode")))
  }
}

@available(iOS 16.0, *)
struct VibeShortcuts: AppShortcutsProvider {
  static var appShortcuts: [AppShortcut] {
    // Two-step (Siri prompts for the value) — same pattern as the working Mode
    // shortcut. App name MUST be in the phrase (Apple rule).
    AppShortcut(intent: TuneIntent(), phrases: [
      "Tune \(.applicationName)",
      "Tune with \(.applicationName)",
      "\(.applicationName) tune",
    ], shortTitle: "Tune", systemImageName: "dot.radiowaves.left.and.right")
    AppShortcut(intent: ModeIntent(), phrases: [
      "Change \(.applicationName) mode",
      "Set \(.applicationName) mode",
    ], shortTitle: "Mode", systemImageName: "waveform")
    AppShortcut(intent: StepIntent(), phrases: [
      "Set \(.applicationName) step rate",
      "Change \(.applicationName) step rate",
    ], shortTitle: "Step", systemImageName: "arrow.left.and.right")
  }
}

// MARK: - Auto notch (NLMS adaptive line enhancer)
//
// Swift port of the shared C++ vibe::AutoNotch (android/.../decoders/auto_notch).
// Same spec/constants so local-shim and network notch sound identical: outputs
// the prediction error so stationary tones (carriers/heterodynes) are removed
// while broadband speech passes. Tap span (~3.5 ms) kept below the voice pitch
// period so it can't subtract voiced speech; very slow adaptation so loud voice
// neither builds a notch nor pulls the lock off the tone.
final class AutoNotch {
  private let D = 8, L = 160
  private let mu: Float = 0.003, leak: Float = 0.9999, eps: Float = 1e-6
  private var buf: [Float]
  private var w:   [Float]
  private var p = 0
  init() { buf = [Float](repeating: 0, count: 2 * (8 + 160)); w = [Float](repeating: 0, count: 160) }
  func reset() {
    for i in 0..<buf.count { buf[i] = 0 }
    for i in 0..<w.count { w[i] = 0 }
    p = 0
  }
  func process(_ x: UnsafeMutablePointer<Float>, _ count: Int) {
    let M = D + L
    buf.withUnsafeMutableBufferPointer { b in
      w.withUnsafeMutableBufferPointer { wp in
        for n in 0..<count {
          p = (p == 0) ? M - 1 : p - 1
          let inp = x[n]
          b[p] = inp; b[p + M] = inp
          let base = p + D
          var fir: Float = 0, pwr: Float = 0
          for i in 0..<L { let s = b[base + i]; fir += wp[i] * s; pwr += s * s }
          let err = inp - fir
          x[n] = err
          let g = mu * err / (eps + pwr)
          for i in 0..<L { wp[i] = leak * wp[i] + g * b[base + i] }
        }
      }
    }
  }
}

// MARK: - Native crash diagnostics
//
// ★★★ WHY THIS EXISTS. A TestFlight crash from an iPhone 11 on iOS 16.5.1 (VibeSDR
// 9.0.1 build 8, 68 minutes into a session) was an UNCAUGHT OBJ-C EXCEPTION — and the
// report contained NO `Last Exception Backtrace`, so the throw site was simply absent.
// Symbolicating it would have added nothing; the information was never recorded.
// Apple's pipeline is also opt-in, so most users' crashes never reach us at all: nine
// crashes were counted in ASC and not one produced a readable log.
//
// This records the exception ourselves, the moment it is raised, while the stack is
// still alive.
//
// ★★ LOCAL ONLY, DELIBERATELY. Nothing is transmitted: it is written to UserDefaults
// and read back by JS for the diagnostics screen, where the user can SEE it and choose
// to share it through the system share sheet. That is what keeps it out of the App
// Privacy declaration — data that never leaves the device to us is not "collected" —
// and keeps the privacy policy's "everything stays on your device" true.
//
// ★ NEVER put a PIN, an admin password or a precise location in here.
enum VibeCrashLog {
  private static let key = "vibe.lastNativeCrash"

  /// Installed once at launch. Chains to any existing handler so we do not swallow
  /// another module's reporting.
  /// ★ Held statically, NOT captured: NSSetUncaughtExceptionHandler takes a C function
  ///   pointer, and "a C function pointer cannot be formed from a closure that captures
  ///   context" — so the chained handler has to be reachable without a capture.
  private static var previousHandler: (@convention(c) (NSException) -> Void)?

  static func install() {
    previousHandler = NSGetUncaughtExceptionHandler()
    NSSetUncaughtExceptionHandler { ex in
      let frames = ex.callStackSymbols.prefix(24).joined(separator: "\n")
      let entry: [String: Any] = [
        "ts": Date().timeIntervalSince1970 * 1000,
        "name": ex.name.rawValue,
        "reason": ex.reason ?? "",
        "stack": frames,
        "os": UIDevice.current.systemVersion,
        "model": VibeCrashLog.hardwareModel(),
      ]
      // Synchronous write — the process is about to die.
      UserDefaults.standard.set(entry, forKey: "vibe.lastNativeCrash")
      UserDefaults.standard.synchronize()
      VibeCrashLog.previousHandler?(ex)
    }
  }

  /// e.g. "iPhone12,1" — the identifier crash reports use, not the marketing name.
  static func hardwareModel() -> String {
    var sysinfo = utsname(); uname(&sysinfo)
    return withUnsafePointer(to: &sysinfo.machine) {
      $0.withMemoryRebound(to: CChar.self, capacity: 1) { String(validatingUTF8: $0) ?? "?" }
    }
  }

  /// ★★ A SECOND ROUTE TO THE SAME RECORD, for when the app is not in a state to be driven.
  /// The Diagnostics screen already shows this — `getNativeCrash()` → diagnostics.ts, under
  /// "last native exception" — and that remains the route for a user. This adds the unified log,
  /// because the crash REPORT does not carry the reason (a rethrow off the throwing queue loses
  /// the Application Specific Information), and reading it from a TestFlight build we cannot
  /// attach a debugger to otherwise means talking someone through a menu on a crashing app.
  /// `log show --predicate 'process == "VibeSDR"'` gets it off the machine directly.
  /// ★ Deliberately NOT cleared here: the Diagnostics screen must still be able to show it.
  /// This only makes the record easier to reach, and adds nothing to what is stored.
  /// ★ Local only, unchanged: os_log stays on the device like the UserDefaults entry it prints.
  static func announce() {
    guard let c = take() else { return }
    NSLog("VIBE LAST NATIVE CRASH — %@: %@\nos %@ model %@\n%@",
          (c["name"]   as? String) ?? "?",
          (c["reason"] as? String) ?? "?",
          (c["os"]     as? String) ?? "?",
          (c["model"]  as? String) ?? "?",
          (c["stack"]  as? String) ?? "")
  }

  static func take() -> [String: Any]? {
    let v = UserDefaults.standard.dictionary(forKey: key)
    return v
  }

  static func clear() { UserDefaults.standard.removeObject(forKey: key) }
}

// MARK: - Boot breadcrumbs

/* ★★★ NSLog IS NOT READABLE OFF THIS DEVICE. THE Documents FOLDER IS.
 *
 *  Every piece of instrumentation added on 2026-09-01 to chase the Buddy-driven black screen was
 *  invisible: three separate log captures contained not one of our NSLog lines (Apple's own
 *  subsystems come through fine, Expo's come through as `<private>`), and the unified-log archive
 *  is only a ~20–45 second live buffer whatever --age-limit you ask for, so a LAUNCH is exactly
 *  the thing you cannot catch. Six theories about the black screen were built on no measurement
 *  at all, and one of them was drawn from the ABSENCE of a line that could never have appeared.
 *
 *  `UIFileSharingEnabled` is already true in our Info.plist, so Documents is listable and copyable
 *  off a TestFlight build with no dev signing at all:
 *
 *    xcrun devicectl device info files --device <UUID> \
 *      --domain-type appDataContainer --domain-identifier com.vibesdr.app --username mobile
 *
 *  So breadcrumbs go in a FILE. No buffer, no redaction, no timing race, and readable minutes or
 *  hours after the reproduce instead of within seconds of it.
 *
 * ★★ EVERY LINE CARRIES THE APPLICATION STATE, because that is the whole question: the theory on
 *    trial is that a watch-woken launch builds the root view in a BACKGROUND scene and never draws.
 *    A crumb that does not say which state it was written in cannot answer it.
 * ★ Appends, with a bounded size — a log that grows without limit on a user's phone is a bug of
 *    its own, and a log that is truncated at the START loses the launch, which is the part we came
 *    for. So it trims the OLDEST half when it gets big.
 * ★ Serialised on its own queue: crumbs come from the main thread, the watch queue and JS. */
@objc class VibeCrumbs: NSObject {

  private static let q = DispatchQueue(label: "com.vibesdr.crumbs")
  private static let maxBytes = 256 * 1024

  static var fileURL: URL? {
    FileManager.default.urls(for: .documentDirectory, in: .userDomainMask).first?
      .appendingPathComponent("boot-crumbs.log")
  }

  /* ★★★ THE STATE, EVEN WHEN WE ARE NOT ON THE MAIN THREAD TO ASK FOR IT.
   *
   *  UIApplication.applicationState is main-thread-only, so this returned "?" for every crumb
   *  written from anywhere else — which in practice meant EVERY JS crumb, because JS has its own
   *  thread. The first real capture came back with the whole React startup marked "?", losing
   *  exactly the column the black-screen question turns on: was the app still headless while it
   *  rendered?
   * ★★ So the last main-thread reading is CACHED and reused, marked with "~" to say it is
   *    inherited rather than freshly sampled. An inherited letter is a genuine fact about the most
   *    recent lifecycle event; a "?" is nothing at all. It is never silently presented as a live
   *    reading — the tilde is the whole point.
   * ★ The scene callbacks all log from the main thread, so the cache is refreshed at every
   *   transition that matters and a JS crumb is only ever inheriting from moments ago. */
  private static let stateLock = NSLock()
  private static var lastState = "?"

  private static func stateLetter() -> String {
    guard Thread.isMainThread else {
      stateLock.lock(); defer { stateLock.unlock() }
      return lastState == "?" ? "?" : lastState + "~"
    }
    let s: String
    switch UIApplication.shared.applicationState {
    case .active:     s = "A"     // foreground, receiving events
    case .inactive:   s = "I"     // foreground, not receiving (mid-transition)
    case .background: s = "B"     // ★ the one that matters — a headless, watch-woken launch
    @unknown default: s = "?"
    }
    stateLock.lock(); lastState = s; stateLock.unlock()
    return s
  }

  private static let stamp: DateFormatter = {
    let f = DateFormatter()
    f.dateFormat = "HH:mm:ss.SSS"
    return f
  }()

  @objc static func log(_ line: String) {
    let s = stateLetter()
    let t = stamp.string(from: Date())
    // Also NSLog it: useless on Stuart's device, but free, and it is what a simulator run reads.
    NSLog("[crumb] %@ %@", s, line)
    q.async {
      guard let url = fileURL else { return }
      let text = "\(t) [\(s)] \(line)\n"
      guard let data = text.data(using: .utf8) else { return }
      if let h = try? FileHandle(forWritingTo: url) {
        defer { try? h.close() }
        _ = try? h.seekToEnd()
        try? h.write(contentsOf: data)
      } else {
        try? data.write(to: url)
      }
      trimIfHuge(url)
    }
  }

  /// ★ Trims the OLDEST half, never the newest — the launch we are chasing is at the top of a
  ///   session but a session boundary is the thing worth keeping, so half a file is the compromise.
  private static func trimIfHuge(_ url: URL) {
    guard let attrs = try? FileManager.default.attributesOfItem(atPath: url.path),
          let size = attrs[.size] as? UInt64, size > maxBytes else { return }
    guard let data = try? Data(contentsOf: url) else { return }
    let keep = data.suffix(maxBytes / 2)
    // Start at a line boundary so the first surviving crumb is not half a line.
    let start = keep.firstIndex(of: UInt8(ascii: "\n")).map { keep.index(after: $0) } ?? keep.startIndex
    try? Data(keep[start...]).write(to: url)
  }

  /// A visible separator, so a reproduce can be told apart from the run before it. This is the
  /// FIRST thing written on a launch and it records how we were launched.
  @objc static func session(_ why: String) {
    log("──────── LAUNCH (\(why)) build \(Bundle.main.infoDictionary?["CFBundleVersion"] as? String ?? "?") ────────")
  }
}


/// ★★★ V12 PER-VFO RECORDING (Stuart, 2026-11-07: "when the A/B VFO's are active there needs to be a 2nd record line in the
/// audio menu for the B VFO, both can be triggered independently and both have their own clocks and the signal is recorded
/// as it should be before we push it to one ear so Stereo for an FM signal and mono for others").
/// ONE VFO's own audio, as the server sends it to a listener recording it — FORMAT 5: [0] channels · [1] 5 · [2..5] 48000 ·
/// [6] the VFO (0 A, 1 B) · [7] 3 Opus / 0 int16 PCM · payload (local_sdr_shim.cpp watchSendRec). Never played — the
/// listener hears the server's mix exactly as before. Its own Opus decoder (the main stream's carries that stream's state),
/// its own record buffer (RecordBufferRing) and its own AAC file, all on its own serial queue: the socket's queue only
/// hands the bytes over, and the audio thread never sees this at all (Network > Audio > Spectrum > Decoders).
/// ★ The file keeps the VFO's channels as they are when it starts — mono stays mono, stereo stays stereo; a change midway
///   is folded or doubled to fit (an m4a cannot change its channel count).
final class VibeVfoTrack {
  /// 0 = VFO A, 1 = VFO B, 2 = ★★ V12 EXPORT FOR ANALYSIS: the server's clean minute (format 5 tag 2 — vibe_clean_feed.h)
  static let tracks = [VibeVfoTrack(0), VibeVfoTrack(1), VibeVfoTrack(2)]
  private var label: String { vfo == 0 ? "A" : (vfo == 1 ? "B" : "CLEAN") }
  let vfo: Int
  private let q: DispatchQueue
  private var dec: OpaquePointer?
  private var decCh: Int32 = 0
  private let ring = RecordBufferRing(rate: 48_000)
  private var file: AVAudioFile?
  private var path = ""
  private var lastCh = 1
  private var pcm = [Int16](repeating: 0, count: 5760 * 2)
  private init(_ v: Int) { vfo = v; q = DispatchQueue(label: "com.vibesdr.vforec\(v)", qos: .userInitiated) }

  func feed(_ b: [UInt8]) {
    q.async { [self] in
      guard file != nil || ring.isOn else { return }
      let ch = b[0] == 2 ? 2 : 1, inner = b[7]
      var frames = 0
      if inner == 0 {
        frames = (b.count - 8) / (2 * ch)
        if frames <= 0 { return }
        if pcm.count < frames * ch { pcm = [Int16](repeating: 0, count: frames * ch) }
        for i in 0..<(frames * ch) { pcm[i] = Int16(bitPattern: UInt16(b[8 + i * 2]) | (UInt16(b[9 + i * 2]) << 8)) }
      } else if inner == 3 {
        if dec == nil || decCh != Int32(ch) {
          if let d = dec { opus_decoder_destroy(d) }
          var err: Int32 = 0
          dec = opus_decoder_create(48_000, Int32(ch), &err)
          decCh = Int32(ch)
          if err != 0 { dec = nil; return }
        }
        guard let d = dec else { return }
        let got: Int32 = b.withUnsafeBufferPointer { p in
          pcm.withUnsafeMutableBufferPointer { o in
            opus_decode(d, p.baseAddress! + 8, Int32(b.count - 8), o.baseAddress!, 5760, 0)
          }
        }
        if got <= 0 { opus_decoder_destroy(d); dec = nil; return }   // ★ rebuilt on the next packet (the main path's rule)
        frames = Int(got)
      } else { return }
      lastCh = ch
      var l = [Float](repeating: 0, count: frames), r = [Float](repeating: 0, count: frames)
      for i in 0..<frames {
        if ch == 2 { l[i] = Float(pcm[i * 2]) / 32768; r[i] = Float(pcm[i * 2 + 1]) / 32768 }
        else { l[i] = Float(pcm[i]) / 32768; r[i] = l[i] }
      }
      if ring.isOn { l.withUnsafeBufferPointer { lp in r.withUnsafeBufferPointer { rp in
        ring.append(left: lp.baseAddress!, right: ch == 2 ? rp.baseAddress! : nil, frames: frames) } } }
      if file != nil { write(l, r, frames) }
    }
  }

  /// q only: into the file, at ITS channel count.
  private func write(_ l: [Float], _ r: [Float], _ n: Int) {
    guard let f = file, n > 0,
          let buf = AVAudioPCMBuffer(pcmFormat: f.processingFormat, frameCapacity: AVAudioFrameCount(n)),
          let out = buf.floatChannelData else { return }
    buf.frameLength = AVAudioFrameCount(n)
    // ★★ 12-12 the recorder's HEADROOM (RecordHeadroom, RecordBufferRing.swift) — the main recorder's rule
    if f.processingFormat.channelCount >= 2 {
      for i in 0..<n { out[0][i] = RecordHeadroom.apply(l[i]); out[1][i] = RecordHeadroom.apply(r[i]) }
    } else {
      for i in 0..<n { out[0][i] = RecordHeadroom.apply(0.5 * (l[i] + r[i])) }
    }
    do { try f.write(from: buf) } catch {
      NSLog("[VibeVfoTrack] VFO %@ write error: %@", label, error.localizedDescription)
      file = nil
    }
  }

  func start(freqHz: Int, mode: String, resolve: @escaping RCTPromiseResolveBlock, reject: @escaping RCTPromiseRejectBlock) {
    q.async { [self] in
      if file != nil { resolve(["path": path, "bufferedSeconds": 0]); return }
      let prefix = ring.isOn ? ring.snapshot() : []
      let prefixSec = ring.isOn ? ring.seconds : 0
      // ★★ V12 the clean minute starts before its first frame: a stereo mode (WFM, AM stereo) opens a stereo file
      let stereoMode = vfo == 2 && ["WFM", "AMST"].contains(mode.uppercased())
      let ch = prefix.contains(where: { $0.channels == 2 }) || lastCh == 2 || stereoMode ? 2 : 1
      let df = DateFormatter(); df.dateFormat = "yyyy-MM-dd'T'HH-mm-ss"
      let mhz = String(format: "%.4fMHz", Double(freqHz) / 1e6)
      let name = vfo == 2 ? "VibeSDR_\(df.string(from: Date()))_\(mhz)_\(mode.uppercased())_clean.m4a"
                          : "VibeSDR_\(df.string(from: Date()))_\(mhz)_\(mode.uppercased())_VFO-\(label).m4a"
      let url = FileManager.default.urls(for: .documentDirectory, in: .userDomainMask)[0].appendingPathComponent(name)
      do {
        let f = try AVAudioFile(forWriting: url, settings: [
          AVFormatIDKey: kAudioFormatMPEG4AAC, AVSampleRateKey: 48_000, AVNumberOfChannelsKey: ch,
          AVEncoderBitRateKey: ch == 2 ? 128_000 : 64_000,
        ], commonFormat: .pcmFormatFloat32, interleaved: false)
        file = f; path = url.path
        NSLog("[VibeVfoTrack] VFO %@ recording → %@ (%d ch, %.1f s from the record buffer)", label, name, ch, prefixSec)
        resolve(["path": url.path, "bufferedSeconds": prefixSec])
        for c in prefix {
          var l = [Float](repeating: 0, count: c.frames), r = [Float](repeating: 0, count: c.frames)
          c.samples.withUnsafeBufferPointer { sp in
            for i in 0..<c.frames {
              if c.channels == 2 { l[i] = Float(sp[i * 2]) / 32768; r[i] = Float(sp[i * 2 + 1]) / 32768 }
              else { l[i] = Float(sp[i]) / 32768; r[i] = l[i] }
            }
          }
          write(l, r, c.frames)
        }
      } catch { reject("rec_open", error.localizedDescription, error) }
    }
  }

  func stop(_ resolve: @escaping RCTPromiseResolveBlock) {
    q.async { [self] in
      let p = path
      file = nil      // closing the AVAudioFile finalises the .m4a
      path = ""
      ring.clear()    // ★ the next recording never repeats this one (the main recorder's rule)
      NSLog("[VibeVfoTrack] VFO %@ recording stopped: %@", label, p)
      resolve(p.isEmpty ? nil : p)
    }
  }
  func setBuffer(_ seconds: Double) {
    let s = max(0, min(120, seconds))
    q.async { [self] in if ring.capacitySeconds != s { ring.setCapacity(seconds: s) } }
  }
  func clearBuffer() { q.async { [self] in ring.clear() } }
}

/// ★★★ b101 the format-6 frame's NR values (android/app/src/main/cpp/vibe_nr_side.h; Kotlin VibeClientNr.Parsed).
/** ★★ b101 AGC NEW's shelf at the server's gain — a port of vibedsp::HissShelf (hiss_ease.h): RBJ high shelf, S = 1,
 *  transposed direct form II, coefficients per frame, untouched and cleared at 0 dB. ONE RULE, FOUR READERS (C++, the web
 *  page's clientNr.ts and Worker, VibeClientNr.kt, this): change all or none. audioQ only. */
struct ClientHissShelf {
  private var b0 = 1.0, b1 = 0.0, b2 = 0.0, a1 = 0.0, a2 = 0.0
  private var db: Float = 0, hz: Float = 0, rate = 0.0
  private var z = [Double](repeating: 0, count: 4)
  mutating func reset() { for i in 0..<4 { z[i] = 0 }; db = 0 }
  mutating func design(_ fs: Double, _ cornerHz: Float, _ gainDb: Float) {
    if gainDb == db && cornerHz == hz && fs == rate { return }
    let A = pow(10.0, Double(gainDb) / 40)
    let w0 = 2 * Double.pi * min(Double(cornerHz), 0.45 * fs) / fs
    let cw = cos(w0), sw = sin(w0)
    let sA = 2 * A.squareRoot() * (sw / 2 * 2.0.squareRoot())
    let a0 = (A + 1) - (A - 1) * cw + sA
    b0 = A * ((A + 1) + (A - 1) * cw + sA) / a0; b1 = -2 * A * ((A - 1) + (A + 1) * cw) / a0
    b2 = A * ((A + 1) + (A - 1) * cw - sA) / a0; a1 = 2 * ((A - 1) - (A + 1) * cw) / a0; a2 = ((A + 1) - (A - 1) * cw - sA) / a0
    db = gainDb; hz = cornerHz; rate = fs
  }
  mutating func run(_ p: inout [Float], _ n: Int, _ o: Int) {
    var z1 = z[o], z2 = z[o + 1]
    for i in 0..<n { let x = Double(p[i]), y = b0 * x + z1; z1 = b1 * x - a1 * y + z2; z2 = b2 * x - a2 * y; p[i] = Float(y) }
    z[o] = z1.isFinite ? z1 : 0; z[o + 1] = z2.isFinite ? z2 : 0
  }
}

struct ClientNrSide {
  static let format = 6
  static let broadcast = 1, mono = 2, serverNr = 4, serverNotch = 8, serverHiss = 16
  // ★★★ b103 (a TEF — vibe_nr_side.h): two ears NR'd LINKED here · full quieting, Adaptive aside · plain audio, EN here too
  static let stereoOk = 32, autoAside = 64, clientFx = 128
  static let staleMs = 1000.0
  let gainDb: Float, carrierDb: Float, snrDb: Float
  let flags: Int, inner: Int, payloadOffset: Int
  /** ★★ v2 (b101): the AGC New shelf — dB (≤ 0; 0 = none) and its corner, Hz. 0 / 0 from a v1 server. */
  var hissDb: Float = 0, hissHz: Float = 0
  static func parse(_ b: [UInt8]) -> ClientNrSide? {
    guard b.count >= 8, Int(b[1]) == format else { return nil }
    let len = Int(b[7])
    guard len >= 8, b.count >= 8 + len else { return nil }
    func i16(_ o: Int) -> Int { Int(Int16(bitPattern: UInt16(b[8 + o]) | (UInt16(b[9 + o]) << 8))) }
    let g = i16(0), c = i16(2), r = i16(4)
    var s = ClientNrSide(gainDb: Float(g) / 100, carrierDb: c == -32768 ? .nan : Float(c) / 100,
                         snrDb: r == -32768 ? .nan : Float(r) / 100, flags: Int(b[14]), inner: Int(b[6]), payloadOffset: 8 + len)
    if len >= 12 { s.hissDb = min(0, Float(i16(8)) / 100); s.hissHz = Float(UInt16(b[18]) | (UInt16(b[19]) << 8)) }
    return s
  }
}


/* ★★ 12-22 THE SPATIAL OUTPUT, SECOND ATTEMPT — the Mac's only output since 12-22 (VibePowerModule.spatialOn; was an opt-in switch).
 *  WHY: macOS offers AirPods "Spatialise Stereo" to AVSampleBufferAudioRenderer (allowedAudioSpatializationFormats), not to
 *  an AVAudioEngine. HOW: an AVAudioPlayerNode SUBCLASS — the module's every call (scheduleBuffer / play / pause / stop /
 *  isPlaying) is unchanged; the node itself stays in the engine but is given nothing, so it plays silence, and its buffers
 *  go to the renderer's timeline instead.
 *  ★★★ THE 09-15 FAULT (MP2 DAB "pure crackle", reverted 161ca1ac): the first cut RE-ANCHORED a buffer whenever it was
 *  due less than 20 ms ahead of the clock — on DAB's paced, bursty arrival that jumped the timeline forward again and
 *  again (a hole each time) though nothing had run dry. Now the timeline is CONTIGUOUS: each buffer starts where the last
 *  ended, and it re-anchors only on a true UNDERRUN (the clock has passed the end of everything queued) — the module's
 *  own pre-roll then gathers its cushion again, as on the engine path. Re-anchors are counted into the crumbs. */
final class VibeSpatialPlayerNode: AVAudioPlayerNode {
  private var renderer = AVSampleBufferAudioRenderer()
  private var sync = AVSampleBufferRenderSynchronizer()
  private weak var mixer: AVAudioMixerNode?
  /* ★★★ 12-22 TOP PRIORITY (Stuart, 15:22: "cut in and out repeatedly" while a build loaded the Mac — "I wonder if the
   *  thread priority … hasnt been set to realtime"). The completions below keep the module's `queuedSeconds`; on a
   *  default-QoS queue they fired LATE under load, the module saw a queue over its live-edge cap that was not there and
   *  DROPPED good buffers, again and again. The engine path's completions come off the realtime render thread. Now:
   *  userInteractive like audioQ, and — the real fix — every enqueue first settles what the CLOCK says has played. */
  private let q = DispatchQueue(label: "vibe.spatial.timeline", qos: .userInteractive)
  private var pendingEnd: [Int: CMTime] = [:]
  /* ★★★ 12-22 SETTLED EVERY 10 ms, LIKE A RENDER THREAD (Stuart: "a little crackle" on the second server under load). The
   *  module checks its live-edge cap BEFORE it hands a buffer over, so settling only inside scheduleBuffer was one buffer
   *  too late: a burst still met a stale count and one 20 ms buffer was dropped — a click. The engine path's completions
   *  come continuously off the realtime thread; this timer does the same, on q (userInteractive), with no leeway. */
  private var settleTimer: DispatchSourceTimer?
  /* ★★★ 12-22 DIAGNOSTICS (Stuart: still stuttering mid-song, recording clean, nothing in the log). Every 10 ms tick:
   *  the renderer's clock against the wall — a STALL (output stopped inside macOS/Bluetooth) or a JUMP; how close the queue
   *  came to dry; enqueues the renderer said it was not ready for; output configuration changes. Summaries to crumbs. */
  private var lastWall = 0.0, lastClock = 0.0
  private var minAhead = 9.9, stalls = 0, jumps = 0, notReady = 0, nearDry = 0, statWall = 0.0
  private func diagTick() {   // on q
    let wall = CACurrentMediaTime(), clock = CMTimeGetSeconds(sync.currentTime())
    if lastWall > 0, sync.rate > 0 {
      let dw = wall - lastWall, dc = clock - lastClock
      if dc < dw - 0.008 { stalls += 1; if stalls <= 20 || stalls % 50 == 0 { VibeCrumbs.log(String(format: "spatial DIAG clock STALL #%d: clock +%.1f ms in %.1f ms wall, ahead %.0f ms", stalls, dc * 1000, dw * 1000, aheadNow() * 1000)) } }
      else if dc > dw + 0.008 { jumps += 1; if jumps <= 20 || jumps % 50 == 0 { VibeCrumbs.log(String(format: "spatial DIAG clock JUMP #%d: clock +%.1f ms in %.1f ms wall", jumps, dc * 1000, dw * 1000)) } }
    }
    lastWall = wall; lastClock = clock
    if nextPts.isValid {
      let a = aheadNow(); minAhead = min(minAhead, a)
      if a < 0.025 { nearDry += 1; if nearDry <= 20 || nearDry % 100 == 0 { VibeCrumbs.log(String(format: "spatial DIAG NEAR DRY #%d: %.0f ms left", nearDry, a * 1000)) } }
    }
    if wall - statWall > 30 {
      if statWall > 0 { VibeCrumbs.log(String(format: "spatial DIAG 30 s: min ahead %.0f ms, stalls %d, jumps %d, notReady %d, nearDry %d, status %d", minAhead * 1000, stalls, jumps, notReady, nearDry, renderer.status.rawValue)) }
      statWall = wall; minAhead = 9.9
    }
  }
  private func aheadNow() -> Double { nextPts.isValid ? max(0, CMTimeGetSeconds(CMTimeSubtract(nextPts, sync.currentTime()))) : 0 }
  private var cfgObs: NSObjectProtocol?
  private var lastVol: Float = -1
  private func settleDue() {   // on q
    diagTick()
    guard !pendingEnd.isEmpty else { return }
    let now = sync.currentTime()
    var f: [() -> Void] = []
    for (k, end) in pendingEnd where CMTimeCompare(end, now) <= 0 {
      if let d = pending.removeValue(forKey: k) { f.append(d) }
      pendingEnd.removeValue(forKey: k)
    }
    f.forEach { $0() }
  }
  private var flushObs: NSObjectProtocol?
  /** ★★ 12-22 called when macOS flushed the renderer itself (an output change: AirPods out → speakers) */
  var onSystemFlush: (() -> Void)?
  private var autoFlushes = 0
  deinit { settleTimer?.cancel(); if let o = flushObs { NotificationCenter.default.removeObserver(o) }; if let o = cfgObs { NotificationCenter.default.removeObserver(o) } }
  /** ★★★ 12-22 HOW MUCH IS LEFT TO PLAY, BY THE CLOCK (s; 0 = dry). The owner's live-edge cap and its "ran dry → gather
   *  the cushion again" test read THIS, not their completion-kept count: 7075's log had the output run dry (RE-ANCHOR)
   *  while the module's count still said a few ms were queued — no re-arm, a 30 ms restart, and a stutter on every hiccup
   *  after a station change. One truth, the renderer's own timeline. */
  func aheadSeconds() -> Double {
    q.sync { nextPts.isValid ? max(0, CMTimeGetSeconds(CMTimeSubtract(nextPts, sync.currentTime()))) : 0 }
  }
  private var fmtDesc: CMAudioFormatDescription?
  private var descRate = 0.0, descCh = 0
  private var nextPts = CMTime.invalid
  private var pending: [Int: () -> Void] = [:]
  private var pendingId = 0
  private var reanchors = 0, first = true
  private var lastLoggedSix = false

  init(mixer: AVAudioMixerNode) {
    self.mixer = mixer
    super.init()
    attachRenderer()
    /* ★★ 12-22 macOS may FLUSH the renderer itself (an output change, or data it could not take in time) — everything we
     *  queued is gone while our timeline still counts it. Logged, and the next buffer re-anchors at once. */
    let t = DispatchSource.makeTimerSource(flags: .strict, queue: q)
    t.schedule(deadline: .now() + 0.01, repeating: 0.01, leeway: .milliseconds(1))
    t.setEventHandler { [weak self] in self?.settleDue() }
    t.resume()
    settleTimer = t
  }

  private func attachRenderer() {
    if #available(iOS 15.0, macOS 12.0, *) { renderer.allowedAudioSpatializationFormats = .monoStereoAndMultichannel }
    sync.addRenderer(renderer)
    if #available(macOS 12.0, iOS 15.0, *) {
      cfgObs = NotificationCenter.default.addObserver(forName: .AVSampleBufferAudioRendererOutputConfigurationDidChange,
                                                      object: renderer, queue: nil) { _ in VibeCrumbs.log("spatial DIAG OUTPUT CONFIGURATION CHANGED (macOS / AirPods)") }
    }
    flushObs = NotificationCenter.default.addObserver(forName: .AVSampleBufferAudioRendererWasFlushedAutomatically,
                                                      object: renderer, queue: nil) { [weak self] _ in
      guard let self else { return }
      self.autoFlushes += 1
      if self.autoFlushes <= 5 || self.autoFlushes % 50 == 0 { VibeCrumbs.log("spatial out FLUSHED BY macOS #\(self.autoFlushes) — re-anchoring") }
      let fire: [() -> Void] = self.q.sync { let f = Array(self.pending.values); self.pending.removeAll(); self.pendingEnd.removeAll(); self.nextPts = .invalid; return f }
      fire.forEach { $0() }
      self.onSystemFlush?()   // ★ the owner gathers its cushion again, as after a tune
    }
  }
  /** ★★★ 12-22 A FRESH RENDERER FOR A NEW CHANNEL LAYOUT (Stuart: SURROUND back on, on the Mac's speakers → "stuck making a
   *  clicking and popping sound"; the log: our feed fine, no flush, no underrun). macOS's renderer does not take a change of
   *  layout mid-stream reliably — so it never gets one: each layout starts on its own renderer and clock, exactly like a
   *  launch (which has never failed). The old one is stopped and let go. The owner flushes and re-gathers its cushion first
   *  (setUpmixMode — as a tune does), so the new one starts with a full cushion. */
  private func freshRenderer() {
    let old = renderer, oldSync = sync
    oldSync.rate = 0; old.flush()
    if let o = flushObs { NotificationCenter.default.removeObserver(o); flushObs = nil }
    if let o = cfgObs { NotificationCenter.default.removeObserver(o); cfgObs = nil }
    oldSync.removeRenderer(old, at: .zero, completionHandler: nil)
    let fire: [() -> Void] = q.sync {
      renderer = AVSampleBufferAudioRenderer(); sync = AVSampleBufferRenderSynchronizer()
      let f = Array(pending.values); pending.removeAll(); pendingEnd.removeAll(); nextPts = .invalid
      lastWall = 0; return f
    }
    attachRenderer()
    sync.setRate(1.0, time: .zero)
    fmtDesc = nil; lastVol = -1
    fire.forEach { $0() }
  }

  override func play() {
    super.play()
    if sync.rate == 0 { sync.setRate(1.0, time: sync.currentTime()) }
  }
  override func pause() {
    super.pause()
    sync.rate = 0
  }
  /** ★ 12-22 the engine itself is going (leaving a server, a rebuild, the route released): the clock stops too, so the
   *  output is let go (a station change only flushes — stop() — and keeps it running). */
  func halt() { sync.rate = 0 }
  /** A FLUSH, as the node's: what is queued is dropped, and its completions fire NOW (the module's accounting expects it).
   *  ★★★ 12-22 17:20 THE CLOCK KEEPS RUNNING (Stuart: "its switching station whilst you are building that causes it"). This
   *  used to set the synchronizer's rate to 0 and play() set it back to 1 — on EVERY station change macOS stopped and
   *  restarted the renderer's whole output, and a restart on a fully loaded Mac cut in and out until it caught up (with
   *  nothing in our log: our timeline never ran dry). The engine path never stopped its output on a switch either. Now a
   *  flush drops the old audio and the output plays silence until the new station's first buffer, anchored as before. */
  override func stop() {
    super.stop()
    dropQueued()
  }
  private func dropQueued() {
    renderer.flush()
    upmix?.reset()
    let fire: [() -> Void] = q.sync { let f = Array(pending.values); pending.removeAll(); pendingEnd.removeAll(); nextPts = .invalid; return f }
    fire.forEach { $0() }
  }
  /* ★★★ 12-22 SURROUND (VibeUpmix51): stereo goes out as 5.1 or 7.1.4 for macOS's own multichannel spatial renderer.
   *  0 = off (plain stereo — Spatialise Stereo's input), 1 = 5.1, 2 = 7.1.4 (default: Stuart, E2 "sounds higher"). */
  static var upmixMode: Int = (UserDefaults.standard.object(forKey: "vibe.upmixMode") as? Int ?? 2) == 0 ? 0 : 2   // ★ 12-22 the switch is ON (7.1.4) / OFF; a 5.1 left from testing reads as ON
  private var upmix: VibeUpmix51?
  private var upmixWas: Int?
  private var up6 = [Float]()

  override func scheduleBuffer(_ buffer: AVAudioPCMBuffer, completionHandler: AVAudioNodeCompletionHandler? = nil) {
    let frames = Int(buffer.frameLength), inCh = Int(buffer.format.channelCount), sr = buffer.format.sampleRate
    guard frames > 0, inCh > 0, let src = buffer.floatChannelData else { completionHandler?(); return }
    // ★★★ 5.1 when on and the audio is 48 kHz stereo (the upmix's filters are laid out for 48 kHz)
    let mode = (inCh == 2 && sr == 48000) ? VibeSpatialPlayerNode.upmixMode : 0
    if upmixWas != mode {
      let newCh = mode == 0 ? inCh : 8   // ★★★ 12-22 ON = the TUNED 5.1.2 (Stuart's Fleetwood Mac test through Apple's renderer)
      if upmixWas != nil, newCh != descCh {
        freshRenderer()
        VibeCrumbs.log("spatial out: SURROUND \(mode == 0 ? "off" : "tuned 5.1.2") — fresh renderer")
      }
      upmix = mode == 0 ? nil : VibeUpmix51(height: false, top2: true, tuned: true)
      upmixWas = mode
    }
    let six = upmix != nil
    let ch = upmix?.channels ?? inCh
    if fmtDesc == nil || descRate != sr || descCh != ch {
      var asbd = AudioStreamBasicDescription(mSampleRate: sr, mFormatID: kAudioFormatLinearPCM,
        mFormatFlags: kAudioFormatFlagIsFloat | kAudioFormatFlagIsPacked, mBytesPerPacket: UInt32(4 * ch),
        mFramesPerPacket: 1, mBytesPerFrame: UInt32(4 * ch), mChannelsPerFrame: UInt32(ch), mBitsPerChannel: 32, mReserved: 0)
      var d: CMAudioFormatDescription?
      var lay = AudioChannelLayout()
      lay.mChannelLayoutTag = ch == 12 ? kAudioChannelLayoutTag_Atmos_7_1_4   // L R C LFE Ls Rs Rls Rrs Vhl Vhr Ltr Rtr
                            : ch == 8 ? kAudioChannelLayoutTag_Atmos_5_1_2    // L R C LFE Ls Rs Ltm Rtm
                                       : kAudioChannelLayoutTag_MPEG_5_1_A     // L R C LFE Ls Rs
      let st: OSStatus = six
        ? CMAudioFormatDescriptionCreate(allocator: kCFAllocatorDefault, asbd: &asbd, layoutSize: MemoryLayout<AudioChannelLayout>.size,
            layout: &lay, magicCookieSize: 0, magicCookie: nil, extensions: nil, formatDescriptionOut: &d)
        : CMAudioFormatDescriptionCreate(allocator: kCFAllocatorDefault, asbd: &asbd, layoutSize: 0, layout: nil,
            magicCookieSize: 0, magicCookie: nil, extensions: nil, formatDescriptionOut: &d)
      guard st == noErr, let dd = d else { completionHandler?(); return }
      fmtDesc = dd; descRate = sr; descCh = ch
    }
    let bytes = frames * ch * 4
    var block: CMBlockBuffer?
    guard CMBlockBufferCreateWithMemoryBlock(allocator: kCFAllocatorDefault, memoryBlock: nil, blockLength: bytes,
            blockAllocator: kCFAllocatorDefault, customBlockSource: nil, offsetToData: 0, dataLength: bytes, flags: 0,
            blockBufferOut: &block) == noErr, let bb = block, CMBlockBufferAssureBlockMemory(bb) == noErr
    else { completionHandler?(); return }
    var ptr: UnsafeMutablePointer<Int8>?
    var lenAt = 0, total = 0
    guard CMBlockBufferGetDataPointer(bb, atOffset: 0, lengthAtOffsetOut: &lenAt, totalLengthOut: &total,
            dataPointerOut: &ptr) == noErr, let raw = ptr else { completionHandler?(); return }
    raw.withMemoryRebound(to: Float.self, capacity: frames * ch) { dst in
      if let u = upmix { u.process(l: src[0], r: src[1], frames: frames, dst: dst) }
      else { for c in 0..<ch { let s = src[c]; var o = c; for i in 0..<frames { dst[o] = s[i]; o += ch } } }
    }
    let dur = CMTime(value: CMTimeValue(frames), timescale: CMTimeScale(sr))
    let now = sync.currentTime()
    var pts = CMTime.zero
    var re = false
    // ★★★ settle by the CLOCK first: everything whose last frame is already due is played, whatever its timer is doing
    let due: [() -> Void] = q.sync {
      var f: [() -> Void] = []
      for (k, end) in pendingEnd where CMTimeCompare(end, now) <= 0 {
        if let d = pending.removeValue(forKey: k) { f.append(d) }
        pendingEnd.removeValue(forKey: k)
      }
      return f
    }
    due.forEach { $0() }
    q.sync {
      // ★ contiguous; re-anchor ONLY when the clock has run past everything queued (a real underrun) or at the start
      if !nextPts.isValid || CMTimeCompare(nextPts, now) < 0 {
        re = nextPts.isValid
        /* ★★★ 12-22 150 ms HEAD-START, was 30 ms (Stuart: breakups "always on a start or change never in use"; 20:49:59 a tune →
         *  "FLUSHED BY macOS"). Every macOS flush in the logs came right after a re-anchor: 30 ms is less than a Bluetooth
         *  link's own delay, so the first new audio was already late and macOS dropped the queue. The 120 ms comes OFF the
         *  cushion gathered on this path (kJitterBase 270 → 150), so tune → sound is no slower. THE LAST TEST of the
         *  renderer: if it still flushes after tunes, SPATIAL SOUND goes to the engine (H6 / folded 5.1.2). */
        nextPts = CMTimeAdd(now, CMTime(value: 15, timescale: 100))
      }
      pts = nextPts
      nextPts = CMTimeAdd(nextPts, dur)
    }
    if re { reanchors += 1; if reanchors <= 5 || reanchors % 50 == 0 { VibeCrumbs.log("spatial out RE-ANCHOR #\(reanchors) (ran dry)") } }
    var timing = CMSampleTimingInfo(duration: CMTime(value: 1, timescale: CMTimeScale(sr)), presentationTimeStamp: pts,
                                    decodeTimeStamp: .invalid)
    var frameBytes = ch * 4
    var sample: CMSampleBuffer?
    guard CMSampleBufferCreate(allocator: kCFAllocatorDefault, dataBuffer: bb, dataReady: true, makeDataReadyCallback: nil,
            refcon: nil, formatDescription: fmtDesc, sampleCount: frames, sampleTimingEntryCount: 1,
            sampleTimingArray: &timing, sampleSizeEntryCount: 1, sampleSizeArray: &frameBytes,
            sampleBufferOut: &sample) == noErr, let sb = sample else { completionHandler?(); return }
    // ★ the node's volume × the Mac fader (the main mixer's gain — the node itself is silent, so it would not apply)
    let vol = max(0, min(1, volume * (mixer?.outputVolume ?? 1)))
    if vol != lastVol { renderer.volume = vol; lastVol = vol }   // ★ only on a change (was every 20 ms)
    if !renderer.isReadyForMoreMediaData { q.sync { notReady += 1 }; if notReady <= 20 || notReady % 50 == 0 { VibeCrumbs.log(String(format: "spatial DIAG enqueue while NOT READY #%d, ahead %.0f ms", notReady, aheadSeconds() * 1000)) } }
    renderer.enqueue(sb)
    if first || six != lastLoggedSix { first = false; lastLoggedSix = six; VibeCrumbs.log("spatial out: buffer \(frames) fr \(ch) ch \(Int(sr)) Hz, status \(renderer.status.rawValue)") }
    if renderer.status == .failed { VibeCrumbs.log("spatial out FAILED: \(renderer.error?.localizedDescription ?? "?")") }
    guard let done = completionHandler else { return }
    // ★ the completion when its last frame is due (the node's moment), or at once on a flush (stop)
    let end = CMTimeAdd(pts, dur)
    let id: Int = q.sync { pendingId += 1; pending[pendingId] = done; pendingEnd[pendingId] = end; return pendingId }
    _ = id   // ★ settled by the 10 ms timer (settleDue) — and at once by stop()
  }
}


// MARK: - ★★★ 12-22 THE AUDIO CARDS, NATIVE (Stuart: "everything native, anything I ask for in future must never use
//   javascript unless there is no other way"). The JS cards took the Mac app from ~0.27 W to 0.6–0.7 W: 30 events a second
//   over the bridge, a React re-render each, a Skia image a row. Now the analyser hands its measures straight to these views
//   (on the main thread, held back by the playback cushion as before) — JS only mounts them and passes the colour, the
//   palette and the filter top. Nothing per frame crosses the bridge.

/** Who wants the analyser, and for what — main thread only. */
final class VibeAudioCardHub {
  static let views = NSHashTable<VibeAudioCardView>.weakObjects()
  static let hifi = NSHashTable<VibeHifiView>.weakObjects()   // ★★★ 12-22 the TEF screen's analyser, native
  static func changed() {
    var spec = !hifi.allObjects.isEmpty, wfTop = 0.0
    for v in views.allObjects {
      if v.kind == "spec" { spec = true }
      if v.kind == "wf", v.topHz > 100 { wfTop = max(wfTop, v.topHz) }
    }
    VibePowerModule.shared?.setCardDemand(spec: spec, wfTop: wfTop, cols: VibeAudioCardView.wfCols)
  }
  static func deliver(l: [Double], r: [Double], f: [Double]?, pl: Double = -200, pr: Double = -200, t: Double = 0) {
    for v in views.allObjects { v.feed(l: l, r: r, f: f) }
    for v in hifi.allObjects { v.feed(l: l, r: r, pl: pl, pr: pr, t: t) }
  }
}

@objc(VibeAudioCardView)
final class VibeAudioCardView: UIView {
  static let wfCols = 160, wfRows = 90
  @objc var kind: NSString = "" { didSet { rebuild() } }
  @objc var colour: NSString = "#7cfc00" { didSet { barColour = VibeAudioCardView.parse(colour as String); restyle() } }
  @objc var topHz: Double = 0 { didSet { if topHz != oldValue { clearWf(); if window != nil { VibeAudioCardHub.changed() } } } }
  @objc var lut: NSArray = [] { didSet { lutBytes = lut.compactMap { ($0 as? NSNumber)?.uint8Value }; if lutBytes.count < 1024 { lutBytes = [] } } }

  private var barColour = UIColor.green
  private var bars: [CALayer] = []
  private var held = [Double](repeating: 0, count: 15)
  private var lutBytes: [UInt8] = []
  private var ring = [UInt8](repeating: 0, count: VibeAudioCardView.wfCols * VibeAudioCardView.wfRows)
  private var seq = 0
  private var top = Double.nan, noise = Double.nan
  private var rgba = [UInt8](repeating: 0, count: VibeAudioCardView.wfCols * VibeAudioCardView.wfRows * 4)
  /* ★★ 12-22 MAX AUDIBLE FREQUENCY (Stuart: "a little thin line that shows the maximum audible frequency … an averaging
   *  system so it doesnt act like its having a fit … no point in having it go to 8.5KHz if its only 1dB above the noise").
   *  Per column: its level averaged over ~1 s (a lone speckle does not count, steady faint detail does) and its own noise
   *  floor (the quietest it has been lately, creeping up 0.5 dB/s — steady hiss sits on it). A column is AUDIBLE when it
   *  is ≥ 6 dB over its own floor AND within 45 dB of the loudest audio now (fainter than that, the music masks it). The
   *  highest audible column, eased over ~2 s, holds through silence; shown to 0.1 kHz. */
  private var colAvg = [Double](repeating: .nan, count: VibeAudioCardView.wfCols)
  private var maxHz = Double.nan
  private var maxRows = 0
  private let maxLine = CALayer()
  private let maxLabel = CATextLayer()

  override init(frame: CGRect) { super.init(frame: frame); isUserInteractionEnabled = false; clipsToBounds = true }
  required init?(coder: NSCoder) { fatalError() }

  override func didMoveToWindow() {
    super.didMoveToWindow()
    if window != nil { VibeAudioCardHub.views.add(self) } else { VibeAudioCardHub.views.remove(self) }
    VibeAudioCardHub.changed()
  }

  private func rebuild() {
    bars.forEach { $0.removeFromSuperlayer() }; bars = []
    if kind == "spec" {
      backgroundColor = .clear
      for _ in 0..<15 { let b = CALayer(); b.cornerRadius = 1.5; layer.addSublayer(b); bars.append(b) }
      restyle()
    } else if kind == "wf" {
      backgroundColor = .black
      layer.contentsGravity = .resize
      maxLine.backgroundColor = UIColor.white.withAlphaComponent(0.85).cgColor
      maxLabel.fontSize = 9; maxLabel.contentsScale = UIScreen.main.scale
      maxLabel.font = UIFont.systemFont(ofSize: 9, weight: .bold)
      maxLabel.foregroundColor = UIColor.white.cgColor
      maxLabel.backgroundColor = UIColor.black.withAlphaComponent(0.55).cgColor
      maxLabel.cornerRadius = 2; maxLabel.alignmentMode = .center; maxLabel.truncationMode = .none
      maxLine.isHidden = true; maxLabel.isHidden = true
      layer.addSublayer(maxLine); layer.addSublayer(maxLabel)
    }
    setNeedsLayout()
    if window != nil { VibeAudioCardHub.changed() }
  }
  private func restyle() { for b in bars { b.backgroundColor = barColour.cgColor } }

  override func layoutSubviews() { super.layoutSubviews(); layoutBars(); if kind == "wf" { placeMax() } }
  private func layoutBars() {
    guard !bars.isEmpty else { return }
    let n = CGFloat(bars.count), gap: CGFloat = 3, w = bounds.width, h = bounds.height
    let bw = max(1, (w - (n - 1) * gap) / n)
    CATransaction.begin(); CATransaction.setDisableActions(true)
    for (i, b) in bars.enumerated() {
      let v = CGFloat(held[i]), bh = max(2, v * h)
      b.frame = CGRect(x: CGFloat(i) * (bw + gap), y: h - bh, width: bw, height: bh)
      b.opacity = Float(0.35 + 0.65 * v)
    }
    CATransaction.commit()
  }

  func feed(l: [Double], r: [Double], f: [Double]?) {
    if kind == "spec", l.count == 15, r.count == 15 {
      var moved = false
      for i in 0..<15 {
        let v = max(0, min(1, ((l[i] + r[i]) / 2 + 70) / 60))
        let nv = max(v, held[i] - 0.033)   // the JS card's fall (0.04 at 25/s), per second the same
        if abs(nv - held[i]) > 0.002 { moved = true }
        held[i] = nv
      }
      if moved { layoutBars() }
    } else if kind == "wf", let f, f.count == VibeAudioCardView.wfCols {
      addRow(f)
    }
  }

  private func clearWf() {
    seq = 0; top = .nan; noise = .nan; for i in ring.indices { ring[i] = 0 }
    for c in colAvg.indices { colAvg[c] = .nan }
    maxHz = .nan; maxRows = 0; maxLine.isHidden = true; maxLabel.isHidden = true
    if kind == "wf" { draw() }
  }

  /* ★★ 12-22 v3 — LIKE THE ANALYSER'S PEAK HOLD (Stuart: "it doesnt have to be too fancy just listen for the highest
   *  frequencies and if they are loud enough move the line there, the average should work like the Peak decay on the
   *  spectrum analyser"). Each row: the highest column loud enough NOW (two neighbours agreeing) — loud enough = ≥ 10 dB
   *  over the quietest part of the 2-s average spectrum (the empty band above the filter / encoder, or the hiss) and
   *  within 70 dB of its loudest column. The line JUMPS UP to it at once, holds 1.5 s, then falls 1/20 of the span a
   *  second — never below what is loud enough now. (v1, own-floor per column, sat at 1.7 kHz on DAB+: Stuart 7083.) */
  private var maxHold = 0
  private func updateMax(_ f: [Double], loud: Double) {
    let cols = VibeAudioCardView.wfCols
    for c in 0..<cols {
      let v = max(-160, f[c])
      colAvg[c] = colAvg[c].isNaN ? v : colAvg[c] + 0.05 * (v - colAvg[c])
    }
    maxRows += 1
    guard maxRows >= 15, topHz > 100 else { placeMax(); return }
    let srt = colAvg.sorted()
    let ref = srt[max(0, Int(Double(cols) * 0.05))], peak = srt[cols - 1]
    guard peak > -150 else { placeMax(); return }   // silence: the line holds where it is
    let thr = max(ref + 10, peak - 70)
    var hi = -1
    for c in stride(from: cols - 1, to: 0, by: -1) where f[c] >= thr && f[c - 1] >= thr { hi = c; break }
    let now = hi >= 0 ? Double(hi + 1) / Double(cols) * topHz : 0
    if maxHz.isNaN || now >= maxHz { maxHz = now; maxHold = 15 }        // up at once, held ~1.5 s
    else if maxHold > 0 { maxHold -= 1 }
    else { maxHz = max(now, maxHz - topHz / 200) }                      // then down 1/20 of the span a second
    if maxHz <= 0 { maxHz = .nan; maxLine.isHidden = true; maxLabel.isHidden = true; return }
    placeMax()
  }

  private func placeMax() {
    guard !maxHz.isNaN, topHz > 100, bounds.width > 0 else { return }
    let w = bounds.width, h = bounds.height
    let x = (CGFloat(min(maxHz, topHz) / topHz) * w).rounded()
    let text = String(format: "%.1f kHz MAX AUDIBLE", (maxHz / 100).rounded() / 10)
    CATransaction.begin(); CATransaction.setDisableActions(true)
    maxLine.isHidden = false; maxLabel.isHidden = false
    maxLine.frame = CGRect(x: max(0, x - 0.5), y: 0, width: 1, height: h)
    if (maxLabel.string as? String) != text { maxLabel.string = text }
    let font = UIFont.systemFont(ofSize: 9, weight: .bold)
    let lw = ceil((text as NSString).size(withAttributes: [.font: font]).width) + 8, lh: CGFloat = 13
    let lx = x + 3 + lw <= w ? x + 3 : max(0, x - 3 - lw)   // beside the line, on whichever side has room
    maxLabel.frame = CGRect(x: lx, y: 3, width: lw, height: lh)
    CATransaction.commit()
  }

  /** The JS card's levelling, rule for rule: the row's 97th percentile (eased) is the palette's top, its 30th + 4 dB (eased
   *  slowly) the floor, kept 20–60 dB under the top; v = 1 + x^1.4 · 254. */
  private func addRow(_ f: [Double]) {
    let srt = f.filter { $0 > -190 }.sorted()
    if !srt.isEmpty {
      let q = srt[min(srt.count - 1, Int(Double(srt.count) * 0.97))]
      top = top.isNaN ? q : top + (q > top ? 0.25 : 0.04) * (q - top)
      let n = srt[Int(Double(srt.count) * 0.3)] + 4
      noise = noise.isNaN ? n : noise + 0.03 * (n - noise)
    }
    let t = top.isNaN ? -30 : top
    let lo = max(t - 60, min(t - 20, noise.isNaN ? t - 60 : noise)), span = t - lo
    updateMax(f, loud: t)
    let cols = VibeAudioCardView.wfCols, row = (seq % VibeAudioCardView.wfRows) * cols
    for c in 0..<cols {
      let x = (f[c] - lo) / span
      ring[row + c] = f[c] <= -190 || x <= 0 ? 1 : UInt8(max(1, min(255, (1 + pow(min(1, x), 1.4) * 254).rounded())))
    }
    seq += 1
    draw()
  }

  private func draw() {
    let cols = VibeAudioCardView.wfCols, rows = VibeAudioCardView.wfRows, n = min(seq, rows)
    let haveLut = lutBytes.count >= 1024
    for y in 0..<rows {
      let o = y * cols * 4
      if y >= n { for c in 0..<cols { rgba[o + c * 4] = 0; rgba[o + c * 4 + 1] = 0; rgba[o + c * 4 + 2] = 0; rgba[o + c * 4 + 3] = 255 }; continue }
      let src = ((seq - 1 - y) % rows) * cols
      for c in 0..<cols {
        let v = Int(ring[src + c]), p = o + c * 4
        if haveLut { rgba[p] = lutBytes[v * 4]; rgba[p + 1] = lutBytes[v * 4 + 1]; rgba[p + 2] = lutBytes[v * 4 + 2] }
        else { rgba[p] = 0; rgba[p + 1] = UInt8(v); rgba[p + 2] = 0 }
        rgba[p + 3] = 255
      }
    }
    let img: CGImage? = rgba.withUnsafeBytes { raw in
      guard let prov = CGDataProvider(data: Data(raw) as CFData) else { return nil }
      return CGImage(width: cols, height: rows, bitsPerComponent: 8, bitsPerPixel: 32, bytesPerRow: cols * 4,
                     space: CGColorSpaceCreateDeviceRGB(), bitmapInfo: CGBitmapInfo(rawValue: CGImageAlphaInfo.noneSkipLast.rawValue),
                     provider: prov, decode: nil, shouldInterpolate: true, intent: .defaultIntent)
    }
    CATransaction.begin(); CATransaction.setDisableActions(true)
    layer.contents = img
    CATransaction.commit()
  }

  static func parse(_ s: String) -> UIColor {
    var h = s.trimmingCharacters(in: .whitespaces); if h.hasPrefix("#") { h.removeFirst() }
    if h.count == 3 { h = h.map { "\($0)\($0)" }.joined() }
    guard h.count == 6 || h.count == 8, let v = UInt64(h, radix: 16) else { return .green }
    let a = h.count == 8 ? CGFloat(v & 0xff) / 255 : 1, rgb = h.count == 8 ? v >> 8 : v
    return UIColor(red: CGFloat((rgb >> 16) & 0xff) / 255, green: CGFloat((rgb >> 8) & 0xff) / 255, blue: CGFloat(rgb & 0xff) / 255, alpha: a)
  }
}

@objc(VibeAudioCardManager)
final class VibeAudioCardManager: RCTViewManager {
  override static func requiresMainQueueSetup() -> Bool { true }
  override func view() -> UIView! { VibeAudioCardView() }
}

// MARK: - ★★★ 12-22 SNR / MER HISTORY, NATIVE (Stuart: "SNR history should probably be MER history on DAB" — and the
//   standing rule, everything native). The JS card read the meter on a JS timer twice a second, open or closed. Now
//   VibeLevelHistory samples natively (main run loop, 0.5 s) while the card is on the rail: the meter core's SNR
//   (vibeMeterSnrNow), or on DAB the multiplex MER JS hands over when it changes (it arrives in the server's DAB status,
//   which JS already reads). A switch SNR ↔ MER starts a new history — different units. VibeHistoryCardView draws it.

final class VibeLevelHistory {
  struct P { let t: TimeInterval; let v: Double }
  static var pts: [P] = []
  static var mer = Double.nan          // DAB: the multiplex MER; NaN = not DAB → the meter's SNR
  static var merMode = false
  static var map = 1                   // the bar's map (2 = snrpk → its zones)
  private static var timer: Timer?
  static let views = NSHashTable<VibeHistoryCardView>.weakObjects()
  static func setSampling(_ on: Bool) {
    if on, timer == nil {
      sample()
      let t = Timer(timeInterval: 0.5, repeats: true) { _ in sample() }
      t.tolerance = 0.1
      RunLoop.main.add(t, forMode: .common); timer = t
    } else if !on { timer?.invalidate(); timer = nil }
  }
  static func setMer(_ v: Double) {
    let m = v.isFinite && v > -100
    if m != merMode { merMode = m; pts.removeAll() }
    mer = m ? v : .nan
    for w in views.allObjects { w.redraw() }
  }
  static func sample() {
    let now = Date().timeIntervalSince1970
    var v = Double.nan
    if merMode { v = mer }
    else { var s = 0.0; var mp: Int32 = 1; if vibeMeterSnrNow(&s, &mp) != 0 { v = s; map = Int(mp) } }
    if v.isFinite { pts.append(P(t: now, v: v)) }
    while let f = pts.first, f.t < now - 600 { pts.removeFirst() }
    for w in views.allObjects { w.redraw() }
  }
}

@objc(VibeHistoryCardView)
final class VibeHistoryCardView: UIView {
  static let win: TimeInterval = 120
  private let big = UILabel(), unit = UILabel(), note = UILabel()
  private let lineL = CAShapeLayer(), grad = CAGradientLayer(), grid = CAShapeLayer(), zones = CAShapeLayer()
  private let gH: CGFloat = 70, bigH: CGFloat = 30
  static let RED = UIColor(red: 0xE5/255, green: 0x32/255, blue: 0x2B/255, alpha: 1)
  static let AMB = UIColor(red: 0xF5/255, green: 0xA6/255, blue: 0x23/255, alpha: 1)
  static let GRN = UIColor(red: 0x3D/255, green: 0xDC/255, blue: 0x57/255, alpha: 1)

  override init(frame: CGRect) {
    super.init(frame: frame); isUserInteractionEnabled = false
    big.font = .systemFont(ofSize: 24, weight: .bold); unit.font = .systemFont(ofSize: 12, weight: .semibold)
    unit.textColor = UIColor.white.withAlphaComponent(0.6); unit.text = "dB"
    note.font = .systemFont(ofSize: 10); note.textColor = UIColor.white.withAlphaComponent(0.6); note.numberOfLines = 2
    [big, unit, note].forEach(addSubview)
    grid.strokeColor = UIColor.white.withAlphaComponent(0.09).cgColor; grid.lineWidth = 1; grid.fillColor = nil
    zones.lineWidth = 1; zones.fillColor = nil; zones.lineDashPattern = [3, 3]; zones.strokeColor = UIColor.white.withAlphaComponent(0.3).cgColor
    lineL.fillColor = nil; lineL.strokeColor = UIColor.black.cgColor; lineL.lineWidth = 1.8; lineL.lineJoin = .round
    grad.mask = lineL
    [grid, zones, grad].forEach { layer.addSublayer($0) }
  }
  required init?(coder: NSCoder) { fatalError() }
  override func didMoveToWindow() {
    super.didMoveToWindow()
    if window != nil { VibeLevelHistory.views.add(self); redraw() } else { VibeLevelHistory.views.remove(self) }
  }
  override func layoutSubviews() { super.layoutSubviews(); redraw() }

  func redraw() {
    guard window != nil, bounds.width > 0 else { return }
    let w = bounds.width, now = Date().timeIntervalSince1970
    let win = VibeLevelHistory.pts.filter { $0.t >= now - VibeHistoryCardView.win }
    let vs = win.map { $0.v }
    let mx = vs.max() ?? 0
    let top = max(30, ((mx + 5) / 10).rounded(.up) * 10)
    let mer = VibeLevelHistory.merMode
    let (redTo, greenAt): (Double, Double) = mer ? (10, 16) : (VibeLevelHistory.map == 2 ? (18, 35) : (10, 20))
    let tl: (Double?) -> UIColor = { v in
      guard let v else { return UIColor.white.withAlphaComponent(0.55) }
      return v < redTo ? VibeHistoryCardView.RED : v < greenAt ? VibeHistoryCardView.AMB : VibeHistoryCardView.GRN
    }
    let cur = vs.last
    big.text = cur.map { String(format: "%.1f", $0) } ?? "—"; big.textColor = tl(cur)
    big.sizeToFit(); big.frame.origin = CGPoint(x: 0, y: 0)
    unit.sizeToFit(); unit.frame.origin = CGPoint(x: big.frame.maxX + 3, y: big.frame.maxY - unit.frame.height - 4)
    let g0 = bigH + 2, H = gH
    let fr: (Double) -> CGFloat = { CGFloat(max(0, min(1, $0 / top))) }
    CATransaction.begin(); CATransaction.setDisableActions(true)
    let gp = UIBezierPath()
    for f in [0.25, 0.5, 0.75, 1.0] { gp.move(to: CGPoint(x: 0, y: g0 + H * CGFloat(f))); gp.addLine(to: CGPoint(x: w, y: g0 + H * CGFloat(f))) }
    grid.path = gp.cgPath
    let zp = UIBezierPath()
    for v in [redTo, greenAt] { let y = g0 + H - fr(v) * H; zp.move(to: CGPoint(x: 0, y: y)); zp.addLine(to: CGPoint(x: w, y: y)) }
    zones.path = zp.cgPath
    let lp = UIBezierPath(); var prev: TimeInterval = 0
    for p in win {
      let x = CGFloat((p.t - (now - VibeHistoryCardView.win)) / VibeHistoryCardView.win) * w
      let y = H - fr(p.v) * H
      if lp.isEmpty || p.t - prev >= 2 { lp.move(to: CGPoint(x: x, y: y)) } else { lp.addLine(to: CGPoint(x: x, y: y)) }
      prev = p.t
    }
    grad.frame = CGRect(x: 0, y: g0, width: w, height: H)
    lineL.frame = grad.bounds; lineL.path = lp.cgPath
    // traffic-light bands, hard edges, bottom (0) → top
    let r = Double(fr(redTo)), g = Double(fr(greenAt))
    grad.startPoint = CGPoint(x: 0.5, y: 1); grad.endPoint = CGPoint(x: 0.5, y: 0)
    grad.colors = [VibeHistoryCardView.RED, VibeHistoryCardView.RED, VibeHistoryCardView.AMB, VibeHistoryCardView.AMB,
                   VibeHistoryCardView.GRN, VibeHistoryCardView.GRN].map { $0.cgColor }
    grad.locations = [0, r, r, g, g, 1].map { NSNumber(value: $0) }
    CATransaction.commit()
    let f1: (Double?) -> String = { $0.map { String(format: "%.1f", $0) } ?? "—" }
    let avg = vs.isEmpty ? nil : vs.reduce(0, +) / Double(vs.count)
    note.text = "last 2 min · avg \(f1(avg)) · min \(f1(vs.min())) · max \(f1(vs.max())) · scale 0–\(Int(top)) dB"
    note.frame = CGRect(x: 0, y: g0 + H + 4, width: w, height: 28)
  }
}

@objc(VibeHistoryCardManager)
final class VibeHistoryCardManager: RCTViewManager {
  override static func requiresMainQueueSetup() -> Bool { true }
  override func view() -> UIView! { VibeHistoryCardView() }
}



// MARK: - ★★★ 12-22 SURROUND UPMIX FOR THE MAC'S SPATIAL OUTPUT (Stuart: "we need to do a Dolby Pro Logic style spatialise and
//   output multichannel so that the OS can do its own binaural mix"). Stereo → 5.1 or 7.1.4, handed to the renderer as PCM
//   channels: macOS renders them with its OWN multichannel spatial engine — on AirPods real virtual speakers, centre and sub,
//   which Spatialise Stereo only approximates. No codec anywhere: the stream stays stereo Opus; PCM 7.1.4 is free too.
//   Proven offline 12-22 on Stuart's AirPods: 5.1 = D3 "is what I hear with apple's renderer"; 7.1.4 = E2 "sounds higher"
//   (the ambience — snare reverb — lifted overhead). tools/upmix51_reference.py streaming, bin for bin. ~43 ms (one frame).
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
      lowC[k] = f <= 150 ? 1 : f >= 500 ? 0 : 0.5 * (1 + cosf(Float.pi * (f - 150) / 350))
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
    smoothStarted = false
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
    if smoothStarted {
      var a: Float = 0.8, b: Float = 0.2
      vDSP_vsmsma(pll, 1, &a, w.pl, 1, &b, &pll, 1, n); vDSP_vsmsma(prr, 1, &a, w.pr, 1, &b, &prr, 1, n)
      vDSP_vsmsma(plrR, 1, &a, w.xr, 1, &b, &plrR, 1, n); vDSP_vsmsma(plrI, 1, &a, w.xi, 1, &b, &plrI, 1, n)
    } else { pll = w.pl; prr = w.pr; plrR = w.xr; plrI = w.xi }
    smoothStarted = true
    var eps: Float = 1e-20, two: Float = 2, zero: Float = 0, one: Float = 1
    vDSP_vdist(plrR, 1, plrI, 1, &w.m, 1, n)                                   // |PLR|
    vDSP_vmul(pll, 1, prr, 1, &w.t1, 1, n); vDSP_vsadd(w.t1, 1, &eps, &w.t1, 1, n); vvsqrtf(&w.t1, w.t1, &cnt)
    vDSP_vdiv(w.t1, 1, w.m, 1, &w.coh, 1, n)                                  // coh = |PLR| / √(PLL·PRR)
    vDSP_vadd(pll, 1, prr, 1, &w.t1, 1, n); vDSP_vsadd(w.t1, 1, &eps, &w.t1, 1, n)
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
    vDSP_vmax(w.gc, 1, lowC, 1, &w.gc, 1, n)
    var m1: Float = -1
    vDSP_vsmsa(w.coh, 1, &m1, &one, &w.t1, 1, n); vDSP_vclip(w.t1, 1, &zero, &one, &w.t1, 1, n)  // 1−coh, clipped
    var e7: Float = 0.7; vvpowsf(&w.amb, &e7, w.t1, &cnt)                      // amb = (1−coh)^0.7
    var hf: Float = 0.5
    vDSP_vadd(lr, 1, rr, 1, &w.t1, 1, n); vDSP_vsmul(w.t1, 1, &hf, &w.t1, 1, n)   // (L+R)/2 re
    vDSP_vadd(li, 1, ri, 1, &w.t2, 1, n); vDSP_vsmul(w.t2, 1, &hf, &w.t2, 1, n)   // (L+R)/2 im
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
    vDSP_vmul(pll, 1, prr, 1, &w.t1, 1, n); vDSP_vsadd(w.t1, 1, &eps, &w.t1, 1, n); vvsqrtf(&w.t1, w.t1, &cnt)
    vDSP_vdiv(w.t1, 1, plrR, 1, &w.ng, 1, n); vDSP_vneg(w.ng, 1, &w.ng, 1, n)
    vDSP_vclip(w.ng, 1, &zero, &one, &w.ng, 1, n)
    vDSP_vsub(rr, 1, lr, 1, &w.sr2, 1, n); vDSP_vsmul(w.sr2, 1, &hf, &w.sr2, 1, n)   // S = (L−R)/2
    vDSP_vsub(ri, 1, li, 1, &w.si2, 1, n); vDSP_vsmul(w.si2, 1, &hf, &w.si2, 1, n)
    vDSP_vmul(w.sr2, 1, w.ng, 1, &w.sr2, 1, n); vDSP_vmul(w.si2, 1, w.ng, 1, &w.si2, 1, n)   // ng·S
    vDSP_vmul(w.sr2, 1, shelf, 1, &w.t1, 1, n); vDSP_vmul(w.si2, 1, shelf, 1, &w.t2, 1, n)  // (L and R carry the shelf)
    vDSP_vsub(w.t1, 1, yr[0], 1, &yr[0], 1, n); vDSP_vsub(w.t2, 1, yi[0], 1, &yi[0], 1, n)   // L − ng·S
    vDSP_vadd(w.t1, 1, yr[1], 1, &yr[1], 1, n); vDSP_vadd(w.t2, 1, yi[1], 1, &yi[1], 1, n)   // R + ng·S
    vDSP_vadd(w.sr2, 1, yr[4], 1, &yr[4], 1, n); vDSP_vadd(w.si2, 1, yi[4], 1, &yi[4], 1, n) // Ls + ng·S
    vDSP_vadd(w.sr2, 1, yr[5], 1, &yr[5], 1, n); vDSP_vadd(w.si2, 1, yi[5], 1, &yi[5], 1, n) // Rs + ng·S
    if height {   // the tops: amb^0.5 (of the shaped ambience) above ~1 kHz — where a snare's reverb lives
      vvsqrtf(&w.sh, w.amb, &cnt); vDSP_vmul(w.sh, 1, hp1k, 1, &w.sh, 1, n)
      vDSP_vmul(w.sh, 1, lr, 1, &yr[6], 1, n); vDSP_vmul(w.sh, 1, li, 1, &yi[6], 1, n)
      vDSP_vmul(w.sh, 1, rr, 1, &yr[7], 1, n); vDSP_vmul(w.sh, 1, ri, 1, &yi[7], 1, n)
    }
    if flat {   // ★ the fronts give up the ambience the sends took: fg = √clip(1 − s², 0.25, 1), s² = (0.7·amb·lp7)² + amb·hp1k²
      vDSP_vmul(w.amb, 1, lp7, 1, &w.t1, 1, n); var k49: Float = 0.49
      vDSP_vsq(w.t1, 1, &w.t1, 1, n); vDSP_vsmul(w.t1, 1, &k49, &w.t1, 1, n)
      if height { vDSP_vsq(hp1k, 1, &w.t2, 1, n); vDSP_vmul(w.t2, 1, w.amb, 1, &w.t2, 1, n); vDSP_vadd(w.t1, 1, w.t2, 1, &w.t1, 1, n) }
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
              if v > 0.9 || v < -0.9 { let av = abs(v); v = (v < 0 ? -1 : 1) * (0.9 + 0.1 * tanhf((av - 0.9) / 0.1)) }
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



// MARK: - ★★★ 12-22 THE TEF SCREEN'S HI-FI ANALYSER, NATIVE (Stuart: 1.7 W "on the simplest radio screen to render. Let me
//   guess the spectrum analyser and vu meter are still javascript" — they were: a 30 Hz JS timer rebuilding a Skia picture
//   of ~750 segments). The same look and the same ballistics as src/utils/hifiAnalyser.ts (the web's tefUi drawSa): two
//   banks of 15 third-octave columns × 22 VFD segments, LEFT / RIGHT level rows of 40, palette from 30 % up, ghosts at
//   0.11, peak caps in the palette's top colour; fast attack, full scale falls in 0.45 s (1.5 s calm), caps held 0.9 s
//   (meters 1.2 s); each measure shown at its place in the audio (the pacer). One CALayer a segment: a frame changes only
//   the segments whose state changed, Core Animation composites on the GPU, and the link stops when the bars are at rest.
//   Fed by VibeAudioCardHub — nothing crosses to JS; JS mounts it and passes the palette, the ink and "calm".
@objc(VibeHifiView)
final class VibeHifiView: UIView {
  private static let nB = 15, saSegs = 22, lvSegs = 40
  private static let saTop = -12.0, saFloor = -78.0, lvFloor = -48.0, lvTop = 0.0
  private static let labels = ["25", "40", "63", "100", "160", "250", "400", "630", "1k", "1.6k", "2.5k", "4k", "6.3k", "10k", "16k"]
  @objc var lut: NSArray = [] { didSet { lutBytes = lut.compactMap { ($0 as? NSNumber)?.uint8Value }; if lutBytes.count < 1024 { lutBytes = [] }; built = .zero; setNeedsLayout() } }
  @objc var ink: NSString = "0,230,0" { didSet {
    let p = (ink as String).split(separator: ",").map { CGFloat(Double($0.trimmingCharacters(in: .whitespaces)) ?? 0) / 255 }
    if p.count >= 3 { inkC = (p[0], p[1], p[2]) }; built = .zero; setNeedsLayout() } }
  @objc var calm: Bool = false

  private var lutBytes: [UInt8] = []
  private var inkC: (CGFloat, CGFloat, CGFloat) = (0, 230.0 / 255, 0)
  // ballistics (hifiStep)
  private var lvl = [[Double]](repeating: [Double](repeating: VibeHifiView.saFloor, count: VibeHifiView.nB), count: 2)
  private var pk = [[Double]](repeating: [Double](repeating: VibeHifiView.saFloor, count: VibeHifiView.nB), count: 2)
  private var pkAt = [[Double]](repeating: [Double](repeating: 0, count: VibeHifiView.nB), count: 2)
  private var lv = [VibeHifiView.lvFloor, VibeHifiView.lvFloor], lvPk = [VibeHifiView.lvFloor, VibeHifiView.lvFloor], lvPkAt = [0.0, 0.0]
  private var at = 0.0
  // pacing (paceIn / paceOut)
  private struct M { let l: [Double]; let r: [Double]; let pl: Double; let pr: Double }
  private var q: [(due: Double, m: M)] = []
  private var last: M?; private var lastDue = 0.0
  // layers
  private var saSeg: [[[CALayer]]] = [], saCapL: [[CALayer]] = [], lvSeg: [[CALayer]] = [], lvCapL: [CALayer] = []
  private var saLitS: [[Int]] = [], saCapS: [[Int]] = [], lvLitS: [Int] = [], lvCapS: [Int] = []
  private var saGeo = (bottom: CGFloat(0), segH: CGFloat(0), segFill: CGFloat(0))
  private var lvGeo: [(CGFloat) -> CGFloat] = []
  private var built = CGSize.zero
  private var link: CADisplayLink?

  override init(frame: CGRect) { super.init(frame: frame); isUserInteractionEnabled = false; backgroundColor = .clear }
  required init?(coder: NSCoder) { fatalError() }

  override func didMoveToWindow() {
    super.didMoveToWindow()
    if window != nil { VibeAudioCardHub.hifi.add(self) } else { VibeAudioCardHub.hifi.remove(self); link?.invalidate(); link = nil }
    VibeAudioCardHub.changed()
  }
  override func layoutSubviews() { super.layoutSubviews(); if bounds.size != built { build() } }

  private func segCol(_ frac: Double) -> CGColor {
    if lutBytes.count >= 1024 {
      let i = max(0, min(255, Int(((0.3 + 0.7 * frac) * 255).rounded()))) * 4
      return UIColor(red: CGFloat(lutBytes[i]) / 255, green: CGFloat(lutBytes[i + 1]) / 255, blue: CGFloat(lutBytes[i + 2]) / 255, alpha: 1).cgColor
    }
    return UIColor(red: inkC.0, green: inkC.1, blue: inkC.2, alpha: 1).cgColor
  }
  private var capCol: CGColor {
    lutBytes.count >= 1024 ? UIColor(red: CGFloat(lutBytes[1020]) / 255, green: CGFloat(lutBytes[1021]) / 255, blue: CGFloat(lutBytes[1022]) / 255, alpha: 1).cgColor
                           : UIColor(red: inkC.0, green: inkC.1, blue: inkC.2, alpha: 1).cgColor
  }

  private func build() {
    built = bounds.size
    layer.sublayers?.forEach { $0.removeFromSuperlayer() }
    saSeg = []; saCapL = []; lvSeg = []; lvCapL = []
    let w = bounds.width, h = bounds.height
    guard w > 40, h > 40 else { return }
    CATransaction.begin(); CATransaction.setDisableActions(true)
    let gap: CGFloat = 24, labH: CGFloat = 18, lvTop: CGFloat = 3, lvRowH: CGFloat = 12
    let bankW = (w - gap - 16) / 2
    let lvSegW = bankW / CGFloat(Self.lvSegs), lvFillW = max(2, lvSegW * 0.72), lvScale = lvTop + lvRowH + 11
    let lvX = { (ch: Int, f: CGFloat) -> CGFloat in ch == 1 ? w - 8 - f * bankW : 8 + f * bankW }
    let font = UIFont(name: "Menlo-Bold", size: 10) ?? UIFont.monospacedSystemFont(ofSize: 10, weight: .semibold)
    let text = { (t: String, x: CGFloat, y: CGFloat, a: CGFloat, align: Int) in   // y = baseline; align -1 l, 0 c, 1 r
      let tl = CATextLayer(); tl.string = t; tl.font = font; tl.fontSize = 10; tl.contentsScale = UIScreen.main.scale
      tl.foregroundColor = UIColor(red: self.inkC.0, green: self.inkC.1, blue: self.inkC.2, alpha: a).cgColor
      let tw = ceil((t as NSString).size(withAttributes: [.font: font]).width)
      let tx = align < 0 ? x : align > 0 ? x - tw : x - tw / 2
      tl.frame = CGRect(x: tx, y: y - font.ascender, width: tw + 1, height: ceil(font.lineHeight))
      self.layer.addSublayer(tl)
    }
    let cap = capCol
    lvGeo = []
    for ch in 0..<2 {
      let segX = { (k: Int) -> CGFloat in ch == 1 ? lvX(1, CGFloat(k) / CGFloat(Self.lvSegs)) - lvFillW : lvX(0, CGFloat(k) / CGFloat(Self.lvSegs)) }
      var row: [CALayer] = []
      for k in 0..<Self.lvSegs {
        let l = CALayer(); l.frame = CGRect(x: segX(k), y: lvTop, width: lvFillW, height: lvRowH)
        l.backgroundColor = segCol(Double(k) / Double(Self.lvSegs - 1)); l.opacity = 0.11
        layer.addSublayer(l); row.append(l)
      }
      lvSeg.append(row)
      let c = CALayer(); c.backgroundColor = cap; c.isHidden = true; c.frame = CGRect(x: 0, y: lvTop, width: lvFillW, height: lvRowH)
      layer.addSublayer(c); lvCapL.append(c)
      lvGeo.append({ k in segX(Int(k)) })
      text(ch == 1 ? "RIGHT" : "LEFT", lvX(ch, 0), lvScale, 0.75, ch == 1 ? 1 : -1)
      for d in [-36.0, -24.0, -12.0, -6.0] { text(String(Int(d)), lvX(ch, CGFloat((d - Self.lvFloor) / (Self.lvTop - Self.lvFloor))), lvScale, 0.55, 0) }
    }
    text("0", w / 2, lvScale, 0.55, 0)
    let n = Self.nB, colW = bankW / CGFloat(n), barW = max(3, colW * 0.68)
    let top = lvScale + 6, bottom = h - labH
    let segH = (bottom - top) / CGFloat(Self.saSegs), segFill = max(1.5, segH * 0.72)
    saGeo = (bottom, segH, segFill)
    let every = colW >= 22 ? 1 : colW >= 12 ? 2 : 3
    for ch in 0..<2 {
      let x0 = 8 + CGFloat(ch) * (bankW + gap)
      var bank: [[CALayer]] = [], caps: [CALayer] = []
      for i in 0..<n {
        let cx = x0 + CGFloat(i) * colW + (colW - barW) / 2
        var col: [CALayer] = []
        for k in 0..<Self.saSegs {
          let l = CALayer(); l.frame = CGRect(x: cx, y: bottom - CGFloat(k + 1) * segH + (segH - segFill) / 2, width: barW, height: segFill)
          l.backgroundColor = segCol(Double(k) / Double(Self.saSegs - 1)); l.opacity = 0.11
          layer.addSublayer(l); col.append(l)
        }
        bank.append(col)
        let c = CALayer(); c.backgroundColor = cap; c.isHidden = true; c.frame = CGRect(x: cx, y: 0, width: barW, height: segFill)
        layer.addSublayer(c); caps.append(c)
        if i % every == 0 { text(Self.labels[i], cx + barW / 2, h - 5, 0.6, 0) }
      }
      saSeg.append(bank); saCapL.append(caps)
    }
    saLitS = [[Int]](repeating: [Int](repeating: 0, count: n), count: 2); saCapS = [[Int]](repeating: [Int](repeating: -2, count: n), count: 2)
    lvLitS = [0, 0]; lvCapS = [-2, -2]
    CATransaction.commit()
    render()
  }

  // ── the measures, from the analyser (main thread) ───────────────────────────────────────────────────────────────────
  func feed(l: [Double], r: [Double], pl: Double, pr: Double, t: Double) {
    guard l.count >= Self.nB, r.count >= Self.nB else { return }
    let now = CACurrentMediaTime() * 1000
    var due = now + max(0, min(600, t.isFinite ? t : 0))
    if let tail = q.last?.due, due <= tail { due = tail + 1 }
    q.append((due, M(l: l, r: r, pl: pl, pr: pr)))
    while q.count > 1, q[q.count - 1].due - q[0].due > 600 { q.removeFirst() }
    if link == nil, window != nil {
      let k = CADisplayLink(target: self, selector: #selector(tick))
      if #available(iOS 15.0, *) { k.preferredFrameRateRange = CAFrameRateRange(minimum: 24, maximum: 30, preferred: 30) } else { k.preferredFramesPerSecond = 30 }
      k.add(to: .main, forMode: .common); link = k
    }
  }
  private func paceOut(_ now: Double) -> M? {
    var got: (due: Double, m: M)?
    while let f = q.first, f.due <= now { got = q.removeFirst() }
    if let g = got { last = g.m; lastDue = g.due; return g.m }
    if let m = last, now - lastDue <= 160 { return m }
    last = nil; return nil
  }

  @objc private func tick() {
    let now = CACurrentMediaTime() * 1000
    let m = paceOut(now)
    step(m, now)
    render()
    // at rest: nothing queued, nothing held, every bar, cap and meter on the floor → the link stops until the next measure
    if q.isEmpty && last == nil && lv.allSatisfy({ $0 <= Self.lvFloor }) && lvPk.allSatisfy({ $0 <= Self.lvFloor })
        && lvl.allSatisfy({ $0.allSatisfy { $0 <= Self.saFloor } }) && pk.allSatisfy({ $0.allSatisfy { $0 <= Self.saFloor } }) {
      link?.invalidate(); link = nil; at = 0
    }
  }

  private func step(_ m: M?, _ now: Double) {
    let dt = at > 0 ? min(0.2, max(0, (now - at) / 1000)) : 0.033
    at = now
    let fallS = calm ? 1.5 : 0.45
    let rise = calm ? 1 - exp(-dt / 0.12) : 1
    let up = { (from: Double, to: Double) -> Double in rise >= 1 ? to : from + (to - from) * rise }
    let fall = ((Self.saTop - Self.saFloor) / fallS) * dt
    for ch in 0..<2 {
      let bands = m.map { ch == 0 ? $0.l : $0.r }
      for i in 0..<Self.nB {
        let raw = bands?[i] ?? -200
        let v = max(Self.saFloor, min(Self.saTop, raw.isFinite ? raw : -200))
        let l = lvl[ch][i]
        lvl[ch][i] = v > l ? up(l, v) : max(v, l - fall)
        if lvl[ch][i] >= pk[ch][i] { pk[ch][i] = lvl[ch][i]; pkAt[ch][i] = now }
        else if now - pkAt[ch][i] > 900 { pk[ch][i] = max(Self.saFloor, pk[ch][i] - ((Self.saTop - Self.saFloor) / 2.2) * dt) }
      }
      let rawP = m.map { ch == 0 ? $0.pl : $0.pr }
      let p = rawP.map { max(Self.lvFloor, min(Self.lvTop, $0.isFinite ? $0 : -200)) } ?? Self.lvFloor
      lv[ch] = p > lv[ch] ? up(lv[ch], p) : max(p, lv[ch] - ((Self.lvTop - Self.lvFloor) / fallS) * dt)
      if lv[ch] >= lvPk[ch] { lvPk[ch] = lv[ch]; lvPkAt[ch] = now }
      else if now - lvPkAt[ch] > 1200 { lvPk[ch] = max(Self.lvFloor, lvPk[ch] - ((Self.lvTop - Self.lvFloor) / 2.5) * dt) }
    }
  }

  private func render() {
    guard saSeg.count == 2, lvSeg.count == 2 else { return }
    CATransaction.begin(); CATransaction.setDisableActions(true)
    let saSpan = Self.saTop - Self.saFloor, lvSpan = Self.lvTop - Self.lvFloor
    for ch in 0..<2 {
      for i in 0..<Self.nB {
        let lit = Int((((lvl[ch][i] - Self.saFloor) / saSpan) * Double(Self.saSegs)).rounded())
        let pSeg = min(Self.saSegs - 1, Int((((pk[ch][i] - Self.saFloor) / saSpan) * Double(Self.saSegs)).rounded()) - 1)
        let was = saLitS[ch][i]
        if lit != was {
          for k in min(lit, was)..<max(lit, was) where k >= 0 && k < Self.saSegs { saSeg[ch][i][k].opacity = k < lit ? 1 : 0.11 }
          saLitS[ch][i] = lit
        }
        let capShow = pSeg >= 0 && pSeg >= lit - 1 ? pSeg : -1
        if capShow != saCapS[ch][i] {
          saCapS[ch][i] = capShow
          let c = saCapL[ch][i]
          if capShow < 0 { c.isHidden = true } else {
            c.isHidden = false
            c.frame.origin.y = saGeo.bottom - CGFloat(capShow + 1) * saGeo.segH + (saGeo.segH - saGeo.segFill) / 2
          }
        }
      }
      let lit = Int((((lv[ch] - Self.lvFloor) / lvSpan) * Double(Self.lvSegs)).rounded())
      let pseg = Int((((lvPk[ch] - Self.lvFloor) / lvSpan) * Double(Self.lvSegs)).rounded()) - 1
      let was = lvLitS[ch]
      if lit != was {
        for k in min(lit, was)..<max(lit, was) where k >= 0 && k < Self.lvSegs { lvSeg[ch][k].opacity = k < lit ? 1 : 0.11 }
        lvLitS[ch] = lit
      }
      let capShow = pseg >= 0 && pseg >= lit - 1 ? min(Self.lvSegs - 1, pseg) : -1
      if capShow != lvCapS[ch] {
        lvCapS[ch] = capShow
        let c = lvCapL[ch]
        if capShow < 0 { c.isHidden = true } else { c.isHidden = false; c.frame.origin.x = lvGeo[ch](CGFloat(capShow)) }
      }
    }
    CATransaction.commit()
  }
}

@objc(VibeHifiManager)
final class VibeHifiManager: RCTViewManager {
  override static func requiresMainQueueSetup() -> Bool { true }
  override func view() -> UIView! { VibeHifiView() }
}

/* ★★★ 12-22 THE SPATIAL OUTPUT'S LEVEL (Stuart's 7098 OBS recording: SPATIAL SOUND ON pinned the output red at 0 dB on DAB).
 *  The speaker fold (and H6, now retired) were +7.4 LU over their input — tuned on a quiet master (Fleetwood Mac, −17.6 LUFS), where it
 *  fitted; a broadcast station near full scale lived in the old per-sample tanh knee, squashed. Stuart: "make it ONE
 *  level — this is where the planned EQ preamp and compressor/limiter will help". So a fixed −7.4 dB: ON is as loud as
 *  OFF on every source (a fair A/B; loudness is the listener's, from the preamp/compressor to come). A stereo-linked
 *  limiter at −1 dBFS (instant, ~120 ms back) is only a SAFETY for the odd summed bass peak — never a level control. */
struct VibeSpatialLimiter {
  private var g: Float = 1
  private static let trim: Float = 0.426580, ceil: Float = 0.891251
  private static let rel: Float = 1 - expf(-1 / (0.12 * 48000))
  mutating func reset() { g = 1 }
  @inline(__always) mutating func run(_ l: Float, _ r: Float, _ ol: inout Float, _ or: inout Float) {
    let a = l * Self.trim, b = r * Self.trim
    let pk = max(abs(a), abs(b))
    let need: Float = pk > Self.ceil ? Self.ceil / pk : 1
    if need < g { g = need } else { g += (1 - g) * Self.rel }
    ol = a * g; or = b * g
  }
}

/* ★★★ 12-22 SPATIAL SOUND FOR HEADPHONES — measured ears in a room (Stuart, the matched-loudness tests: H6 was "the volume
 *  boost"; SADIE B "HOLY FUCK THE BASS SOLO"; "the room is the secret sauce to the width"; Stinkfist "the snare and the
 *  6dB sub boost fuck yes"). The stereo is upmixed to 5.1.2 (VibeUpmix51) and each channel is played through a pair of
 *  filters baked offline (tools/sadie_bake.py) from the SADIE II KU100 head-related impulse responses (University of
 *  York, Apache 2.0): Stuart's X layout — fronts ±75°, centre, rears ±105° opposite the fronts, heights ±40° / 65° up
 *  +5 dB (Stuart 12-22: the snare "could do with a little more height") — each with 13 early reflections of a medium room (3–63 ms, no reverb tail), a fixed tone EQ (minimum phase,
 *  frozen over two songs) and a fixed level (the mids as the stereo's). Then an 80 Hz Linkwitz–Riley split: above it the
 *  two ears, below it ONE centred sub +6 dB. No limiter, no compressor (Stuart: the limiter "is screwing with it").
 *  Uniformly partitioned FFT convolution (512-sample blocks, 8 partitions, vDSP): 512 samples of latency on top of the
 *  upmix's 2048. */

final class VibeSadie {
  private static let B = 512, N = 1024, P = 8, C = 8, log2n: vDSP_Length = 10
  private let up = VibeUpmix51(height: false, top2: true, flat: true)   // ★ 12-22 flat: no V curve (VibeUpmix51.flat)
  private let setup: FFTSetup
  // filter spectra: [c][ear][p] packed split complex, B each, pre-scaled by 1/(4N)
  private var hr: [Float], hi: [Float]
  // per channel: the last N input samples (overlap-save), and its frequency-domain delay line of P spectra
  private var hist: [Float]
  private var fdlR: [Float], fdlI: [Float]
  private var slot = 0
  private var in8 = [Float](), inFill = 0
  private var blk8: [Float]
  private var outQ: [Float]               // stereo interleaved, the processed block waiting to go out
  private var outPos = 0
  private var accR: [Float], accI: [Float], tmp: [Float], tr: [Float], ti: [Float]
  private var up8 = [Float]()
  // the split
  private struct BQ {
    var b0 = 1.0, b1 = 0.0, b2 = 0.0, a1 = 0.0, a2 = 0.0, x1 = 0.0, x2 = 0.0, y1 = 0.0, y2 = 0.0
    mutating func run(_ x: Double) -> Double { let y = b0 * x + b1 * x1 + b2 * x2 - a1 * y1 - a2 * y2; x2 = x1; x1 = x; y2 = y1; y1 = y; return y }
    mutating func clear() { x1 = 0; x2 = 0; y1 = 0; y2 = 0 }
    static func butter2(_ f: Double, hp: Bool) -> BQ {
      let K = tan(Double.pi * f / 48000), n = 1 / (1 + 2.squareRoot() * K + K * K); var q = BQ()
      if hp { q.b0 = n; q.b1 = -2 * n; q.b2 = n } else { q.b0 = K * K * n; q.b1 = 2 * K * K * n; q.b2 = K * K * n }
      q.a1 = 2 * (K * K - 1) * n; q.a2 = (1 - 2.squareRoot() * K + K * K) * n; return q
    }
    /// RBJ low shelf (S = 1) and peaking EQ — as tools/sadie_bake.py's reference
    static func shelf(_ f: Double, _ db: Double) -> BQ {
      let A = pow(10, db / 40), w = 2 * Double.pi * f / 48000, al = sin(w) / 2 * 2.squareRoot(), c = cos(w), r = 2 * A.squareRoot() * al
      let a0 = (A + 1) + (A - 1) * c + r; var q = BQ()
      q.b0 = A * ((A + 1) - (A - 1) * c + r) / a0; q.b1 = 2 * A * ((A - 1) - (A + 1) * c) / a0; q.b2 = A * ((A + 1) - (A - 1) * c - r) / a0
      q.a1 = -2 * ((A - 1) + (A + 1) * c) / a0; q.a2 = ((A + 1) + (A - 1) * c - r) / a0; return q
    }
    static func peak(_ f: Double, _ db: Double, _ Q: Double) -> BQ {
      let A = pow(10, db / 40), w = 2 * Double.pi * f / 48000, al = sin(w) / (2 * Q), c = cos(w), a0 = 1 + al / A; var q = BQ()
      q.b0 = (1 + al * A) / a0; q.b1 = -2 * c / a0; q.b2 = (1 - al * A) / a0; q.a1 = -2 * c / a0; q.a2 = (1 - al / A) / a0; return q
    }
  }
  /* ★★★ 12-23 THE BASS (Stuart, DOLBY-14): the room side above 100 Hz (LR4) with +2 dB at 160 Hz (fills the dip the
   *  crossover left); below 100 Hz a DRY, centred sub straight from the INPUT — no head filters, no room on it (the room's
   *  reflections on the bass were the "ported, wallowy" sound; Apple's "sealed, punch to the face") — LR4, a +10 dB low
   *  shelf at 100 Hz, 2nd-order roll-off below 30 Hz. The dry bass waits 2048 (upmix) + 512 (blocks) + 86 (the speakers'
   *  bass arrives 86 samples into the head filters) so the two halves meet in time. Then one fixed gain: the mids at the
   *  input's level + 2 dB (Stuart: "on the AirPods it's very quiet"). No limiter (radio measured −4.3 dBFS peak).
   *  SMALL room (7 first reflections, ≤ 19 ms): the medium room's late ones (to 63 ms) put an echo on La Femme's rain;
   *  the small one: the sub has "a lovely kick", "everything sounds sharper, more on point" (Stuart 12-23). */
  private static let dryDelay = 2048 + 512 + 86, dryGain = 0.9226, outGain = 1.2350
  private var hpL = [BQ](repeating: .butter2(100, hp: true), count: 2), hpR = [BQ](repeating: .butter2(100, hp: true), count: 2)
  private var pkL = BQ.peak(160, 2, 0.9), pkR = BQ.peak(160, 2, 0.9)
  private var dLP = [BQ](repeating: .butter2(100, hp: false), count: 2), dSh = BQ.shelf(100, 10), dHP = BQ.butter2(30, hp: true)
  private var dRing = [Float](repeating: 0, count: VibeSadie.dryDelay), dPos = 0

  init?() {
    guard let d = Data(base64Encoded: VibeSadie.filtersB64), d.count == VibeSadie.C * 2 * 4096 * 4,
          let s = vDSP_create_fftsetup(VibeSadie.log2n, FFTRadix(kFFTRadix2)) else { return nil }
    setup = s
    let B = Self.B, N = Self.N, P = Self.P, C = Self.C
    let taps: [Float] = d.withUnsafeBytes { Array($0.bindMemory(to: Float.self)) }
    hr = [Float](repeating: 0, count: C * 2 * P * B); hi = hr
    var buf = [Float](repeating: 0, count: N)
    var re = [Float](repeating: 0, count: B), im = re
    let scale = 1 / Float(4 * N)
    for c in 0..<C { for e in 0..<2 { for p in 0..<P {
      for i in 0..<N { buf[i] = 0 }
      for i in 0..<B { buf[i] = taps[(c * 2 + e) * 4096 + p * B + i] * scale }
      Self.fwd(s, &buf, &re, &im)
      let o = ((c * 2 + e) * P + p) * B
      for i in 0..<B { hr[o + i] = re[i]; hi[o + i] = im[i] }
    } } }
    hist = [Float](repeating: 0, count: C * N)
    fdlR = [Float](repeating: 0, count: C * P * B); fdlI = fdlR
    blk8 = [Float](repeating: 0, count: B * C)
    in8 = [Float](repeating: 0, count: B * C)
    outQ = [Float](repeating: 0, count: B * 2)   // ★ primed with one block of silence: the 512-sample latency
    accR = [Float](repeating: 0, count: 2 * B); accI = accR
    tmp = [Float](repeating: 0, count: N); tr = [Float](repeating: 0, count: B); ti = tr
  }
  deinit { vDSP_destroy_fftsetup(setup) }

  private static func fwd(_ s: FFTSetup, _ x: inout [Float], _ re: inout [Float], _ im: inout [Float]) {
    re.withUnsafeMutableBufferPointer { r in im.withUnsafeMutableBufferPointer { i in
      var z = DSPSplitComplex(realp: r.baseAddress!, imagp: i.baseAddress!)
      x.withUnsafeBytes { xb in vDSP_ctoz(xb.bindMemory(to: DSPComplex.self).baseAddress!, 2, &z, 1, vDSP_Length(B)) }
      vDSP_fft_zrip(s, &z, 1, log2n, FFTDirection(kFFTDirection_Forward))
    } }
  }

  func reset() {
    up.reset(); inFill = 0; outPos = 0; slot = 0
    for i in 0..<hist.count { hist[i] = 0 }
    for i in 0..<fdlR.count { fdlR[i] = 0; fdlI[i] = 0 }
    for i in 0..<outQ.count { outQ[i] = 0 }
    for k in 0..<2 { hpL[k].clear(); hpR[k].clear(); dLP[k].clear() }
    pkL.clear(); pkR.clear(); dSh.clear(); dHP.clear(); dPos = 0
    for i in 0..<dRing.count { dRing[i] = 0 }
  }

  /** one block of B frames of 5.1.2 (blk8, interleaved) → B stereo frames into outQ */
  private func block() {
    let B = Self.B, N = Self.N, P = Self.P, C = Self.C
    slot = (slot + P - 1) % P            // the newest spectrum's slot
    for c in 0..<C {
      // overlap-save: shift in the new block, transform the last N samples
      hist.withUnsafeMutableBufferPointer { h in
        let base = h.baseAddress! + c * N
        memmove(base, base + B, B * 4)
        for i in 0..<B { base[B + i] = blk8[i * C + c] }
      }
      for i in 0..<N { tmp[i] = hist[c * N + i] }
      Self.fwd(setup, &tmp, &tr, &ti)
      let o = (c * P + slot) * B
      for i in 0..<B { fdlR[o + i] = tr[i]; fdlI[o + i] = ti[i] }
    }
    for e in 0..<2 {
      var dc: Float = 0, ny: Float = 0
      accR.withUnsafeMutableBufferPointer { ar in accI.withUnsafeMutableBufferPointer { ai in
        var acc = DSPSplitComplex(realp: ar.baseAddress! + e * B, imagp: ai.baseAddress! + e * B)
        vDSP_vclr(acc.realp, 1, vDSP_Length(B)); vDSP_vclr(acc.imagp, 1, vDSP_Length(B))
        fdlR.withUnsafeMutableBufferPointer { xr in fdlI.withUnsafeMutableBufferPointer { xi in
        hr.withUnsafeMutableBufferPointer { fr in hi.withUnsafeMutableBufferPointer { fi in
          for c in 0..<C { for p in 0..<P {
            let xo = (c * P + (slot + p) % P) * B, fo = ((c * 2 + e) * P + p) * B
            dc += xr[xo] * fr[fo]; ny += xi[xo] * fi[fo]         // packed bin 0: DC and Nyquist are real
            var X = DSPSplitComplex(realp: xr.baseAddress! + xo, imagp: xi.baseAddress! + xo)
            var H = DSPSplitComplex(realp: fr.baseAddress! + fo, imagp: fi.baseAddress! + fo)
            vDSP_zvma(&X, 1, &H, 1, &acc, 1, &acc, 1, vDSP_Length(B))
          } }
        } } } }
        acc.realp[0] = dc; acc.imagp[0] = ny
        vDSP_fft_zrip(setup, &acc, 1, Self.log2n, FFTDirection(kFFTDirection_Inverse))
        tmp.withUnsafeMutableBytes { tb in vDSP_ztoc(&acc, 1, tb.bindMemory(to: DSPComplex.self).baseAddress!, 2, vDSP_Length(B)) }
      } }
      for i in 0..<B { outQ[i * 2 + e] = tmp[B + i] }   // the valid half
    }
    // the room side: above 100 Hz, +2 dB at 160 Hz (the dry sub joins it in process())
    for i in 0..<B {
      let tl = pkL.run(hpL[1].run(hpL[0].run(Double(outQ[i * 2])))), tR = pkR.run(hpR[1].run(hpR[0].run(Double(outQ[i * 2 + 1]))))
      outQ[i * 2] = Float(tl * Self.outGain); outQ[i * 2 + 1] = Float(tR * Self.outGain)
    }
  }

  /** frames of stereo in → the same number of frames of stereo out (latency 2048 + 512). */
  func process(l: UnsafePointer<Float>, r: UnsafePointer<Float>, frames: Int, outL: UnsafeMutablePointer<Float>, outR: UnsafeMutablePointer<Float>) {
    if up8.count < frames * 8 { up8 = [Float](repeating: 0, count: frames * 8) }
    up8.withUnsafeMutableBufferPointer { u in up.process(l: l, r: r, frames: frames, dst: u.baseAddress!) }
    let B = Self.B, C = Self.C
    for i in 0..<frames {
      if outPos == B {                    // the queued block is spent: the gathered one is complete — run it
        for k in 0..<(B * C) { blk8[k] = in8[k] }
        block(); outPos = 0; inFill = 0
      }
      let d = Double(dRing[dPos]); dRing[dPos] = (l[i] + r[i]) * 0.5; dPos += 1; if dPos == Self.dryDelay { dPos = 0 }
      let sub = Float(dHP.run(dSh.run(dLP[1].run(dLP[0].run(d)))) * (Self.dryGain * Self.outGain))
      outL[i] = outQ[outPos * 2] + sub; outR[i] = outQ[outPos * 2 + 1] + sub
      for c in 0..<C { in8[inFill * C + c] = up8[i * 8 + c] }
      inFill += 1; outPos += 1
    }
  }
}

// ★★★ 12-22 the SPATIAL SOUND headphone filters (VibeSadie), baked by tools/sadie_bake.py from the SADIE II KU100 HRIRs
// (Copyright 2018, University of York, Apache License 2.0 — derived: combined into virtual-speaker room filters). Stuart's X layout,
// medium room, centre +3 dB, heights +5 dB, frozen EQ + level (re-frozen with the Pro Logic rear fix). [8 ch: L R C LFE Ls Rs Ltm Rtm][2 ears][4096 taps] Float32 little-endian.
extension VibeSadie {
  static let filtersB64 = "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AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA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AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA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AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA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AAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACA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AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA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AAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACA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AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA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AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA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AAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACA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AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAMFFPrQuqy63ozoTuM6scrjm3Yy4XgdwuL/xO7hd3Qq4/Q6ftxmPJTafGQY4vuaBOKq5xThLwwE5UT8mOTPCQzlvzmA5v1puOY4fejmeQ3c57rV4Od7ocTkG23U5eYl0OdHffjnpAYE56HyHOcpgiTm/aY856DmOOR0bjzneUYg5iLGGOfe2fjmcGXs5VEBuOYoRdzlfRIA5d2CPOYprmjlSC605deS7OTRVzDkie9E5sfPUOdOZ0jnwldE5ehnOOf3HzTms3sw5YbbJOa1txTlUzdY5e3oJOvbLNzr1kns61danOsFj2zpXnAc7ZoseO1jJMju1wD47sqtHO/RNSjszCFA7kXlLO6FYUzsPlU47MW1cO92VVTt3yWk7Gd9eO3BHdjuQpGE7mS6CO0lTcTvW7oo7aWVnO6uQgztZY1c7u4GEO59VUjuKbIU7p05IO7W4fDtLDDE7oj9rO8QhIDuXaG87RagbOwXJWTvtQzg7WvhWOyZYKTuHL2A7R/pzOwS9qTt9D4c7jLqTO6x0Jzt5d6E7oXiiO/fYzzuLOX472OqQO4eFQjvTKLg7jip8O2n5ozvEF6U7TVMAPEPV2jtDWlk7gUIqOv6KajuykS87EUSGOr8sgjzmDjI8l2VTO5bVOrw2V9q7hjZOO7XThDy8ehU8nFqSPMmhQj3+OQw9djGEPEsgpzvsu+E82qcMPdCgoTx2qDe7OL2EOZBc+7lHvuw74RE+PJ2qPTyEdpM8g6+sPLeRBT2jUJw8PimGPCExHjvms247L2s/udkFEjtTO3W7Y2q8u4A157sMaSW87bDdu8H6HLxuh9y7TYD/u5Kp5ruModi7WfCnu70/lLtbzrq76uuIu0PemLu4Qom7fRgwu6w1G7s9n6q76zO+u6loy7uJOpa7LWqxuyb1oLsSJa27PvCTu/miYLuUZSy7oZSGu47YWrt7ElS7nV4ou+A3X7t70Tm7Uvw8uzCcBLuZTBK7NQcju/y5GbuIqha7vqr2uiflOrt5qAe7nlIJu3PMgrqRrtO6L260uiEDj7oxnuq5WuRtuL/J4rdTcxw6lVMWOjVEYTqV6Xc6UQ2COuUGkjqjZnQ6SOvsOtNazzrzhwI7SirVOuQVHDuZsRk7zjozOyHFMzs+ET87JWJDO9SPMDsU+yU7lbUUO3EqCzsYawg7cc/ZOpz97zp8CII6iGijOnSSBzpXKo06Oc8kOiA+ezo4xLs5TYETOj6HqTktq1Q50DgcOQL33rg2nAS5Xoy2uTxXc7l7czm5zzRwucTf1rmP1j+651QkubyorbmGgqE5k+A0Oa89/DmsukW5IXkouWKuSLlYEN05zjZkOhdaZTpzs9052ZssuHJmAjm9FPC3jqjcuWQ4OLrCq7a6V7GEuiX6QTq2zTk69efWujxERbus9lS7/jZFumgkyzqmyQw74ovbOlfCzTrd93o7BqW2OykLoTsqLBo7ZBINO12kGzvvQ9g6cM0BOo9IkbmMugq6KsCJur4VkLqxM9G6q/ituqZKi7rW04e6LqWbuqmBlrrxdkq6SMVZutKhdbplYYy6nGpIuoUaX7qr/a66/kfeunfR1LoLVn66wxMlun9Ax7k298O5pl+YuaHmvblbbQa65+YOujrzK7rgShC6/OMqupOMK7o+1jC6J3oZuoYNKLooAyi6013uuaKu+rmZiKu5z6PduRoAabl2tCs3b10SOimCGjrnf7E5R6VGObvSrDlWjmk63P2SOj7zbzpFUfg5ZBj0OXut/jlJc9M52UE5uf3NQ7qKSbA0XDQUOo1NoToRASw7Ac83ul7Vnbvs7o270EWjOFggfzvHwmw7GgY6O+pkTjuDqpQ7Fa2iO+YJkDtqx147Z15JO1DcKzsnXuo67plqOu7yxznrZwA6RL8JOsh3eTksNSS62CiCukrbi7re12O6+XKOuvwysrrYIMK6eQ+3uixTnrr0bKC6DfudujkArrpPE5e6/I+hul/1nLo+iJ268h6Iuopgb7pUDYC6rayHujlAmLpYm3u6zdKAurzTarp1WWu6eNBqugbeZboJ2Wq6eWxfuvkfa7qW3Cy63kQHugdXrLmdcrm5Rqjbud79+7n2X4W51q6xOQxEDzrvgAk6x/iKOVH51TmP+As6hJYWOijkzTktiA86QdIuOl53QzqSN7s5aHLIueZYSbo0QSq6Oj/AuqNdJjngMk87hwzbOhC/N7sdFaG7aEPvujG6tTqbodc6jZ5RO93b+TuUOCM8ncrwO/y9kDv9fZ47GnGzO0NgeTtF2FY6f1iSuuX2z7o7mKq6cJ67uhdj5brR8ry6E1WXuilswLq2Cv+6THILu34C97oqrc+6AuzEujZZ2Lr1/6G6riFauqEvT7oSFYG6lUaUuktmqLrhV9q65TfouhpYxbqGO4S6455FukuT3LnTX3C4qk0CuEggabmhpte5Y3equcKPkLkzbdK5BO4uuqjJN7rTaUG6NfgduiqH37n0WBS699ogugwbG7pS2Ri6JLhCulcHYLpeSWC6HDpBumrYRroIpV+6T1hjussyTbo9SBu6WA8fuu1KIbr8Ph+6sV0lulHiObqXj0W6mV1FukvTT7oBCEq6fmNEumHzJLoRRQu6F0a+udGNV7nrm1a4wbvZOB3zeDkq+cA54QbDOYcBvTkNVpw59j+UOUsKgDlXQVA5aPMmOfkgwDi27oA4/xPFN97/czivJ2Y4oxi5OOQhuTgIJuk4eTYKOf/5yzj+3sI4+/KWOOP7kTgH1ZE3NchXOGK9FDiq0Xs4aRfRN2S1mLfVbzc411JCOKxJzTjR28k4ZDi9OGUDmjjqBrE4eRf2OPZuGjnB1BY5EHUXORSYaDl7cS45W/cLORQsoziCRBI5SBaPOR9bpTk8GpI5tfxuOdGu7Tj+fLY1K0K1uGRhj7n3AP05ToxEOgWjq7moT/a58e3UuIdvY7rx55C6QM2KuVndezp0mcM6JMraOtXfDjvhMyk7TftJOxRCdzvWpZI7OSmDOx1uWTumiT87l5cwO06BHTs+e8E6Gw1aOSSNBLq+AMG5Am0AuopZd7rLm6e6Hs6iulLHl7oPlZq6SMusuoPvu7oVZ7W6praruiTVq7rLiLa6TbKguhu2pboRAbC66We2uoA6v7rqTby6zIu5un/xtLrOCa+6ZxaiuhzolbqrO4O6OXF4ugCzYrrCFUq6ZA85ujiUJrprNRq6yYsYutIqFroNvP65opzxuXWA4blCkde53HjDuZjztLlpXKy5zMiuuX8utbmgeKG51qqcuQJvlbkPxZS5ShOKufnmg7mBM4K521h6uYExh7mD8WO5OeM5udmQ8Lh4iIa4U4CMOI6FbjnuNMo5TKENOrnqLzrfak06ZONNOtaGTDpL20E6sjxDOrhoNjoh3jM6I4knOmh4Hzp4TQI6ITzXOXlEozk0sZ05fPaFOVeFQTm+YwS2GBvNuAD2LLmRbBm5ay9CuT6f6bgFVFe5jUCzuY+097nEfN25iNfPuYVIurnrLu65ZwDuuSijDbpblvC5P2mWuaolXDkJ2bU5t1vnOVuYKDmVkKi4f0bOuXuBJzrgCZI6l7Z5OsJAQLrQbX66tQf8uJrRZzqSrJK5JFrbucAjYrkMLH46Pmp7OpLevLr4QjC7dPAJuyf+VLugz0y4+pEgPL9ecDvv40O7bHyCvH6jO7yhiRc8H6xTPI/wGjvgQZI7e43FPERBwDzsWZo70VLourAmJzusn6E68P/8OeiyR7s6IK275gkUuycx+DmT1dm6+qqhu/nMdLthRIi7W6ODu82KmbthQk+7ez+cujCZnLqYtX67xQ+Mu7Xm6rqc67K6T1XXupjIbbuaZ1+7ffBKu5uaG7sh1iS7FfUbu90BALuW+a+6hoNqukbQmrqW1YW6GITLuRocATkjtmO47ak0ugIcVLpQ1y66htTaublNg7qDuJa63PiPurUWcLoLFG+6o2FouhBELbqZsUO6vCIguh3+Q7rstk66jzxnurPARbqm5B26g8wLusmb6bkh6ie6sVcAutu99bnHBp+5yTcLulbODbqfdwe6pRgIug3fv7np4Iy5QfiaOP+vDTlCeMM5svjjOV4VBzolAf45RlIJOmONJzqlSRw6aU8uOhevEDrQKRA6vFbYOQnC1Tl75rs5H0uNOQZZgTl52+M41lj5ODe34TWjsHs4qXmxuBtYjrgwtZO3yHjUtqrWJrjYYgi5oYTDuC3sS7kj6kG5VINwuYtQK7kchU65A9aHufgScblOPpG5n51+uanmrLkVzIq5UIO2uf2Mx7kf9eO5cMrXuXYQubk1/sq5prHEuaTX6bm9vdi5A6DtuWMV27n7HNC5/tDGuZzcsLnO2M25VAysuc3/oLmAci25fWsRub98jrg7CYG4alTZuPsSIrlGd2y5bfJ1uVtjqLkh7Ke5vBa3uWlfrrn+Qb+5KvTquSq7+bnN7BK6SdMJuhyWAroLfrG5x1yeuY38erk/Mni5hHJ4uSeUTrm0lTK5Ti/guDayBrmJ9ay41absuNdVwLjDSQ65TOYzuTVMPLmNTDW53gwBuX8yIrkQnPy44VupuBP+i7U6k0I3qknYt9/LFrfBAE+4RQu2tuvPqLfZj6c4wMyeNgAykrirWyG5ybGtuEpe27cqquo1Q36SN60Se7eUYRe5BDAHudFDmjdbYm45XOGCOUuF2Dkd2XE5iSV4OHCRBbnMMQ06Vf5zOv4qgDqm1ao47CJEuQ4hobj0rRo6QIAcOqSDDDrJbI442yCwOZMF5DlQtEW4JqZKunUyVrqtyJC6eDiKupQ8WjuPEJo7FA9Zul4oKLxykLq7m96ZO0+qnTvx36M75PmyOzE6gzvf/Lc7xejmO9N4xjutJaY7J5S+O4tRgTufJxQ7FACquccCa7vPR3q72XEEu7aEEbu2Xla7H1hduywDYrvEvh+7gFmeuuXchbpDKtW6xivSujAr2rpEB7W6q/iMuvPydboXr4a6a86ausRyq7o9Nrq6+lupuilRu7o7YMG6aT/SuniRwLpM48e64NfSus1jpLqsE2e6kevwuTEAI7qgQA66pYwmuvqtCLp25/a5Rq/VuUrDFLqg6BK6CIH7uaI29bk4VrO5XvWmuV1NcLmaUOm4BoKruHdKNbe/mLk4kjGUOZMvqzmxws05h1rHOejI8jmbCQs6XhcCOpUL9jm9gdc55Vq9Of2uOznazd84WUKutrOMcrgvuzm5RU1xuQS+hbnYcqW5UwN4uaj4PrnhzeO4aDAOuVvm8bgFOQe5ZlUHuTtK6LiQX924guCyuDieSbnwi1W5joGNuVX3irnPZLy5JyW6uQanurkv/9W5fqXmuW4bzLlp4LC525+SuZg1trh7X9I4aiy0ONPFnzj1ICQ37dVgOTcQgDllBp45gYWdOd3tpDkkCpG4SFuJuF+gGrihGwE53YrbOZREkTlct145LE2UOI0qgLkaVKS5s8YyugGn77pROyM7kERGO0I38rrYxx+6XBiFOTDaobv2a/i6gvWNOz613TuUJ8M7oMXJO6hRujuFNpA7noKOO2/fhTm4JAG6m63fuVQ78zc9DQC7hO0Bu3wjA7tY8fS6XzzaucjGP7prDDu6V5i2umjEiLr9E7u6soc2uo8SS7pQnBO6cO9ouiASibp9tlG6lRJLukJf/bnJNIi6IL9Uusv4o7rD3oG6LvCSuqUhS7ptXDu6GtApus3ZRLoJY1C6Q7n9uQTwBbq+Z+W4wutFuYRCprhz3nC55nIXuXEfZLhw39i310ahOIEUFLgKkVk4suIUuRCyJLmpcRO5BclBNixxzjh+v4s4PNVhObkhGjnzKmo5XLQCOde6UDn4Gxk5kjGjOPYhVDhN45e4/v+CuLo7Ubky3de4ass6uc3dE7kwg1K5Uk5KubZuRLn163G5nakWuUj4VLmRbPe44UdNuR9vErnAuGi5bPSOuWQmprkS3cK5P5+uuQFi27n1oL+5/LzduTSx2bkNRf25IeLtufkA3LkA8Nu5ucChuTgwobld/li5yp5TuZgen7in4ri4t1SWuDM7tbhb2RO5KYPouAaZDbnJ3ZK4iGP6uJJtdbh3/7O41zSKuHAwhbh0Hvq41FbouIMzGrnBGpe4DnbJuAAXhrjUAQS5exEYuep+67jQi5a4yyG7t1ofqrhV70i4KDmSuAa4CLhBQ6S4ywjPuLE+BbkFbxe5JG2zuER2zLjCQIi4Ofz1uNte5bhABC65jOczue28K7ktyi25914buUTjQrkwOSu5BTRhuWomT7k2nHK5jspwuZROe7mJ83u5O/9Xuf2ubrne5025G99suW9dSLnoR1i5eFRDuWvVPrn+TEG5sYQxuT1RT7mMxzi5MV9cuSkFQ7kIv1O5S9Q2uRdyKLmWmh654rUDufqLBrmspq+4UVDLuEzfhLhZC5a4PR8+uDubNbhIgjm44iQGuA2cUbiYZ9C35uo6uDGgZbfOpsq3+yrftjzTObed4mC3uqyvtYR4n7dwCGG26h0BuIIcPrf9B/q3Hju8t07VB7gMVRm4ax/nt8VUNrg43LC3iP4NuCA4grdz1xa4ZErot+JS87eYaM+3y428t9KSWLitmle4aT+puENco7iahe+4jFkEuWdnD7lZLAC5PEPUuK5J3LjaG5m4ybd8uPTN1LdE0f23lJ/Qt0GxK7j4YS+4e/MkuLSLabir+Vq4DZekuN1LoLhOE824FHu+uMTLz7h1jM24RHTJuCJ43Lgah7a4S7+9uLXxhLiAF364QTIruO6RQbhJk0m4JnQ9uB9bXLgMPTC4c19puBmNRriqeYe4TROAuJdglLiQ+5q46J6buKAcrLhC0Zm4hBixuJD9n7jzeMK4zkO/uBc30LhEJs24obPOuNab5ri4h+O4U6f4uL+827ghNeC48DrAuG2DxrgyGMG4pP++uLuNxLhFJLW4XX3HuBlrvLgxOOG4FpzcuEsg7rgjeuu48wvxuEXs+LiJweG4RWXguOD3vLiDsc648c7IuCUD2rh2bMS41t+guB/HibgjcHG47nKbuIvAnrjqyqe4liFmuKVQKrgsIQK4/u8UuI5SPLgq2DW4aEFGuB/yC7jvFg24MikEuKCJPbjaHRi43R2qt/82YrdCzf62hmQ+t9A+C7cezwC3+j+9NzChLDiIb3k44WCTOF1JpDgtyrg4FNrJOCbN6zjdu+Q4PXHsOBa5zji4Jb44bFueOMxVezjbrVU4x+I0OM1CPTikafw3J0bgN7Y2aDcl+Hw3GXeINyOMlTe9m5E37YgcN3QIiDe435U3D3b9N4WbATinEzg4joVXOB+sbDiSD4w4xVKMOIpoljh9N5k4x06oOHAplThIHoc4RPZSOJKZIDjIxfw3In68N5OCvDewKqc3cjr0Nx+Z9Te/XSA4FXktOE1vRjhgfFQ469xPOC/LWjhx4kQ4uBpPOEgwLDieSzE4U3chOM7tGjhZrgs4a2fvN3TuATgCJOs3EV0QODaOCDjBNCE4pXImOOdPNzh4NzY4u4kiOP4RGjiaXfU3/C3xN7pysDfbY7Q3xC9hN203qzZRWe22zP+it3Qo4rfY6Ru42kknuHQZUrjHLl24IliBuMQYibjX4ZC41suUuNsrlLgzBp+4haOcuAlopriFvp24oxaguDZ6lrjI+5O4tHKOuDSaf7hDoWy4e1JHuDvsUrgrrUu45kdduEVaTLjGRTK4grwMuDJp5LeTz/63Ofr8tyi5FLhXAve3kpjbt/Ipqbf/C7W36SDtt9wWE7gvchu4LKIMuAmrLrhBOiK45fUYuHL8ErhaIg24Xu3Nt4EfzLesjfW3zQurtwCwXrcs+rY1T66VNx6iHzirqkA4fs5fOLq+aDgSc1Y4pr5OOFhoLzhy8ik4u2MOOJtICzgcjt43XAvBN1w/qDfG9503XZ3WN/sW3zfrJ/43OwLNN5Y4xzeZ26Q3/aqqN+gXtDcyNp435LGaN0aDSjeD7D03jW6MNpCT+TXGi5K2GtQHt8TFRbc2yYe3Je+Rt/vVvLfLzLC307bOt6Y1xrevedO3hPa1t/LypLcrK6W3X4WYt6pir7c0sJm38jqot5QjhLemhYu3F3yBtyMDj7csfZu3nmiMtzzhnLc7JYK3J5aYtwk6ibdMzp63JHyKtycqfbfP1nS3ztJUt2gCcbeXth23gFsPty9bWbZUG562SXqNtgj4rbZvXqq2nlKqtYrGebQlOk82dDPqtSkBFbZcxdy2XNG4tq9aY7YGgFS1y5Y7NhJIjDbdOi83h9w1N57GdDdIslU3SCmCNw17lTfHSao3SCHIN58S0TffMeQ3YUuzN3qxuDc3dao375yzN8tTozcUC583EWapN6qkmTcpB6M3X+NgN8KLOzcsG8c2OVe0NuMJwzW0QD+2MbNOtmmvcLYmQ9O18Hn+tmrD6bbYksi2qkMVNS2cCTbpP/M1zqtLNninmTa/Azw3sxNON3v8kDeSoZQ3EzmtN48Qpjd6zJ83TKGTN5WxZTfsh2Y3qOhKNz9FhTe6Ilo3g8dMN4eoKzeTXCo3WPUdN/7Z2Davnt02fftcNt6lyjbvosk2ag4XN69WFTfETSk3o2dBNwMLPDcitW43HHRvN7PNlDd/E4M3guSDN2KbaTfmLWg3OyRmN9NGOTeYDSo3hPPDNnP07jY+ics20boUNycqHTfrMSc3seIeN3Av8zam1wU3iBqrNptmqjagVmI10CNTtcfAs7aBrQy3DbYut811YrdkZnG3FEKWt/uIjLemvpq3mIaLt685j7ewUIe3tTt7tzNue7eLC1G3z7Nbt86NL7cpY0G346Yft0IaIreJ2g+33bXxtktR8bYg4Jy2/aqctkOs5LViGxu29HPHs7itUzW/cTI21tGNNuJRoTbXY+02cj3wNu5dLDcJXSQ3AKZIN86zTTeuJ2k3VhiEN6/wkDcKRq03wMu1N8k22DfJsOY3mnIFOFtcCzjzoxU4vSAeOHfzIDg0fSc4XQolODTmMTiuRTA4nQc0ODdNLDgJ1yk4tF0lOKWCGTiwwxM4+EMHOHlnBzgKaPQ32FvoN6Oqzjf9Pb43FhuoN5O7iDc10nk3yk5mN8tphDc6x3A3fFR5N0IegjeGKJ83E/qyN3bztjdYfL43YoeyN3cwvTf7y643rVqnN8GPkjeI0Yw3erOLNzyeiDeLFJI3giqUN8jrqje2gK03qMS9N0bGwjchx803N0zON0HmxzdkMsw3CKq+N3kNuDe22po3zFuLN/Z4cDeTuXI3M7p0N+FnWjdM10I3z90eN2YWLDdo8iM3vSIvN5M+EjcJY/o28pfhNjPI7jbJCxQ3Z1UTNzO5EjcfQ8c2Ny3ONrMl+jY/QjA3ezRHN6HvOzcrlCg32j8DN8NNETd+Ax43kt1HN0m/QTdq8Ck3edMUN2BkEDeW9R83PwQhN/26Mzfs0RM3IcMDNwhP+zbu0wc3FbMGN8M2AjejNfc2nTKvNo53lzZyvFI2REVJNiVVLzYS+lw2FKiCNvQ8mja+vdA2vSICNw5kMjcpIUk3LhpmN4B/eTew3Y03Ns2bN02lozdA+aw3is2uN8FjtjdOG7I3ELi0N4EMszcjE7g3R266N/XgvzfHp8o3tmnIN9cnwjcFCrY3MaO5N8/juTfyjrw3+Yy/Nw8swjcn88U314vCNwRgwTec7rc393q1N98ysDei5683MySzN25ntDc+n7U3q0+zNyX2tDeCX7I3bYS2N/k0tjeuAbk3d6W8N/alvjcjNLs38GGxN6pTrDeoa6Y3doumN0wqoTfrHpo36ZiON9pdgzcdgnE3R/NRN9HxNTf5aBQ34nLyNrFgqjajVHM2nsgvNvdtADYDTtk1fUW2NYaw0TXHytQ1XZ0INtkoDjZUzgA2x8GjNX3JUDRjLyG1p8iYtfAQmbXq36K1SU/XtWGuJ7b3p0y2Qrortmb0sLX1FV6zPmcYNREpWTU+eoI15yugNT3cvDWj3sA1z96WNWDZETWHdTu0Ff15tJ6db7RVfBG1FDqztaE4CbbCLB22rbD6tVT5MbWCM++zxZeDtH9TNbWJG3+1BGxntFJNpDUydjE2BH6KNigEsza0i6M2OqCSNtNjnzZxyqM2PsmjNiKZwjaXk8g22+21Nnr4rTY+aaU2WdOBNlXXNja5NB02ZTnmNU/c9TVhCf01LXYhNkJcSTZynmI2Ql9oNu6iWDaPMHM2utVrNvDAfjaXO4E2pGJ+NvqIVTYyvAI2nc2zNfj3kDUOBJY1xEUDNViNdDRXY6izslWKMjFLCbO7FFU0VHjUNbmVRDYfNpU2vw65NhAe5jbj+QM3gQ4eN0nVMTfp6jQ3P+84NyEIQTecck8375lPN1TlTzfVQ0c31IFMN8AOUjeTvVc3nWhfN5gqYTfDfWY37VZiN8k9bDf2MXM3I+x9NzfofDfQI3I3w9xrN/v8Yzd2yWk3sZpmN35XaDftC143/O1WN7ifTjdnRkQ3tAVEN0zXQTeCBko3URtEN9FDRDcvREE3kHVENyCaQje0gDc37tYvN5KGJDeDSSg3re0fNxUzGTe/tQY3HprsNj5axDbMPpo2KlJ1Nq3KKDaAIx026gHiNVhK+jWQ5eQ166/0NSpt2zXpa/E1ue0vNnKWSjZ09Yo2phuXNghitDaRFb42EIfXNp6f5DbP8u02nYcCN5hEBDfRnRA3VG8RN+0mJDeMNyw3Ywo2N+9HOjdZbj438RRLN1q1SzdGCVc3zpNQN/RPTzcXcEM3m708N/aYMDcs3B83QH4VN0yVBDczcwA3gdznNgxa7DafwOA2HM3jNmE76zaBgfc2zfcAN2a9/DbW9Qs3l5UPN6xIHDdg/Bw3t9cnN0sJLjdfjTI3a203NzMFMze8jzo3yrYyNwCYMze1TyY3ktwoN8DLKzc9ZCw3DzktN6KgIzcJhig3dbYfN6NwJTdCgCA3kNofN7YpFje6jQs3BzoKNxK1/zZKDwA30NnpNiHp8DbFgeM2UuTuNrvs+TaragM3FycMNxwdDDflmxg31aEaN0EgKzesHy43ydw2N0tqODdX7Ds3qgFDNxuRQjeEMEw39zNINyLSUDdSXUw3FihQN8pgSje7v0Y3cB9FNxZ1Oze1bTs3NhUwNxoiNTcRyyw3xlMvN/GLKTfZeyQ3Fc4gN0vVFzdfCh43HjQYN42AITdd9B03ZmYkN1qJJTeGYys37sc0N0LSNTeoqD03P/Q0N9tbOTcFxjM3EOs3NxeCMDeediY3OSIbN2+wCTdO4wI3klvlNjNM4zaMosc2WenCNvObszbD86s2HqWhNsmCjTYqhY82mvKCNvDJlzbXV5Y2BHezNjyTxTZjMNo2tWrmNn5e6DYnhPw2gzsBNza7GDc/yyI3R+AvNxHsMDcHdTg3+ik3NxcWKTdAXSM36+kYN3aZIjdDDRs3kNkYN2CdCjdEKgY3bJIKN0M9DDcIxBI3XBwQN+kzHTfGURw30yUkN4WWHjc3Ihw3ddQXN9ZgDzcnlAs3p7X3NtZR8zZo3dk2j8vdNi0byDb8db02O5SvNnThoza6mbI2H42tNua0xjYmBcc2MmnbNsTL2zZhoek29FP5NlhIBTdDUBQ30+cMN8aaEzeBVxQ3z9UdN7S3HzeB0yE3bJsjN6ZyHjd+EB037dgWNyXXGzfD6hM3XpITN6vKCTfZRQg3xEoLN1vjDze21xc3jjMNNwuMDTfv2wI34SUFN4ja/TbhJ/o2LknwNrJn3TZUCN82dxrONlwR3zaQm9g27KbnNpWu3jYbteE2RnroNhqc5Tar2fE20vDkNuGw8jaMWOI2ZjrmNiUM2jZTqtY2mpjSNumexTbz/so21Iy6NrEhwjZ7mLA2WWmxNlVtnzbT/Jc270mRNg1bgzawq4U212NpNjXldTZEcVI2KapeNkAuRDZjFDw2po04Nu48KzbacTc2P7AZNhQlLDYVbws2OTIQNsWX4TXqics1wr3DNV6BtjXONOc1tufaNfAaGzYrAR823FBFNtaJRDbk/lA29mNWNqVmUzbaqV82uWdANmVaRzYKPic2R3YyNuSvHDb7GhU2QN8DNklz2TUoLco1XxWLNRP6ljW27yI1ur+DNfXwdDVMcqI1hxXQNfLd9TX9vhg2U/MbNlJbTja9sE82X4ByNgvwbjY5w3M2sZ1kNlmgUDbBGVM2ZTQ4Njj/QTbwriQ2G+kwNjblJTaB4TA2qYgtNgj3Ija9DiY2FNsSNp4KJjb8kxc2VSAqNgm2FjZEghM2jXQANvXx4jWwgfM1jcHeNbNiADauqNc12cf2NW8l2jUOl/I1Hj/zNSEw/jW4ExI2SzILNuaWHzavRho2MDA6NuPYNTbt/0E2Zzk8NoTOQDbkkFQ2paRTNgzEbTaKlWE2cftkNui5PTYB/i82vycbNuKYGjbGvyU2dTgONgSpBjZRQ8g109XLNc8wjzXC5pE1Sl6FNZ4edjU0RV41+Y4nNaqCgDVqOV81yniUNdrxfTXBkJQ1Q+eKNXNXqDWVttU1x2XgNfsfBjbRA/Y1mW8INgK99DX70ww2vS0KNpuDDjZskBA2yYv+Nb2o+jWXssU1Z4XZNTRxujX/hco148eiNTLUhDXtuEc1j+PiNE9rFjUsQrM099LtNOx7uDMyQTs0FSNfM3q3CDTnBYI0gv1jNKIO+TSN2rY0ad4XNS2ksDSfb+40lKaCNKaUMzS6k20z8WC5s+DxyTMtT46y06F6NEpHrjBN20w0QA1PNGs5uDQeCuQ0Q2vdNIfUITUpTfU0bP4nNc5y5jSrwyE1O7MHNTJlGDWJEQ41/6DrNFlEDjXb9ps0KbrQNHhrPDRX38I0MJajNE2i6zTdSAQ1N7AINUGcQjWFWTc1gHx/NU3nYzUWF4w1AWeGNVWumTVqNp81C/yfNffLrzU4Cpk1W3ejNYGMgDVbGIw1iOx2NRScgTVzVFw13tsrNcazKDXI//Y0ty0aNdgluTToPM006lkHNDVbxjPNDjCzHxhNtNX3lbQW+xK1bhwItWDTQbXskiW1TQJItfceK7UQ/Ti13O9AtToKIrXcTCW12la4tE7YvLQfpeGzEH9HtFkCV7Ouk5Sytsc6M/3gFDQrtoAzUl9CNMwanbO89QO0aY3BtOngx7RLOQS1+OsJtbyqAbVy6EG1DWhJtTCjbrXfe1+1R2iKtRqKZrWiZ0+1mxpBtSFB97S9R9ezWiCeNF81CzR+NzM0CDkNs8ZAaTL0rR20P8rms3aYEDP/YEkzxOBINKOVyTOpYO001r0ZNYYMTzUNGTA1XwVANV+AVTX8HDk1m3g6NQ7WBTVyaBw1L7rKNKyDuDSJHAU0NU9xMpn9HrSCzt60rg8atUV1c7U7DIO1A4antUlgqbVAPcG1cdXFtRRjzbXOk9i1FvPNtRV40rX3yLq1t9TGta8AtrWKQrq1fxertQSDnrW/jJa1UQ+FtZFqj7Wwcnm1vo6HtSwcaLVpI3+1JhlytSiIc7XTPH215SpptZOyfLXzslO1zqlntRkhR7U2PGC1kf9RtTemS7WQSk+10ZlItdZbcbWm2mK1nGx/tTVYXLWiTG21NBNhtYLmYrX4Qlu17QhEtRtEVbXr8S61MCs1tYOz9LTdBNu0PsOBtMFXULTSVEy0GetKtLi7qrRmz4C0jCSztIHMabTuKaa09OmrtCOP9bRHrBG1ehQWtUoLP7XIfzW1kPtVtRauN7UzQ0y1WKk2tYZcNrU7FTG1/K0jtaP8P7W7+i61LutPtZA/N7UaUFK1uJxXtbClebWW9Ii1kAqMtTHTmrW9JY61YnWUtfVthLUqBI+1QHSCtfKQeLULzV+1Rdw+tYT6QLWOWye1k7M9tQ1aHLXsXCe1itMPtfGMHLUoFCO1cokftUaEObXDdSi1wM9DteDpQrWvIXe11QF4tfmVhbU5pny1qU9TtZaUSbWwsyG1dR8gtQqB2bQZxci0k1BltOnYZLSRK3O028JTtHYsQrRsKw6zX3Kzs6ir9bEnvsCzzbs1s+fyxLNs6MCz9CL1sqvMjbMIBVWzT5M3tGSgCbQGmo+0XeShtE6517Rr7u20a5QItWhhNLXwnz+1XyhntSfmYrVHKYi1pQGLtVPRkrXm0I610d+KtQTRk7UIJYu1iDSUtWZbi7Xerpi1iYGSteKJmLVY3Zu1HUectRemorVKaZi1BmmgtXMelLV3EJ61662WtQC6lrUrxpK1mImMtfAXj7WY74G1XI+FtahVZ7W622O1n+hFtZUAQbX0hjO1QjQstVvENrVTJii1aWg4tfRrLLVgUkK1i3c0tSiHOLUJyju1mgZItWRUWLWEcD21zcY8tTQJJ7Wj6zG1OxYbtXl5ELWiYeW0Tq+rtMs6xbQd67q0BFXatIIPlLR7jqu0V9a4tCUn5LT1Y920dRS3tF+V6bSIL/20SnkZtYf/D7W6USy1ZrM9tcEBQ7UjfTu1edg3tchrWbXVe1m1U4xZtV9nQrWo1VC1+ttTtbxuX7W74Wa13oRntYJPfrVEpHu15K6FtZBMeLVzsn+1/xV3tQOZbbU4rmK1vZ9Tte+wYLWNcku1NvJGtQ34KbViODW1y4cwtRvMFbVZQyK1Rr3/tJhk6bRITNi0grjJtFDaJ7UytUe1pVortZk3H7XPAR61OOgHtYzhMrTiO7WzfqwbtM4eXbM82ACzdYNTsEzTdzGk8TozTqy+MoPXjTM9eAU0PckYNN1HHzTKN8szwSF6M9fBu7J91oKzpl/zs5F22rPkLQK0EcpDtFQWXLTy2Xi0cOxwtDy3hrSDHYG0kC6ItPhok7SoS560ukGstOSfy7Rtyfm0IlAKtdJSHbVd1y61QLpDtesfT7X9vlW1avZUtatYU7Wm4VG1CAxItQk3QbXPpDS1vKEttbIXIrWRfBi1B/IOtVHQCbVw2gS1/vn+tDsEAbU+mf20RuYBtY8hArVUPQO1TzUBtexaAbW88wC1Awv4tBtS97Sea/m0/YAFtednCbX7EQe1leoEtbkSBbU8UPq0dbDetAnZ2rTmkuG0K8PitKySzLQn5My0N0PgtDEDArX8Cwm10McRta9nHrVsSye1ct0otfxrKbXzWDG1r6IotbftILXabRa10goYta/HDbX52gC1GDvntGLh3LTLd+K0kAXbtLbX7LSB5vq0LrsPtfXzGrW2QjC1LQ5GtS/lV7VilWe1dWxvtZs8erXLDXu1B518tZ8meLUwqXm1yix4tQWJeLVF+Xq1b5F+tSpChLWLc4e1GJOLtf0PibW1WYe1s+aDteISg7W24IG1IZh9tVLUebVFNW21JkJptZtWXrXaMl61gU1XtXd6U7UKkFG1Jo9PtdofV7UJXlS1IfpbtRHTVbU9EVm1FjhUtb6VTrWfOUq1IDlAtTHdQLW2RjW16GI3tVbKMrWYRTq12rc9tfLxQLXMGEW1wRJCtfC2QrX1EDW1Vcw1tRJoMbVhRza1KK4ytVo+KrXVuhq1FrwNtaBNFbVhzhK16AYStSM9BbVv3Au1OowOtT/bF7WYghu1pHUYtc35HbVKkRS1p64YtcY1D7UNmRm1FlcYtRxYFrVH7BK1IUUPtWyXHLWE5RW1aa0etXBOGLWcOyG1gx4htZO4IbX3vCK1BbcZtfUQH7XtShW1neQatapyDLU9owi1fvn9tMfZ87SEdfG03DXktJ5377QVmti0s6nmtBkO07SRu9i0E9LKtJIKwbTHi8C0rNbBtC3H3rRLl7i00MfGtGkuuLS2I7G0eMiXtBAhorSIlPS0mM/XtLXYx7R3ori0ZiyRtKfgUrTpWyu0CKPps/AkPbOiwqoxk/utMyvi+TNSB/wzhpfPM2VvpTM6hocxOhrvsoe8arM348ez4wIBtIrKLbREBj+0DqNZtNB1UrS65G+0ToF3tGMfhLRDdpK0OP2ctEwsr7Q1jrO0pN7ItElcz7Tb+OC0VQ/ftBIP4LSq+tu0d1jTtCax1bR0Zsq0M1TRtLYbw7TUVse0OSe7tMJfubRItre0RxGztJicu7S1XLe09AjItJ87wbS0k9C0c/XKtEn7zrS+1My0uizCtCwUxLQkm7C0PBG2tPRpp7S6IbO0IkqutIBYs7S6Arq0t2G6tGdFx7RLV7y0VxfFtFQOtLRgNri0iwSwtH6zsbRlcq602+yetEdAnrRfsIq08HyMtAD5fbRk/Ie0D7N1tIgxa7QLHGm0hRVutEIyhbRxV3e00EGEtC1MbbSoJIW0t2R8tAfbf7T1RXm0/TJ1tOtHhrSlFmq0OPWBtEoHbrQHpIS0cxB0tOTXeLRhIoG0F6B2tN7PgrSfSVm0J51utIDKUbRc2WW0OvZWtNaGT7QscUu0IkU5tOLGUbSznjS0C4NRtDOxN7Tg1Ei0UzA7tLF9MLQodya09AwHtE3EEbT+5t+zNCLmsy7otrM/9Pyzi/NVsuvduq06n5+zmtNusrGborOTuwm0buAitGkPsLO84Dyz1lrSMdXnwTOi6ukzAiMtNBrkMTQcqS40Wi8dNEqaHjT3sQw0/JrZM5HB2TM2vKwziNOoM1vnsjOdTbUzQYeyMya8qDPv+ZozcjeLMw2+gDPuF28zal5bMx/pNzPrwxgzUngBMyiZ7zLCk9wyDESxMro+mjI3BVAyFL0AMlHSqDHGAywxSrRSMYfnB7Cb36WxxnEBsrTpJLJz8S+ykOAOslz307FKl6SxjrKOseGMTbHzh0KwtmTMMFSfVjH5IYcxq6KQMagdGzHP/jmw2MU3sR8GgLEUJrOxWoXJsa/9w7EY38SxcCLYsToi4bHDfdGxB9vYsUZm67EplgWyoScZskDMOLJ95FOyOKdnspKVfLL2EoyyEEWYspO6n7L4oKuy7+2zstEAvLKgOL6yjyq/ssTgvLIj1rOyuJCvsoRUq7Le6aqyc/+lsm2yn7LWiZqy+q+Vsp2dkrKToZOyFTaVsiVgkbLLJpCyRyCNsr7ii7IVZoeyUAyBsqbrabKMo0uyFU0zsi27E7LkCQKyE6fjsaBqzrG626+xfM2YsaL5cbHkUgGxAMWHsM076C+WLZQwcLnOMGmi6zDLmgYxVK8tMaFJNjF1jVIxohBAMeHeKzEjFyMx+sA2Mel2TzHPR2ExZKGLMVjHpTH39bkxb5m9MfQ+vTHnoKwxA2GdMcPunjGriKAxBqWhMRLIlzGiWIwxQAhwMfssRzHR+jYxvbEpMS8tIjEW/hwx98AWMTtdBTHxytcwBc2mMGryVTCWCtEvR4UvL/JnkS6n6vAt9ZRHLcpWpSyp+AgsCfFiKykBvCqAvxsqogaBKfLG1ShJGTEoo7aSJzAV8yZZYEkmXdOmJfAzCiVm+2Qk5rG9I/8lHSOfL4IiArPXIeywMiFWCJQgtET1H94vSx9bU6geDHILHnYKZx2IZr8ct48eHEdbgxt/o9kaOkw0GhJdlRlBefcYjgNNGM3WqRcEswwXQx5pFhcfwRWv/B8VoYmEFHOY2xM76zUT37SWEuGy+RFy204Rul2rEN/2DRDYNmsPnNvCDu9sIQ6yuoUN55HdDPeNNwzDD5gLoPH7CpW3UAos6KwJpD0PCUBUbQggnMQHgOAiB4Puhgboj98FdjQ5BcVtmQSKNf4DAJhSAyp2rgJZhxAChnZvAa1gxgCzK1IARgkiACgZDgD21gUAPGsCAH8AAQA+agAAAiwAADsSAACNBwAAIQMAAEwBAACJAAAAOQAAABgAAAAKAAAABAAAAAIAAAABAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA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AwAAgAEAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACAAAAAgAAAAIAAAACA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AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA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AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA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AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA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CcuwORWt6jn2beo567sPOXsQoTgpfiE6N2ySOlqZUTr91cU5UFe2OJB6g7mtppQ5PJR+OjdviTqSjMQ543CFOF67TzjXVh062L0SOdq8jrrarp26jr6dOkMEgDrVwjw78JKQO2+tobuguxG83fxSu6CxuztgMiY8egL8O9iybjskaRc7sT9nO2FCUjvO+yY7/UjYOvQVUDrIfo666mT9uvR587qZqze6OQwSuXTeHrqaz8u6UO0au6N3ArsK99i6f14WupSLB7rXlSS6cR6kurUiorqNv2q60YIGutGHuLnjYzq60Z5pulO7pLq4OrG67oOwut1cjLoRGJq6lIqyuvMws7p145G6dRdKujALJLpapxW6dAdAupSeX7rZXG+6eRdIunquD7oDGf25mAIEuj4eKLpYl0S6r3A3ugmQCLquWaG5mMsbuRUsFDimHEK4QlS0NwhdnzjNrFQ5dZGYOTvvvDksqsk50y2eOakOoTkLrlw5xjCCOQskIjnpcgc5sZ7gOJUa4zia0MI436mBOIUfHTnkzr84FBRbOERghLcyuVY4FVboOEEv3zhIIPg46Odmtq0UFjdqul+4SJw+OE89a7eGEp23RASauKBTl7gg4l64oQIwuPCyATiIu3K47n++uBAZZ7mn7xC5OFhwuEn1OTc8zas44jABOT5c0DiYP0K4LTkDOTYu5DlAnhc68RfYOU7aYznqNn446q/htn1cpTnCOwk6nxMHOkiLajkw1/U4136lOVmApDm1K/O4GcQiuhOZJjn9Dws6Vvl0OuznDTsnurc5nmBqu6f4frvymhu6m1VqO7PTkTvtskc7O2UmO7ylMTvsUEg7bx85O6k1HDtzd986pz2iOkc4UjrAgYg30HLBuVV6gLmV4YK5z/9NuRC/u7mfiSm6sWWJupFRb7rnria6x5MTukNLO7qs+lK6PAo4upCJILrzJPG5zB/quQb3urkkqQu6NUcnunzVRLqo9jq6yaUpuiGSL7o42SW6xFNWuiDNWrrtsGy6bhUkugpu+7lZW6W5PjuluZmg2bnxWsW5Lx20uZVXe7mhr7W58TmoucXitLlC34G5crpVuU3tF7morTW4r0A4twVPgjdmVoq4lgzDtkvbu7i68cu449nUuNYC1rjhO9+4EggyudN/ybjoxPq4wBEItzryqrjGWr24B5Q4uZjUf7m1VXa5FieZuQqDV7ktjJO56/NduYyQjLmi5H652B92uQ9GgbmnqWW5s6SXucYiY7mHRoK55SoeuVqYO7noLxi5Ud0oufX3J7nq6QG5GuAeucYMx7gUbzq519cDufyDN7nXVwW5J5kWuS3HBLkxsrm4dMj0uKSyRrhNXMS4E4Kztwt5x7gsGZW4WjjpuAet/rhb6cm4nhcYuY4GsrgoDiu55FHGuGQcJbnfxuG4LXAAuUUm77ibrKq4090BuWIuPrj9ouK4LTItuGyH7bgWGpi4gp2puFLGjbiw3hG4VSuvuG1JFrjHatS4v7Hnt3KZj7goOt63qp+PuDdetLgrF6a4aNXwuKeKebjLnAa5WvmsuFNoMLmxBBe55YFDuVwpO7nImSe5RpBSuV/iILkdhGi5Vp4mubjJX7kVkyi5dwxAuVUnNbm1SiK5k4BFuQjMBbnZmj65jSrfuJ1fJ7lkyPO47qYgud11ILm7xA65T7oludIkt7jPBQi5yzhquIh35LgnQWm486mOuOy2KLgYTgO35iwRuMIpUjcNjUW4MXxgN0rXJLhJeb42DpOqt98WBbdx6A03RCsetxw3PTgUjKi2xhE5OLSD17feCyA31uq4t2sBHLet3wW3WOU+uEwPXreVc5C4/VFVt9RkmLhHYQi4J7WIuP1pS7gTji64y+uFuM5Bnrf4voW4zgVzttORarjjBie3Y+lluIt1hrjf8Lm4d5gGucCjtrhbqgi5FhyguGZnE7mHK8e4jV/xuBOQwbiqnrS4YKPeuE34dbgwXcS4Slk5uIoy4LjzN6K4o/D7uKIn6LgN7/G4SzEPuXsdzriRoRG5iBvFuFYAG7ku69O4kKcAubhyxrhIR8O4eovnuPzon7i6kOG4EUJTuJ+RybgoYV64shW5uB9akLh1AZm4cSSuuIiIVrjRtLK4KQQPuGuSnrguhsW3pXpSuOPIA7ho+Cy4qTZruNCDqrenB1e4IenltDmqX7hBWHq3jp9AuAy+q7ciGo23v8aytzFzMTcgxby3j9bBN7UutLe/hIc3naOVt5xldrRL9Sa3+8CZt7w5Gban8kG4Pyylt3UYlLiuRQ64qoiKuHD7OLhy1lq471pYuNDC2LdGg2i4YJnst+n6sLit2lO4kqChuEHpMLiWDFm4/G2EuDi8grj0ttm4xA6LuB+2xri8UUa4RPe2uFhAsbg9lAC5q5wGuWucxrjkm+W4MI+MuJZbA7lBzNS4iL7xuHqDjrgvmIG47PaEuDzldbjdO724l1dGuLl6abj9TfA2qEbztkZaOjcKJ0C37k1Et9GWNjeNMq02FfcnOF0a17WKE5o3MAfEt2G+1DWUOc01xIGuN/9qJjiUwKo3GM40OF067TYQMSw4w2VjN74RNjj8RxA4umImOGsSOTixWtU32hBzONvDMTisJLg4LLRlOLt5lTjXQ204T5WcOJ2HxTjnO6E4nZ6zOFiQFTjuZ3Y4awcQOMVClDhI4oY4H1CLONWOfDh1Ih44/meAOC5tPjg2t7s4Rpd8OG3znDikllU4lbJxOCxwkTh4T3s4k8KfOB+OIzhdJnY4nBv1NxXFYjhFiyw4CY1JOGLjQTjc/Qg4HMNUOEct9DernnA4Z3TfN+j3PzgY/9U3vZALOG6jBzhFDK03pF8UOMRv3jayh+43GfxttrV1bjc0YSa3EfyptidEF7fjrJm37xhmtpZG4bfjULK2ikkPuJ/uLrelE8238PVot6Zzdrd1Vsu3AaUPt8GA8bdUE2O25Y3Pt1XeVzb+Q7e2co8WN01C6DbDgya2YxvQNldqMLdFwoA3+lyTtsrrfjetUSC3St/WttfhcrfIxkO3XxPpNmiAwrbRDBE3tyzEt9B4/LZvMsi36voYtzUofrdfoMe3mcS4twcuHrgZDCK32xXat6f757bVkwe457vkt26KBLgU6sC3IDkItGvG1LaksWM3AHQTt9LfMzdZfyi2PCs4Nykx0jbnqPw0hPr9NfnigreU46g0sU56t7cMBTdGj4+2LLkSN2cmOTYyvpI22Q8zNxz+ibUIxF8356w+tgvQkjdZCx423YqAN2OV/jZ+thI3rdNhN6PbiTb01aE3hVyPNjLzzzepQzY3KejCNxzOcjd4MZU3LifJN/hmjzflCv83rDBXNw4m5DcbOAo3cD2qN5XcbTeexpg3RBypN+WNDTdxwIQ3y7pDtUDgoTfUUho3wj3PNyFBdjfKnj83PLIrN5W0Ozb1S3g3L0g6Nt6JjjfjJwG2ZHkHN9ZtnDYmvzQ3h78rNyYiZTWStIs2RWIWt1CXFDcPLAE26zmVN71K1TaXJts2DIkXtvhYH7d1g6K13sR5t9GoDrYQWKu3S9MTt6ssibdWaSq3Sxg5t0s6e7eOVpi2YhtPt55MhDaMGR+3tVdINRYoFLcsghq2rbBCtYU5rLVIRyM3NPi3Nfj1dze7PR424qlnN9ZmmjaNiCQ3PVoGN8gclzYaaSs3ZXH+NadYNTffUSq27XzANgumhLaSsww2YuootHkl97UsnRk2Tbfjtl4GRzZU4wW3AlbiNmx+tDVADEM3By8HN3JR1Da3OkQ3R1v1NrguozdIPuA21HiIN4IYyTamAG03Q8olN72NJTdjpl43nGrwNhTghTdEfHs24KBeN5z+kDb/8hs3Mzg6NjptcLW+YS01WRqmtlwhXzbp1qS23FrPNpKbTLWdptg28iYINtNZjDasrQw35r3ENpR6Xjee8Vs2jTQnN3b6DTSwZOc2UpAONpz+jzbFmKo29PpMtTvKmzYmjo+2+Su7NpSZSbYrJU82plm4tpfOw7arDtq2lSNMtwFu3raPEZO3PqAZt+Kgl7dKiS+3hJhvt8SVULf8rja3QxWFt1t9MrcTBJe3H4Iut1i6nbeSYHG3bZ6ut3gzo7dcLJ+3P4mxt70LjLfCMsa312aHt4WNv7cmJoS3Pu6qtx7jhbeAW3G3Lepxt6uRL7cCxYa3E+z4tt/0VbfPfQi2pZLLtt3vZrYPhMu2Jx34tj2zO7ZBgde2AAbTNkDipzVWfTI38U7oNuycRzdoiYY3ZBuVNzbxtzcIv383tPG3N8lxljdCLvY33Q/tN0TcBDhZKvE35PfVN1Ob7zelb9g3ciEMONBP5DcBLQQ4/PbLN2pX5jfYh9Q39/vON42B3Tcp8ak3f+XINxVxiDfRarM3RhqEN64cmjeZHXo3PTZkN5zzkjfv1ok3NRPRNzOSpjcBJNE39wmaN6PdtTftwp43rseYN6DKmTe7G2E3NSiON76sLTdjGW43HykQNwNxVzfmX1c3WGRtN4w7hze6VUY3qVeDN/pWJDf/h243SYLqNlBJIDfE2OI2LO8BN8aFGDfirKc2BoMDN/rxBzaO4Q83IwKiNqprMDeTGQY3ESYLN3KtBjdDcNs2OfZFN+kPFzevKEw3GD+1NrsZ7zbZpLk2GfkFN1LjHje/Q8o298LeNv7M5jUxYgQ3wSTMNtkTLDdQxKM2oVzWNemrG7Qnskm1/S7KNrbVqTZ1Vwo3faMXNVy0UDWE4ZO1jeAqNujn6DbNjeg2HNoHNwKPGDaTU7022dJbNvvvBDcw9rs21JG0NmG+aDY+vy41qDVZNoOHlzQH8aA2tEVcNeLxRjZNVAa0mRGvNeQDdjaOEqE2S3AGNxXwhDZmVaU2dSZTNbBFgTavllo2lk/KNqWt5DbyOrM2COXONuf8XTbogf42kb/qNlA0PDeaIxw3TDcxN7JGMzcTHTU3glprN86dXjd0+4Y3X0VXN+AngjeQg3s3/l6cN2+hnzeDto837mGINzU3WjeUrok3QbB+N+BzmjelZYQ34cuDN7a2ZzcpbE03MIxeNxB0OzdH41Q3gNcYNxV4MDfZoRw3Hi45N96zNjfHmSI3L3okN3l+ADcC3i438+AYN3SCJjdyGdI2awq3Ng6nUjZTzBk2NwapNR2YorXKbZm18o9HtvFmu7V3Nx+2fQuqtaLe57UsmSu2NxAFtheLh7Zzeda1Ztx6tnKZCrY4haO2olqVtvEw57bvbuG2ytPjtqSh5rZ5ycu2MaDptk/a9bY0TAS3K2X8tuBx1rYqn+m2uVretuR1GbeE6gq3SzMpt59bD7dSqAG30W3Ctvfw97bcTQq3ap7ltqlckra0wqi1BedbtopuYLZm69u2Ppt4tplYl7Z8mEs0EtyGtcKeRrOoEn22593etc223bUG6cg06T/AtNVwkbUnKuG1FuevtZz2ADQGud40fmH9NGhKobUaVTC2R8BDtjK5Z7Ys01+2NQKWtvc7t7Z07c62NDLDtolitrZz7JG2yauPtlrGdrZ1vpy2/cqLtrQdhLYAXF+2mYR+thUwnLZYupa2yzmQtqvPSbaeqji2fqH/tQWRw7UkHo219kWVtThqfLWb44g08Ax0NXuVgjU92mk1qferND34Cjaix+s1dkxzNiL+UjZ0MqI2AOqTNv/rlTYQHqo2lHXCNtDjDDfLEg83qGEbNw0SETejvSc3VjQ8N01ARTeIbEQ3yr8mN3KvIDevExA3gFclN+tpIjc0LDU3Aa0gN1sTHjdU+xo3rpIfNwf8MDfBJyU3H+grN3YPDTdlGyA3kB4aNyQ9KTdYVik3ZxwaN2WQHjdDIQM3t90fN7wOEDdWDzI32i8kN/1/Kjdg0iw3az4nN28XPTehmR43Z0ssN53I/jaz8Qk3JlLXNvlJzzaNp7w2uaGRNge1ujaSQZA2oKjVNl8CqjY8Mdg25Ly3Nim3yTZeHeE2/MHfNlS5Djepteo2bLwPN3DD3zbhYQ03S1zyNhU1DDcqZww3tmQMNyXGKzcp0h43dM1DN3CjJjfY9kc3sToxNw8HPDdN2Dg3My8qN7u0Qjf5Ch03axc8N98ADzdMTTE3kOIUN4e7KzccQzA3D8ElN1yURjdvaCY3ZJBPNzi2Hzf+fUA3A10XN2yUHzdnygs3kY71NpofEjc9ftw2BBION2/uzDYsXvw2m4nWNp8+1Tb9tO826fDPNgM2ADeshaM20RzuNsq9qzZbYv82bNfBNo3EzTZ9BbU2dEySNm8rxDa5BHs2va7sNn0/iDb77942vH6NNmE9wDZkgM02tMe9NvFsAzfIy542aNgINx4hpjaaYwo3RkzCNid14DaEoNc281ivNiURCjfmybQ2ViciNyaB1jbb+CM3GREINxCCGDd3wx83hWIHN1+0MTdZmf42z0w0N8bm/jYzDiY3OjULNy6wHDcW+C03spkeN7kNRjcwVBM3Y+9HNw7nHDe381k3mkVENx7nTjd3yj03dCUtN2azWDdH6jI33J1mNwC3FzdI2EQ3krkXN5elOzd3MUE3R2MsN1b1Vjde3Aw3O4NPN3e2BDfds0c3cucbNzBZHTdZ6iE3Q1jsNigHODeJcd421vUtN/McxTYMcA83kljyNrtAAzc9SSA3T3nlNtRTLjdQTeY26sM4N2wEATcX4ic3NxAWN4V+EDfH/iM3NbT/NpI1OjdaEQA3CHFAN6HhADf9jjU3eCwWN2u8Eze5KiA3lWvgNio9VTeTFqY2f3NaN1DKBjcQ/og28tgIN+JkeDafMjo3Nh4sN96tVjeXSWo3ExhON5L8aDcKREc328JiN2/rUTeTUj03ty9JN+QZJzcWXzg3ai41NzQIODd7WTc3XRMuN68IODe9Ayk3gBA3N93ZOjdDSD03wTg8N9AQNDds5i036u8oN3WWKjf+hSw3WpsmNyuKGzeNYBM3rJEJN5YrDjegGA03rYUNNwSrATee8PI2A5jmNicF4DYMkOw2zAjlNlgQ2TbDVMQ26j68NpsowDad/Mk2P+DGNmFDtTbMxaQ25f2WNh/TmDad/Z82St2lNky5nTZBdZQ2HamHNtNHiDZgn482F1SQNporkTYzmYY2sSyGNqZXgDYwL4Q2fBGCNvIrgTbiKYQ2dKaBNhIJijZh4oo2rGiUNqyZkDYvoo82NF6LNnsSizblHI42xZiLNt8ljzbWx4o2kyqPNnuyhzZns4g2tn6FNievhjb4+YY2Ec6ANuHxgDZJY3A28mt2NuDsZzZL5Wk2FZRbNpHQVTbcrEw2oUo5NivhOTZrSS42JUdBNjdKQTYx+F02XKVrNjOBfTZehoI2GEZ8NteOgjZ23Xg2d3CBNhvMbDaZ2XM2wsJzNiAddTY52Gg2K9xLNtyrSDYDRzY24fw2NukjDzYHOwQ20qX0NfEv7jXPsNE1DgqMNXl5eDVf60g1hw6YNSpbmDXCd641Xx2aNRdanzXduaM1fS6SNbZEsTWeZ6c1GTHMNb/4pDVVR741ASK9Ne8A6jXwZxI2AVTyNeepEDYztwE2fzjoNdkc8DVA/RM2G+8oNhYRLDa8T0g2cO1ZNnO+ajbmsms2hAN4Nj3wdDbbX2U2TGhWNk+KSjZwnEk2LwdSNhaUXzag51s2Y3taNvShUja1wFY2U0NbNvg7XDZP8lI2IWRBNq6PQDbTEUU2/cpRNn/tTDYvgkE2MygwNoTDKTYibzg2ueNCNrNAQzYJ0Sk2/qwZNoGxEDbTkhc2mOgYNteJDDZTUuY1SHqlNYbAkjVsDH41y8B9NY97OjWPwcI0L7qEMrGYZbMCvgI0xuUNNHi22zNKWWq0mXGztF9OvbQDPfwxe7StNMoQ+DQDytk01wKXM9kMfrMi8wy0M0/hM+R3KTR3oY40lkl/NKJTbDS8inY0Www6NERbnTRhqXk07BquNCpTSDRTnzU0GkO8M65qFTQTpZU0ME51NAGnijQ+tRA08knwNCe3HTXiClU1qoyENSYXbjV8DUI1s9MSNSZjIDUpIR015EowNUK6FDXFzw8106vzNEEyBzU8QEY1Cp6ANVNWnjUFmpI1BbKVNXCBlTU//bo1lQDVNcSc2jUmjc81tJHENRKi1jUmRtU1zX/iNVYMyDVpB7w1NSOmNdDqnTW8ups1HbKNNTpJlzXL/4M1uVSNNV9MhDVqjJc1Ls2YNQPgiDX+lXs1D+tUNUQfdzUt9mk1VJiANW33ZjXeY3Q1Y8d6NS8HezUTKoM15HBfNRZqZDVW1lM1G06GNSSXjTVRLZY1TVmMNdmgdTUK9mY1gv1NNWtgcDXBG2M1ed+DNaJKcjUHVIQ1e9CCNSfadDXA73k1DtZaNXOHkzUd/lo1SVaDNaOejDUZkwk1z8PwNBfEpjThUQM1xjMqNYSNRzX4Ong1s5qENQ/ImTU8XpM19GOINbiOcDXK6kc1+n8mNZji/TSIO8c0bQaFNG1nzjMbesqximhRsVuR/jJCYDGw8osJtFi6Z7RC4mu0zbvjs7ScFzMBj+0z3QMwNDNaAjT4sAU0InjcM78anzNmxMGxyF7Ys2zwO7QXy5K0lMtItE+IzLPItOoyJImpM9qGFTQ9zZI0EJfPNLmG7zTj1rM0ATqXNKe3eDSQNJY04VegNMajkTSCaEU01k0HMkL5rrOm8h+0u4MCtAiQL7Roi2C0qt6qtPc12bR6I+q08tQCtfhuALVpFhG1cmUZtXSHK7XocS+1nzE4tYKeRrX/MVG1eFtbtci+SrViPkG1LAoxtThCM7VvNy21XnAotXbMHbWf5wm1k3b/tKrP27Q1/te075O0tG2TtrSg+rW0GU3MtGiL1LRw+bS05liftPUrbbTozpO0QguctNU/ubT5D7+0bfXatKdN/7QsPPu011QItfDc8rSXQ/q01x/mtMMU9rTdRwG1ZZn6tJ515LS3W5K0DmtwtAVJTbTjtJG0mgWMtIoYaLRVpDW0GoIstL06h7TTt5O095aytG6NorQ7UK20dfCltJ91urTHzcu0XWG4tGl5q7TGi3y0LxeVtJJpl7QcgaO0tHhAtEiDe7MNqJ2y7To2Mi9mgLTh0OW0bVwItTdU37QsnYi0CS5BtJrLnrPaFhG0FXs3tFcWDLTzZv6zsG/Ws6xYH7RjTSi0udR+tFE/m7QS6Yy0MOiItM6uabQs3IO0hCejtDV9zbQbmc204Yy6tL2+urSoOde0xwoHta3VFLVRIRa1WycMtdrNCLUf8wS1nRcFtafCAbW5XvK0WVjLtOqfj7SiInS05HuFtCXrr7Ta3L+0BiywtDVikLRNPY6058a2tHr/27TBu+60QQ/RtGf4s7QG4pq0GkWUtLoSmrSh7ZO0zOmCtDqQU7Tmm0y0MERFtG8EW7RdeGq0JMRytNNsfLSHrYu0E0yutEQlzLQtF9y0YTbStGTYzrRZZta0AmfotC7J97TCTf20ZQIDtV2HCrXTlBm12OIjtdP1LrUtKDi1VvFEtTw1VbVj0mW1uPJztTtadLWx3W+1kN1ktcfxYLXONGC1I2ZgtUOqYLV3kFi1MCdPtTtUQrUBXjm1jBUwtWIyK7VM/SS1mPQatQWXFLUczwu1o6YItU5oBrU53gi1xVwItdU0BrW6zQO1H6sEtX/ODLVixxS111UeteF4IrW0jRm1prEItaCuBbUEKRS16lcctb3qELWuKfi0BfDktP2f6bRkuvG0UID3tHxu9rRHrOq0H7nJtJOGv7TTb9q0kzX8tKrA/bTivuy0x7zotCVt9bSPgwi15YQOtfk0E7UdlhC1BRsMtQMUBLWyEAK1zI8Ite73ELV6IBy1yDYftd0aKbUaMDC1tQg6tfExPbW3jj21VOU7tVwyNbUa6DO1OQkytYCPN7WZszS1pewwtVJeLbWwLjC1qN82tS7ENrUnGDe122EwtS1yLbU9/ye19dErtevvMbU6VzW1DB83tTRFMbUEJDK1Ei4vtfpwNLVI/jS1o1U0tXYRKrWYuxe1mgcXtWulCrVQowa1O2UJtf4fBLWTOfe0wXzktBpu2LQ3rb+0RMyktIpVhrRREW+0gC54tNIwhbTkyom0jLmKtCHSg7SPVGy0NEJxtGj1hLQcD5O0d2OQtDACibQVe4C03xuHtMMRnrQsxai0UaOxtACSubTDZ9a060T4tEtUDrWTTRu1ds8gtZPGI7VhESC1v/AgtXWOH7X10iG12yEetQWTFrVJwA214dAGteThBbXBwgG1hzoBtZ4I+LRMVfS0mgbttExf6LTs7ua0FgvmtObP57QRyt+0L4bftGZk3LR4+uO0eTDktK//5rTsjO20hhTxtKUN7LQgtdu0lrXgtGmZ47RPIOO09azNtJyCxLS7IMu0mu7btB7W67T7N+y04+H1tAyu/LTR+wq10hcXtYVPIbW4ZyC1w9YatavyGrWaYxy1d8citdEjHrXuQhi17CoQtbRYDbWXigm19tkDteycArXcUgK1r0IMtYwGE7UdmiK1OiAvtZv/OLV+zj+1TvdFtXTMUrXSyVm1lzNgtTTlX7U6jGS154RjtX66Y7WlSWW1CahpteIocbVEj3G1tVd2tfm3drXHL3+1FR6AtZj0gLULQ3+1iSh5tdbndrVw3XG1bLN1tdFgcbWAGXG1LVxptQ7FZrU75mW1EdhktWQtZ7VDJGS1KIdptQ/qZrWQOWq1o5lmtbneZbWuQWW1psxgtYntXbWbXlK1sEdOtRHFR7VR+Eu1Jx5MtSozTbVvnky1gnNJtQuDSrV34ke1CGlMtbmxR7V5UUW153M8tcioObXXkDq1SMg6tRovOLVAzCi1SeQftWlPG7X8Bym1dU0stQ7FKLULfx611msZtcTPIbWU0iS1sJ8rtUZ/I7XXeSK1yisbtYabGbVOxRy1M5ofta9YJbXK3Bm1uYcXtTFVFbV/XR+1AgMhtTYnHrVYLRy1Uy8atR9FILXpThu1ySMctXaME7VpehC1wsMLtaHFCrX3Bgq1TfkBtSEVAbU2lPW0HBL5tM1F7rRUePK0o7XqtBGP57TKGui0npLctN8Q37SAqMq0joHWtDSN2bQxx+60aCThtHlzt7RYn8i0IUmltNSFobTpkNa0Q6vytA3c8LRO8cO06E6StIA3U7Qtlhi00erps7YFtLNrwKSzLBiGs2BYbbN5PJGzkyjCs3su/LPeWA60szcbtIH+HbTNQSS0nTY5tP/NT7SwNGS0FaxvtB6sdLQywn60YXaFtJYJj7ReiZm0+9mjtApfrbRrdrG0ihO2tCLgtLTGQra0Jpm4tCgZu7Snh7y0o+G5tM+quLQZXbS0HFaztHy9sLR2B6+0AU6stHBNq7QZOa60WYaxtNxRt7SAtbi088i6tAByurR90Lu0SuW8tMR7urRrg7e0/8iztFpLsrR026+0VGWwtNcKsbQ1gbO0q7u1tLUmt7RuuLe0Jt60tEe1sbRlIa60caKvtNzosbR7jrO0JPittCrQobTO8pe0hjqXtPEZnLQNQJi0ymGOtOEVg7Rjs4K0wQKHtH7YirSOcYq0G2SFtG2Wg7RyJ4C0KbqBtOcZg7RwQYe0GGSGtEd+frS10nm0UsF8tOh4g7Scr4C0zmZ6tKuhdrR+Knq0IYl7tOZzdbTx02+0/nBltDLzYrQQtGC0lTJgtOAbVrTXIku0i2NGtKwjRbT19Ua0/WVGtPDDSLQ6V0S0uENCtLjGOrS0Eza0uaoqtBUkHLSIoRe02PQWtJjeFrRNSd+zxrW6sxCrm7OU+C2zEsiDs3rx07N9jgu0ZFoFtPUMsrPYmmWzpfKyskbj4jEBV+QyIQZCM26BhzPE5LYzCGjKM3pF2DOoyNgzr27JM8tWyTMpsskzHbfMM0IuzjMIKc8z5ZLJMxO1vDOHTbgzwZO2MxH3sDMwPagz66qdMwGolTPtbo4zBCCKM+YIijNt4ogz4LeEM4tAeDPhpmwzDIpkM73DXzNoGVszyThRM1WtQzPj9y4zpoEhM4rKGzMyehozVdEeMyWbIDPheB0zZrwZM6ZHFzMidhMzVnoLM9QJAjMhY/EyVf7hMo9d1jIsHM4y5ffMMpx9yzKjkb4yBaOvMh0TojL5GIoyh9JhMvSPNjJZqgQyOwejMXHqCTEiBVSvaNzMsGkMK7HL5m6xP22nsQzv7LG3phyyFcdDst23Y7LxO3+yjbuMspbgl7I9raOy5i+vskEwt7Io+byyg53AsixowrJ8qMGyEPu9shaLuLLYmLCymWaosj2Bn7JsaZay7a6NsrkrhLJwbXiy4LdssnHsYbI2AVWyrNVIsui2O7L/yCqyNyIYsjyFBLJYv+Cxxza0sT2RirH4nEyxYb8KsSqAprCDNCawy1xsrxYG+i0Sd8Uu1lJ6Li6qB65BlxSvpwSsrxYiCLC9ByywkKtVsAf7X7A232GwpGNYsDykW7Ckgn2wPraIsGTph7A+KHmwhT5UsIOIHrAYMOevnOC6rx2Xla+6QXGvnjhBrwcT7K6xnIIsTIzoLhsjRC8izl0vdvBOL1gRMC/IewEvfNKiLnSlJS57CZgtOOf7LPauUCwI4awruTcPK3JKbSoBlMQpxdkiKfDohiirht8n0Cw5J29nmSYKK/4lTY9SJfVuriRggRAkomxvI3tYxiKdUCQidx+IISyJ4SAK1zogiMiaHwk6AB/1c1QedgCwHf7NER27k3EcBiHIG9TKJRvKWIkaTZDjGRqFPBnOLJwYL2EBGPlcVheTlbEWmh0TFsi/cxWs7ckUcUgnFO6UihMZnOUSBzc+EkiUnRH8igIRY0pYEFQusw86cBQP1vB1Dne+yw18ySgN6dOLDJus5wvc7D8L/v6eCne3Awo8PFoJw8q0COXFFQjvJngHb5PNBv5NKgbDFY0F3cHpBKCmQQT3bKADpeYEA5AyXALnarYBox4XAQ8xfQAo2zMAwHoVAKjlCABwrwMAyYYBAN6hAAAMQwAAxhsAAIELAADEBAAA+QEAANEAAABXAAAAJAAAAA8AAAAGAAAAAwAAAAEAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA=="
}
