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
// medium room, centre +3 dB, heights +5 dB, frozen EQ + level (re-frozen with the Pro Logic rear fix). [8 ch: L R C LFE Ls Rs Ltm Rtm][2 ears][4096 taps] Float32 little-endian.
extension VibeSadie {
  static let filtersB64 = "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AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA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AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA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"
}
