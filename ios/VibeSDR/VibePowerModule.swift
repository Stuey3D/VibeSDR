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
 *  +3 dB — each with 13 early reflections of a medium room (3–63 ms, no reverb tail), a fixed tone EQ (minimum phase,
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
// medium room, centre +3 dB, frozen EQ + level. [8 ch: L R C LFE Ls Rs Ltm Rtm][2 ears][4096 taps] Float32 little-endian.
extension VibeSadie {
  static let filtersB64 = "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AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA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AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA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PjaxOWxY/blpGSa66KiuOX8zZzrdCEU6JUzDOal9C7ifqEC4IhwFuCjFn7qfow67jvhEuteBhTrcYrU6cE77O2Jr5bZ8iiW8C7j9u+O6+7qcTf07UplQPPQFTzz+wgI8OAC3O55pZDvq/187ateSO6nNUTst4lG4biUyu8cYWrukZUK7WjrZuuMPqrraJsK6889Qu798S7u3kli7mk0TuzLxgrqzLDq6NEd7us/WyrrAk6G63ibUuqmTiLrQk4G69rFRunsikLrm9pm6PLOeurpnl7omH4a68NWZur+grLpNTMW6I8CmuurlmboopIW6QzR+urLEarqq6VS6IeNcuk2XP7oXVUO64q0quuqTArrTz8S5l11cuVCzErkYhqI2sSanN6TPITmOApo4GG+pOZHlNzr/OnA6yi+NOp8MijrTToU6VBJkOj67fjq8oGk6g+1ZOgjRIDqGvOI5FMmwOVdTXDnAK1M5rhPfOOnAKDnzlf83fN+9uHNOhrmQCpi55HqSuRXlYrliIt64DB1SuR+0VbmAgW+5qwcpubh5Prmamze5qrI1uaySPrkUjgS561gtueNKA7kZTFy5/C1buV0HhrnVFpS5cQGoufQWqbk92V+5FINJufwcsrgF6rO4A3NOuHlV5bj9Hii5ms00ucoIJrmfW464HJ2IuF5avbemb8K4UJisuHxSz7jHKDW4vIUAOM02hzhUTgs51s7nOCF0/DhC8X84iEjLOCM+zjiizA458U00OWsDWTmXL445u1CFOW7FlzmCqm05GuBNOUm26jin5wU5c1AsOdxZJjlkIzQ5fW3FOPxJNTir76i47d4BubqgQrn6I1i5PMt3uVRMj7nSpo25RmChuYTjj7m6f5C59TdnuaseZblDXEi5yJE9uf5/OrkvZhy5Ldgmucou8ri5kgO5X/61uHG71rhjPM64w8nruOjXBbnxie64nqwEufUts7gshci4jy6FuHITr7gYH6a4/+K0uPyaobiPaBa4N+G8t0CLyTd+7QY3cXwGOBFtijfMSiE4lyNVOJ0pezgOH6Q4GhGEOKuMtjjGq4445jnGOAeDozhVN6Y4phBcOG5QmzfPnbC13IofuBPL8rekiE24GmrFtzAmOLjWwFi4LgOpuGBn1rirC+K4nNwOucWxELlcXzm5H94xuSsJR7nAqz65UrRTubIpdLkuVY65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"
}
