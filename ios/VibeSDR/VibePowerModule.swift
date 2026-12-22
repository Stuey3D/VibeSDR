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
  init(height: Bool, top2: Bool = false, tuned: Bool = false) {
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
      shelf[k] = 1 + (powf(10, 4.0 / 20) - 1) / (1 + powf(f / 90, 2))
      let x = (f / 1000) * (f / 1000); hp1k[k] = x / (1 + x)
    }
    let ms = { (m: Double) in Int((m * 48).rounded(.down)) }   // as numpy's int(ms·sr/1000)
    let c: Float = sqrtf(2), lfe: Float = powf(10, -16.0 / 20)
    if top2 {     // 5.1.2 (Atmos_5_1_2: L R C LFE Ls Rs Ltm Rtm): D3's bed + E2's front tops as the one top pair
      let t: Float = self.tuned ? 0.794328 : 1                 // −2 dB headroom
      let lf: Float = self.tuned ? 1.995262 : 1, tp: Float = self.tuned ? 1.412538 : 1   // LFE +6 dB, tops +3 dB
      outs = [(0, t, 0), (1, t, 0), (2, c * t, 0), (3, lfe * lf * t, 0), (4, 0.7 * t, ms(12)), (5, 0.7 * t, ms(12)),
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
    var pl, pr, xr, xi, m, t1, t2, coh, sim, gc, amb, cr, ci, sh: [Float]
    var winN: [Float]
    init(B: Int, N: Int) {
      self.B = B
      pl = .init(repeating: 0, count: B); pr = pl; xr = pl; xi = pl; m = pl; t1 = pl; t2 = pl
      coh = pl; sim = pl; gc = pl; amb = pl; cr = pl; ci = pl; sh = pl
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
    var k8: Float = 0.8
    vDSP_vmul(w.t1, 1, w.coh, 1, &w.gc, 1, n); vDSP_vsmul(w.gc, 1, &k8, &w.gc, 1, n)   // gc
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
    if height {   // the tops: amb^0.5 (of the shaped ambience) above ~1 kHz — where a snare's reverb lives
      vvsqrtf(&w.sh, w.amb, &cnt); vDSP_vmul(w.sh, 1, hp1k, 1, &w.sh, 1, n)
      vDSP_vmul(w.sh, 1, lr, 1, &yr[6], 1, n); vDSP_vmul(w.sh, 1, li, 1, &yi[6], 1, n)
      vDSP_vmul(w.sh, 1, rr, 1, &yr[7], 1, n); vDSP_vmul(w.sh, 1, ri, 1, &yi[7], 1, n)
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
  private let up = VibeUpmix51(height: false, top2: true)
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
  }
  private var hpL = [BQ](repeating: .butter2(80, hp: true), count: 2), hpR = [BQ](repeating: .butter2(80, hp: true), count: 2)
  private var lpM = [BQ](repeating: .butter2(80, hp: false), count: 2)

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
    for k in 0..<2 { hpL[k].clear(); hpR[k].clear(); lpM[k].clear() }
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
    // the 80 Hz split: above it the ears, below it ONE centred sub +6 dB
    for i in 0..<B {
      let l = Double(outQ[i * 2]), r = Double(outQ[i * 2 + 1])
      let tl = hpL[1].run(hpL[0].run(l)), tR = hpR[1].run(hpR[0].run(r))
      let sub = lpM[1].run(lpM[0].run((l + r) / 2)) * 1.995262
      outQ[i * 2] = Float(tl + sub); outQ[i * 2 + 1] = Float(tR + sub)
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
      outL[i] = outQ[outPos * 2]; outR[i] = outQ[outPos * 2 + 1]
      for c in 0..<C { in8[inFill * C + c] = up8[i * 8 + c] }
      inFill += 1; outPos += 1
    }
  }
}

// ★★★ 12-22 the SPATIAL SOUND headphone filters (VibeSadie), baked by tools/sadie_bake.py from the SADIE II KU100 HRIRs
// (Copyright 2018, University of York, Apache License 2.0 — derived: combined into virtual-speaker room filters). Stuart's X layout,
// medium room, centre +3 dB, heights +5 dB, frozen EQ + level. [8 ch: L R C LFE Ls Rs Ltm Rtm][2 ears][4096 taps] Float32 little-endian.
extension VibeSadie {
  static let filtersB64 = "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txDluQYAhboAHJS6m5ORuiMwq7pWp5u6lmKYukVhm7p8SoC6N29VuoqrHbqSF/e5HwOjuUS34LmzYhK6H7Qcuvnl87lt2925x8kHupBEGbry/k2621tbuqc5c7p2EGC6fWpxumxWa7pFhmK66alguvdfN7piMhu660XjudQu37klpqa5AVSDuflVmbi/aLg3AU73OMdVqjmjI+I5ODoIOu78BzooPSs6v2czOjI2Uzqo1Ho6afCCOrjggjotfH06FaeJOkm3hDoL2IQ6/hR2Olk9Zzp43lE6N+BGOnXVRDow3jM6dok1OhTEFzqGdgY6UPjWOTkz2DmVEsc5DO6zOZNSqjlorH05xghoOWASQzlaW5I5OFWmObabzTlT5dA5kbe6Oak1nzkjmns5r1a2Oa/KwDmtKI85CGPoN18hBrnTGF+5W6LSuArciLh7Jju5QehzucGYsLmDVsK5Z8wPus8TYLpEoG661O/4uaxPgrmyf8I5stM7Oguwr7r4BVe72Gkqu6AyUblP88A6eK4GO3DkKjtGEUg7MbJuO1f3gjuhHIE7uQpZO6C1KztZeQA7s/2vOiqYRzpsv585VhGJOPBx7LjlXp65aA0susRKM7q1NR+6MgsWuhamF7pqOyy6TyBhusBLfrpbaWS6JDRjuvUXULqXNEq6e38+uhAeQbpLIk66v2JXug3XYrrQ5nC6wWSHunw/iboBopS6ZvuYuhFWm7o6lpa6deiJujHZhrrjDIS6cLOIutu7irohipO62dmWunD8l7q0k5O66f2Huut8e7rC6Va6MSw8uuXRCLom1be5EdccudiqyjdHH1E5mX7HOZ5KBzodsSk6Z3g1OsJfRjo9ZU46crFeOgReZDpXnmU6k45oOpiJZTqloG066jxrOgkeczomcWs6YdZsOryabjqsm3M61dBwOhNwXTrxDk46iHo3OhWNKzpDuBI6z0z/ObES0zmgg605RimMOd1DSDmrPxY58NC8OOwTajjkhS648TOluALOBrmaDDW5YMJfuWOJi7mN0625OKbFuVzQnbmt1JK5beqVuRlMuLl/9NO5PRfQudaGv7mC1aq5xM6VuQvXLLmMtrS4TxokuUEEvbk9e9a5D9XWuTJaDrq+GV644doCOnSqojk2tca5BeVsujmpUboHm++4zSYDOlOFlDqhtzw767qCO5vfYDv/Tis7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AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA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AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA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"
}
