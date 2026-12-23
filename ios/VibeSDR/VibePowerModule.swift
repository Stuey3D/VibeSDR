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
   *  input's level + 2 dB (Stuart: "on the AirPods it's very quiet"). No limiter (radio measured −4.3 dBFS peak). */
  private static let dryDelay = 2048 + 512 + 86, dryGain = 0.9226, outGain = 1.2023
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
  static let filtersB64 = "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36LeOhzRCLpY8TU6UtyVOnTvG7ryUxk7LEeXup3+QDtHqkq64rIOO5ysTrmEYu45e+JrOlGUXbp/cus6OdXSukMeEDv2sZ66ForgOnp0mLlROFo61cBsOtKTIbp0Zps6rbvpukrmdjq83Ce7UTEYuCujF7vb38+6BhMBu0UBVrsCxoi6D1dsu432+blRn2a7ld8yundfNLvilc26+L3muinqKrtFvDe6jQNEu1KSjrmsrEq7mK8rutseJ7uW7sO6pW7eug0kKrv/G2y6iKBQuxyLArqcJVO74rI+upF0IrsYJ5266w+iusWb5Lrcliq5PF0JuyGSajk9/Aa7QCYUOaWixLqlGB66GgxMukvisLrED8m4wdUJuxWHZLg4jBO709DIt46iwbp9g5W5z0MIuqVuMboBVg46PqBour/UejrJDoa6bndsOqKWALroYCk6mRiOOdlS0bckSG06GyYLuqrupzpSPEa6EoSJOuecHrpvkwc6QQ5YOBulu7jfYCI6niZMuivATTqKBn+6wY5TOnHOBbrLbwg6OniqOLmjQblz9Ak6GrUgul4Vijrzmxy6uV6AOiaqAbpEbgM6p+WxOEDCkTjXwxQ6aaQDujwURTrEGTe6DH49Or6rGrrFgJ85PDFzuTvEk7kleBM5MVhdutxpyjnxC4G6RO7YOe4ogrqybyK55htWuua+O7rs+dy541iqug0rxbmSUN+6a+z1uelf17p1Oju6hmGautq7hLo2kja6WFa6ugLRv7mBxca6oehDuRdipbrC25W5RllkujdRM7qzxO+5de6Burt+Frkqoay6e8gkucwfibq9NkG5FQpduh/nTLqMW8i5FNkrurWBljm+9me6J9JVOIciX7qYkuI45Pe3uapm3rkHy8y5+AgPumOTYblC8Ky6EzU9umF84bphESe6xhycuntag7rSvoS6tiWtuiw1ILrSIcK6rzshus1zxrqyRiW61UqjumLsg7ptFJG6q4G2unSqXbr9kcm6k5NOuuUW1Lr6c326O/HGuoNZm7qQ06K6BgjEummGhbppZNS6VtVQulFlxbpumEG6cyWouiNVaLrMa4S6U1+Huiv0E7qloHy6ecGDude7e7pwXny5Bmk5uiH4RbkPRTu5x8IJuaPLfDkvfpW5FTm6Of7ms7mSPsg5FtdkuZUFPjm5F++3vwE6uKORBznC39O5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AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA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AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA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GZ/IusKd4rrqPui6e4TguoW28br3J/m6L3UCuxWW7rpgzvm6doD2upQLALuKCP26g93uuvMW5Lru6ei67+0Cu0rH/7oTqv66wWjxuuK+9royMv26MRXzuuXL0boOoKy61G6dunGYibq89Xi6oes4ukW0+bkDd5C58vgdue8NJ7cslRg53RR4OSYX4jmAWgg6Bp8kOsvLJDonvz06i7FMOhRUYDqLIHw6Fk6BOuyqgjqNKG06NDtyOuBFfDq6OIc6iSN4OlScUjqaf0A6mCgnOmjYHzr3KwI6rN/rOVL5oDkkmGw5n51GOCRFl7gzTtq4ZYN8uYshqbk6UQi6VKgkugB+SbpBZ0q609RRuqXMVLqlVUy64dBXurk3UrpSfjW6RBIBugCfxrk/Paa5ok6buekvUrnqeFC5cDY/uU5YJTgXv6Y4oG4HOQCNwjhyGBM45Z43uVzoe7lmmy26ONEcumWJZzp4oy06gJ84uljkGrlIOW+5lHpuurVvB7o4hSg61CsgOzh2cztT53A77MGKO1/AuzsO9sk7psu1O9pNsTto3so7lI3OOwjatTtKPYM7kbVaO+pMVDv4ABY7OuFPOpXqXrbWe1S5s1lButsNnLqxt8O6CTDsutcmCLt2Jea6mnjaunWm8bq7Hvy6uD3wuiHB4ro1ffm6DvD/usk0CLucgge7vIkPuzbZCrvLUAy7tEIXuz5kE7siggK7qi3zunxB7rqCadm6OkTNutLstrqDa7C6EL2kutsVmrofUpW6AHSOusNEh7oFVXu6qsR/ugxQdLqxgHC6uFiAukIwhLpmcYC6AuFuujw+drrctmi69hJbuuOOTLoBN1K6rYhQupsYPLo1vzG60oktugeBLLoR/BC63i0RuhrND7ppfwa6QBnsudui3Ll39NO5ZKSiuaywj7luKHS59WyOudvCgrn5zI25HS+TudTflLkDVZm5z2eRuXo7obkru5m5+7esudyiprn2hLG5STS5uRNQybkeAdC56XvEuQ9427lU1uW598//uUofALpeYgq6lDcNukbmDLqiYxG6BXwWulJYH7raPBm61nYdugZxFbpT5w66NToAuo4W4LkX3r25HcmIuUjwWrlTXQO5+H33uD3twriVTQC5NazkuBvL4bh81vO40i0UubWnNLnJYDO5uBRMuVtJPbm+qE656oxnuUehdLn9wny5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"
}
