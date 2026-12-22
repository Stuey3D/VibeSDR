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
  private var h6: VibeH6?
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
      if h6 == nil { h6 = VibeH6() }
      o.frameLength = b.frameLength
      h6!.process(l: src[0], r: src[1], frames: Int(b.frameLength), outL: dst[0], outR: dst[1])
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
    audioQ.async { self.h6 = nil; self.folder = nil }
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

/* ★★★ 12-22 H6 — OUR OWN HEADPHONE SPATIAL SOUND, for headphones Apple's renderer will not take (Stuart, cheap SteelSeries
 *  wired: "the sub bass is insanity", "the stereo original sounds weak and flat by comparison"; the real-time version H6c:
 *  "oh the width is nice"). Stereo in → stereo out. The untuned 5.1.2 upmix placed as virtual speakers round a model head
 *  (Brown–Duda head shadow + Woodworth ITD): fronts ±60°, centre 0°, surrounds ±130° (duller), heights overhead at the
 *  Dolby top-middle spot (±55°, 75° up, +3 dB, NO 8 kHz cue — "makes the female voices too shrill"). Under 80 Hz a MONO
 *  CENTRED SUB (THX crossover, LR4) +6.6 dB from the engine's own fold of the 5.1.2 ("the sub stays centre"), and the
 *  fold's 80–200 Hz band as the anchor ("B … the bass is more of an anchor"). Reference: tools/h6_reference.py; this
 *  matches it sample for sample on Fleetwood Mac. ~0.1 % of a core on top of the upmix. */
/* ★★★ 12-22 THE SPATIAL OUTPUT'S LEVEL (Stuart's 7098 OBS recording: SPATIAL SOUND ON pinned the output red at 0 dB on DAB).
 *  H6 and the speaker fold are +7.4 LU over their input — tuned on a quiet master (Fleetwood Mac, −17.6 LUFS, peaks
 *  −7.5), where it fits and IS the sound (Stuart: "the volume boost is part of the reason it sounds so good"). A broadcast
 *  station arrives near full scale: the same +7 dB lived in the old per-sample tanh knee — squashed, not louder. So the
 *  boost now takes what the HEADROOM allows: a slow stage (down ~0.3 s, back up ~3 s — no pumping on each beat) holds
 *  the peaks near −1.4 dBFS, then a fast stereo-linked limiter at −1 dBFS (instant, ~120 ms back) catches what gets past.
 *  A quiet source keeps the full boost; a loud one gets as much as fits; nothing is ever bent. */
struct VibeSpatialLimiter {
  private var g: Float = 1, gs: Float = 1
  private static let ceil: Float = 0.891251, slowTop: Float = 0.85
  private static let rel: Float = 1 - expf(-1 / (0.12 * 48000))
  private static let sAtk: Float = 1 - expf(-1 / (0.3 * 48000)), sRel: Float = 1 - expf(-1 / (3.0 * 48000))
  mutating func reset() { g = 1; gs = 1 }
  @inline(__always) mutating func run(_ l: Float, _ r: Float, _ ol: inout Float, _ or: inout Float) {
    let pk = max(abs(l), abs(r))
    let want: Float = pk * gs > Self.slowTop ? Self.slowTop / pk : 1
    if want < gs { gs += (want - gs) * Self.sAtk } else { gs += (1 - gs) * Self.sRel }
    let a = l * gs, b = r * gs, p2 = pk * gs
    let need: Float = p2 > Self.ceil ? Self.ceil / p2 : 1
    if need < g { g = need } else { g += (1 - g) * Self.rel }
    ol = a * g; or = b * g
  }
}

final class VibeH6 {
  private let up = VibeUpmix51(height: false, top2: true)
  private var buf8 = [Float]()
  private struct BQ {   // one biquad, direct form I, Double state
    var b0 = 1.0, b1 = 0.0, b2 = 0.0, a1 = 0.0, a2 = 0.0, x1 = 0.0, x2 = 0.0, y1 = 0.0, y2 = 0.0
    mutating func run(_ x: Double) -> Double {
      let y = b0 * x + b1 * x1 + b2 * x2 - a1 * y1 - a2 * y2
      x2 = x1; x1 = x; y2 = y1; y1 = y; return y
    }
    mutating func clear() { x1 = 0; x2 = 0; y1 = 0; y2 = 0 }
    static func butter2(_ f: Double, hp: Bool) -> BQ {   // scipy butter(2, f) (bilinear, pre-warped)
      let K = tan(Double.pi * f / 48000), n = 1 / (1 + 2.squareRoot() * K + K * K)
      var q = BQ()
      if hp { q.b0 = n; q.b1 = -2 * n; q.b2 = n } else { q.b0 = K * K * n; q.b1 = 2 * K * K * n; q.b2 = K * K * n }
      q.a1 = 2 * (K * K - 1) * n; q.a2 = (1 - 2.squareRoot() * K + K * K) * n; return q
    }
    static func butter1lp(_ f: Double) -> BQ {
      let K = tan(Double.pi * f / 48000); var q = BQ(); q.b0 = K / (1 + K); q.b1 = q.b0; q.a1 = (K - 1) / (K + 1); return q
    }
    static func shadow(_ inc: Double) -> BQ {   // Brown–Duda, scipy bilinear (no pre-warp)
      let w0 = 343.0 / 0.0875, al = 1 + cos(inc), T = 2 * 48000.0, be = al / (2 * w0), ta = 1 / (2 * w0)
      var q = BQ(); let a0 = ta * T + 1
      q.b0 = (be * T + 1) / a0; q.b1 = (1 - be * T) / a0; q.a1 = (1 - ta * T) / a0; return q
    }
  }
  private struct Ear { var sh: BQ; var dly: [Double]; var p = 0; var back: BQ?
    mutating func run(_ x: Double) -> Double {
      var y = sh.run(x)
      if !dly.isEmpty { let o = dly[p]; dly[p] = y; p += 1; if p == dly.count { p = 0 }; y = o }
      if back != nil { y = back!.run(y) * 1.1 }
      return y
    }
    mutating func clear() { sh.clear(); for i in 0..<dly.count { dly[i] = 0 }; p = 0; back?.clear() }
  }
  private struct Spk { let ch: Int; let gain: Double; var hp: BQ; var ears: [Ear] }
  private var spk = [Spk]()
  private var bassLP = BQ.butter2(150, hp: false)
  private var topHP = [BQ](repeating: .butter2(80, hp: true), count: 4)     // LR4 high-pass, L and R (2 stages each)
  private var subLP = [BQ](repeating: .butter2(80, hp: false), count: 4)    // LR4 low-pass of the fold, L and R
  private var b200 = [BQ](repeating: .butter2(200, hp: false), count: 4)   // LR4 low-pass 200 of the fold, L and R
  /// for the reference check: no output trim / limiter
  var knee = true
  private var lim = VibeSpatialLimiter()

  init() {
    let a = 0.0875, c = 343.0, sr = 48000.0
    func itd(_ s: Double) -> Int { Int((s * sr).rounded(.toNearestOrEven)) }
    func level(_ az: Double, _ ch: Int) -> Spk {
      let th = az * .pi / 180; var ears = [Ear]()
      for ear in [-1.0, 1.0] {
        var d = abs(ear * 90 - az); if d > 180 { d = 360 - d }
        let far = (ear < 0 && az > 0) || (ear > 0 && az < 0)
        let n = far ? itd(a / c * (abs(sin(th)) + abs(abs(th) < .pi / 2 ? th : .pi - abs(th)))) : 0
        ears.append(Ear(sh: .shadow(d * .pi / 180), dly: [Double](repeating: 0, count: n), back: abs(az) > 90 ? .butter1lp(7000) : nil))
      }
      return Spk(ch: ch, gain: 1, hp: .butter2(150, hp: true), ears: ears)
    }
    func top(_ az: Double, _ el: Double, _ ch: Int) -> Spk {
      let lat = cos(el * .pi / 180) * sin(az * .pi / 180); var ears = [Ear]()
      for ear in [-1.0, 1.0] {
        let n = ear * lat < 0 ? itd(a / c * (asin(abs(lat)) + abs(lat))) : 0
        ears.append(Ear(sh: .shadow(acos(max(-1, min(1, ear * lat)))), dly: [Double](repeating: 0, count: n), back: nil))
      }
      return Spk(ch: ch, gain: 1.412538, hp: .butter2(150, hp: true), ears: ears)
    }
    spk = [level(-60, 0), level(60, 1), level(0, 2), level(-130, 4), level(130, 5), top(-55, 75, 6), top(55, 75, 7)]
  }

  func reset() {
    up.reset(); bassLP.clear(); lim.reset()
    for i in 0..<4 { topHP[i].clear(); subLP[i].clear(); b200[i].clear() }
    for s in 0..<spk.count { spk[s].hp.clear(); for e in 0..<2 { spk[s].ears[e].clear() } }
  }

  /** frames of stereo in → the same number of frames of stereo out (separate channels; in and out may be the same). */
  func process(l: UnsafePointer<Float>, r: UnsafePointer<Float>, frames: Int, outL: UnsafeMutablePointer<Float>, outR: UnsafeMutablePointer<Float>) {
    if buf8.count < frames * 8 { buf8 = [Float](repeating: 0, count: frames * 8) }
    buf8.withUnsafeMutableBufferPointer { b in
      up.process(l: l, r: r, frames: frames, dst: b.baseAddress!)
      let g1 = 0.646559, gs = 1.995262 * 1.071519, gb = 1.651, tr = 0.794328, k = 0.70710678
      for i in 0..<frames {
        let x = b.baseAddress! + i * 8
        var sum = 0.0; for c in 0..<8 { sum += Double(x[c]) }
        let bass = bassLP.run(sum)
        var vl = bass, vr = bass
        for s in 0..<spk.count {
          let h = spk[s].hp.run(Double(x[spk[s].ch])) * spk[s].gain
          vl += spk[s].ears[0].run(h); vr += spk[s].ears[1].run(h)
        }
        vl *= g1; vr *= g1
        // the engine's own fold of the 5.1.2 (measured: −147 dB residual; it drops the LFE), −2 dB
        let fl = (Double(x[0]) + k * Double(x[2]) + k * Double(x[4]) + k * Double(x[6])) * tr
        let fr = (Double(x[1]) + k * Double(x[2]) + k * Double(x[5]) + k * Double(x[7])) * tr
        let tl = topHP[1].run(topHP[0].run(vl)), tR = topHP[3].run(topHP[2].run(vr))
        let sl = subLP[1].run(subLP[0].run(fl)), sR = subLP[3].run(subLP[2].run(fr))
        let ul = b200[1].run(b200[0].run(fl)), uR = b200[3].run(b200[2].run(fr))
        let sub = (sl + sR) / 2 * gs
        let yl = Float(tl + sub + gb * (ul - sl)), yr = Float(tR + sub + gb * (uR - sR))
        if knee { lim.run(yl, yr, &outL[i], &outR[i]) } else { outL[i] = yl; outR[i] = yr }
      }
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
