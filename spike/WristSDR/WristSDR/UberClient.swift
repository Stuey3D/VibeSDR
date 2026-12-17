import Foundation
import Combine
import Network
import CryptoKit

/// ★★★ ONE ANSWER TO "WHAT VERSION IS THIS?", AND IT IS THE BUNDLE'S. Jr carried THREE different
///     versions at once on the morning 1.2 was prepared: the project said 1.2, the VibeServer
///     User-Agent said 1.3, and the FM-DX one still said 1.0 — the version it shipped with in
///     July. Every one of them is sent to somebody else's receiver, where operators write filter
///     rules against the string and an operator who wants to refuse us BY NAME is entitled to a
///     name that is true.
/// ★★ Read from CFBundleShortVersionString rather than typed here, so it cannot drift from what
///    actually shipped — a hardcoded constant is exactly what drifted three ways. The phone app
///    learned this the hard way twice (see src/constants/version.ts, which carries the same
///    warning and the same scars).
/// ★ The fallback is only reachable if the Info.plist key is missing, which would be a broken
///   build; it names a version rather than "unknown" so a log line is still greppable.
enum JrVersion {
  /// ★★★ THE PROTOCOL NUMBER (BRIEF-v11-compatibility §4, docs/PROTOCOL.md) — Jr's OWN, which
  ///     only rises when JR is updated. Sent as `&proto=N` on every socket, the preflight and the
  ///     radios list; a server whose minProto is above it refuses with `update-app`, a radio whose
  ///     minProto is above it is greyed out in the picker.
  static let proto = 1
  static let short: String =
    (Bundle.main.object(forInfoDictionaryKey: "CFBundleShortVersionString") as? String) ?? "11.0"
}


/// A DIRECT UberSDR client, running on the WATCH. No phone anywhere in the chain.
///
/// This is the whole question JR asks: today the phone holds these sockets, does the DSP,
/// decodes the audio, and hands the watch a finished picture. Here the watch does all of
/// it. The protocol is UberSDR's own, ported from `src/services/UberSDRClient.ts` and
/// `VibePowerModule.swift` — same endpoints, same frame formats, same session uuid shared
/// between the two sockets.
///
/// Hard-coded to one server on purpose. A spike that also has to be an app is a spike that
/// never gets finished.
@MainActor

final class UberClient: ObservableObject {

  /// The UberSDR host to connect to. Selectable now (was a hardcoded `static let`) so the
  /// instance picker can point the spike at any UberSDR server the user chooses.
  var host = "stuey3d.tunnel.ubersdr.org"

  // ── A MULTI-RADIO VibeServer (V3) ────────────────────────────────────────────
  //
  // ★★★ ON SUCH A SERVER EVERY RADIO LIVES BEHIND `/r/<id>/…`, and the front door itself owns no
  //     radio: ask IT for `/ws/user-spectrum` and it answers 503, which as a WebSocket handshake
  //     arrives as a bare close with nothing in it — identical to "server down". So the prefix is
  //     not decoration, it is the difference between connecting and appearing to be offline.
  // ★★ ONE PROPERTY, INSERTED BETWEEN HOST AND PATH, because every URL this client builds hangs
  //    off the same two pieces. Prefixing at each call site would be a list to keep in step for
  //    ever, and the first one forgotten is a failure that appears only on multi-radio servers —
  //    exactly the reasoning the SERVER uses for stripping it once on arrival rather than at each
  //    of its dozens of routes.
  /// "" for an ordinary server, or "/r/<id>" once a radio has been chosen.
  var radioPath = ""

  /// The radios behind a front door, published for the UI to offer. Empty when there is no choice
  /// to make — which includes a door with exactly one radio, resolved silently below.
  @Published var radioChoices: [VibeRadio] = []
  /// The machine's name, shown above that list.
  @Published var radioChoiceName = ""

  // ── VibeServer mode ──────────────────────────────────────────────────────────
  // VibeServer is VibeSDR's OWN phone-hosted server: the shim's UberSDR-style WS protocol, so the whole
  // SPECTRUM pipeline is reused unchanged. Only three things diverge, all behind these flags (which default
  // to exact UberSDR behaviour, so a plain UberSDR client is byte-identical to before):
  //   1. `secure` — VibeServer is plain ws:// on the LAN, UberSDR is wss://.
  //   2. `authSuffix` — VibeServer PIN via HMAC (see resolveVibeAuth); "&vs_nonce=…&vs_auth=…" on the URLs.
  //   3. `localAudio` — VibeServer audio is /ws/audio with ADPCM (self-seeded, mid-side stereo), not /ws Opus.
  // ── DAB (VibeServer only) ────────────────────────────────────────────────────
  //
  // ★★★ JR IS A DIFFERENT BEAST FROM THE PHONE HERE, and Stuart said exactly why: "Jr is a
  //     different beast as it will need a way to change block on DAB which the OWRX DAB screen
  //     never had. Also a way to get back out of DAB as OWRX auto picks DAB on a DAB profile and
  //     to get out of it choose a non DAB profile, we dont have that option."
  //     OWRX's DAB is a PROFILE — the ensemble is whatever the owner configured, you leave it by
  //     picking another profile, and there is no block to choose. A VibeServer's is a MODE this
  //     client turns on and off, and the block is ours to pick. So both doors have to be built,
  //     because on a VibeServer neither exists anywhere else.
  //
  // ★★ The server owns the dial in DAB: it sets the block centre and the sample rate itself and
  //    refuses `tune` and `zoom` for as long as it decodes. Nothing here tunes.

  /// The receiver can do DAB at all — from /vibeserver.json, which is the ONLY thing that knows the
  /// effective limits (the tunable set after the owner's lists, and the rate it will really run).
  @Published var dabAvailable = false
  /// We are in DAB now.
  @Published var dabActive = false
  /// Index into `Self.dabBlocks` of the block being decoded or asked for.
  @Published var dabBlockIndex = -1
  /// The block we last ASKED for, and when — so a `dab` report still in flight from the multiplex
  /// we just left can be dropped instead of adopted. See the filter in the `dab` handler.
  /// ★★★ WHAT THE SERVER HAS HEARD, PER BLOCK — filled from the `blocks` map on the `dab` message.
  ///  @Published so the picker redraws when a newly-decoded ensemble is remembered mid-session.
  @Published var dabBlockNamesV: [String: String] = [:]
  private var dabWantIndex = -1
  private var dabWantAt: TimeInterval = 0
  /// The server's refusal, when it could not start. An explanation, not an error.
  @Published var dabRefusal = ""
  @Published var dabProgrammesV: [DabProgramme] = []
  @Published var dabEnsembleV = ""
  @Published var dabActiveSid = -1
  @Published var dabLocked = false
  /// The service's Dynamic Label — the "now playing" line, which on the wrist is most of the point.
  @Published var dabDls = ""
  /* ★★★ THIS SERVER CANNOT DECODE DAB+, so the tuned service will be silent. MEASURED, not
   *  inferred: `aacServerSide` is the server's own report of whether its platform AAC decoder
   *  opened, and `sfTried` says a DAB+ super frame is actually being received — both from the
   *  decoder, neither derived here. Without this the listener gets a locked multiplex, a full
   *  service list, a moving DLS and no sound, which reads as a broken app. */
  @Published var dabNoServerDecoder = false

  /// Band III, mirroring vibe_dab_channels.h and the phone's dabBlocks.ts. ★ The OFFSET blocks
  /// 10N/11N/12N are easy to leave out of a hand-typed list and are genuinely on air.
  static let dabBlocks: [(name: String, hz: Double)] = [
    ("5A", 174_928_000), ("5B", 176_640_000), ("5C", 178_352_000), ("5D", 180_064_000),
    ("6A", 181_936_000), ("6B", 183_648_000), ("6C", 185_360_000), ("6D", 187_072_000),
    ("7A", 188_928_000), ("7B", 190_640_000), ("7C", 192_352_000), ("7D", 194_064_000),
    ("8A", 195_936_000), ("8B", 197_648_000), ("8C", 199_360_000), ("8D", 201_072_000),
    ("9A", 202_928_000), ("9B", 204_640_000), ("9C", 206_352_000), ("9D", 208_064_000),
    ("10A", 209_936_000), ("10N", 210_096_000), ("10B", 211_648_000), ("10C", 213_360_000), ("10D", 215_072_000),
    ("11A", 216_928_000), ("11N", 217_088_000), ("11B", 218_640_000), ("11C", 220_352_000), ("11D", 222_064_000),
    ("12A", 223_936_000), ("12N", 224_096_000), ("12B", 225_648_000), ("12C", 227_360_000), ("12D", 229_072_000),
    ("13A", 230_784_000), ("13B", 232_496_000), ("13C", 234_208_000), ("13D", 235_776_000),
    ("13E", 237_488_000), ("13F", 239_200_000),
  ]

  /// The remembered block, per SERVER — a listener who was on 12B yesterday wants 12B today, and
  /// re-scanning Band III from 5A to find it is a minute of nothing on a watch.
  private var dabBlockKey: String { "jr.dabBlock." + host + radioPath }   // ★ per server AND radio

  /// Enter or leave DAB. `block` nil = the remembered one (or 5A on a first visit).
  func setDab(_ on: Bool, block: Int? = nil) {
    guard isVibe else { return }
    /* ★★★ HOLD THE SELF-HEAL THROUGH A DAB TRANSITION. Entering, leaving or changing a multiplex
     *  has seconds where frames arrive and nothing plays yet (acquisition, then priming) — which
     *  is exactly the self-heal's "receiving, not playing" fault. The web client has held for
     *  every DAB action since the self-heal went in; Jr never did, so on the Sony (2026-09-29)
     *  entering 7D rebuilt the audio (the crack), then reopened the audio socket mid-acquisition,
     *  and kept at it until audio stopped for good — watchOS suspended Jr, the heartbeat stopped,
     *  and the server released the session. 15 s, not the web's 6: a 32-bit server can take that
     *  long to lock a multiplex, and a hold only delays a genuine repair, it never prevents one. */
    heal.hold(now: ProcessInfo.processInfo.systemUptime, seconds: 15)
    if !on {
      specSock.send(json: ["type": "dab", "on": 0])
      dabActive = false; dabProgrammesV = []; dabEnsembleV = ""; dabActiveSid = -1
      dabLocked = false; dabDls = ""; dabRefusal = ""
      return
    }
    var i = block ?? dabBlockIndex
    if i < 0 {
      let saved = UserDefaults.standard.string(forKey: dabBlockKey) ?? ""
      i = Self.dabBlocks.firstIndex { $0.name == saved } ?? 0
    }
    i = max(0, min(Self.dabBlocks.count - 1, i))
    dabBlockIndex = i
    dabWantIndex = i                                    // ★ arm the stale-report filter
    dabWantAt = ProcessInfo.processInfo.systemUptime
    dabRefusal = ""
    UserDefaults.standard.set(Self.dabBlocks[i].name, forKey: dabBlockKey)
    specSock.send(json: ["type": "dab", "on": 1, "channel": i])
    dabActive = true
  }

  /// Step to another multiplex WITHOUT leaving DAB — the one door the server's hold leaves open.
  /// ★ Wraps: Band III is a ring on a crown, and stopping dead at 13F on a watch feels broken.
  func stepDabBlock(_ delta: Int) {
    guard isVibe, dabActive, delta != 0 else { return }
    let n = Self.dabBlocks.count
    let cur = dabBlockIndex < 0 ? 0 : dabBlockIndex
    // ★ The list is cleared here rather than when the next `dab` arrives: the previous mux's
    //   services are not this one's, and a stale list you can TAP is worse than an empty one.
    dabProgrammesV = []; dabEnsembleV = ""; dabActiveSid = -1; dabLocked = false; dabDls = ""
    setDab(true, block: ((cur + delta) % n + n) % n)
  }

  /// Switch service inside the tuned multiplex — no retune, no re-acquire.
  func selectDabSid(_ sid: Int) {
    guard isVibe, dabActive else { return }
    heal.hold(now: ProcessInfo.processInfo.systemUptime, seconds: 6)   // ★ as the web client — see setDab
    specSock.send(json: ["type": "dab_service", "sid": sid])
    dabActiveSid = sid
  }

  /// True for a VibeServer connection.
  var isVibe = false
  /// wss (UberSDR) vs ws (VibeServer LAN).
  var secure = true
  /// The PIN, if the VibeServer requires one (resolved to `authSuffix` during connect).
  var vibePin = ""
  /// ★★ SET WHEN THE SERVER WANTS A PIN AND WE HAVEN'T GOT A WORKING ONE.
  ///
  /// A missing PIN used to be indistinguishable from a bad link: the server issues
  /// a nonce regardless, so we HMAC'd it with an EMPTY key, opened the sockets with
  /// a token that could only be rejected, and then RETRIED — leaving the user on
  /// "authenticating…" then "reconnecting" with nothing ever asking for a PIN.
  /// Stuart could only get onto the Moto by turning its PIN off (2026-07-28).
  ///
  /// The prompt existed, but only on the mDNS path (`ad.pinRequired`), so a
  /// favourite or a typed IP — the only routes that work over Bluetooth — had no
  /// way in at all. This flag is what the UI watches, whichever route was used.
  @Published var needsPin = false
  private var authSuffix = ""
  /// ★ Admin OVERRIDE credentials, which must ride the CONNECT URL — the slot is
  /// claimed before any socket message could arrive, so `admin_unlock` is too late
  /// for a server that is already telling us "busy". Challenge-response, never the
  /// password: HMAC(secret, nonce), same VsAuth as the PIN, so it inherits the
  /// brute-force lockout too.
  private var adminSuffix = ""
  /// ★★★ DID SOMEBODY ASK TO INTERRUPT, OR ARE WE JUST RECONNECTING? The server evicts the current
  ///     listener whenever a connection arrives holding admin — right for a takeover, wrong for
  ///     everything else, because `adminSuffix` above is replayed on EVERY reconnect. Two of the
  ///     owner's clients on one radio then took it off each other for as long as both were open.
  /// ★★ One-shot: set by `takeOverWithAdmin`, cleared the moment we are connected. Everything else
  ///    sends 0 — still admin, still unlocked, but nobody is displaced.
  /// ★ Absent means "may evict", so this changes nothing against an older server.
  private var takeoverIntent = false
  /// The credential as it goes on the wire. Both sockets must use THIS, not `adminSuffix`:
  /// whichever arrives first is the one that would evict, so a disagreement would make the
  /// outcome depend on which won the race.
  private var adminWire: String {
    adminSuffix.isEmpty ? "" : "\(adminSuffix)&vs_takeover=\(takeoverIntent ? "1" : "0")"
  }
  /// ★★ THE CROSS-PROCESS CREDENTIAL. A nonce+HMAC is only meaningful to the process that issued
  ///    the nonce, and every radio behind a front door is its own process. This is what travels.
  private var adminTicket = ""
  /// ★★★ IS THIS RADIO IN USE? Keyed by radio id, so the picker can say so BEFORE you open one.
  ///     Without it the only way to find out was to take a seat on the radio and be told — which
  ///     on a single-user receiver means displacing whoever is on it, or being refused, to answer
  ///     a question the door could have answered (Stuart, 2026-08-15: "the radio selection screen
  ///     should show if in use or not without having to go into it").
  /// ★ Absent = not known yet, which is deliberately different from "free": each radio is its own
  ///   process and one that is slow or down should not be drawn as available.
  @Published var radioBusy: [String: Bool] = [:]
  private var ticketRenewTask: Task<Void, Never>?
  /// ★ One string, so the log cannot show two different names for the same app. Mirrors the value
  ///   the /connection POST already sends.
  // ★ Jr names itself SEPARATELY from the phone — it is its own app with its own version, and an
  //   operator reading a connection log wants to know which of the two arrived. Bumped with the
  //   phone release because they ship together; only the version ever moves, because operators
  //   write filter rules against this string.
  private let jrUserAgent = "VibeSDR Jr/\(JrVersion.short) (watchOS)"
  /// The server is serving somebody else. Terminal until the user retries or takes
  /// over — NOT a reconnect loop, which would just hammer a busy receiver.
  @Published var serverBusy = false
  /// …and the owner has set an admin password, so a takeover is even possible.
  @Published var takeoverPossible = false
  private var scheme: String { secure ? "wss" : "ws" }
  private var vibeAdopted = false      // adopted the server's tune on the first config yet?
  /// ★ What the server said about listener capacity, from /vibeserver.json before connecting.
  private var vibeMaxUsers = 0
  /**
   * ★★★ IS THIS A DIAL OTHER PEOPLE ARE LISTENING TO? `dialMode` answers it properly, but it only
   *     arrives in the `dial` message AFTER the sockets are open — far too late to decide whether
   *     to assert a saved tune. `maxUsers` is known BEFORE connecting, and on one radio more than
   *     one listener can only mean they share a VFO.
   *  ★ A locked radio (individual VFOs in a fixed window) is caught by this too and loses its
   *    saved tune to the server's own spot. Small and recoverable; moving a room full of people
   *    off their station is not.
   */
  private var vibeSharedByCount: Bool { isVibe && (sharedDial || vibeMaxUsers > 1) }
  private var vibeRestored = false     // did we restore + assert a SAVED tune for this host?

  /// Per-host tune memory (VibeServer only) — so it reopens where you left it, not the 648 kHz/AM default.
  private var vibeStateKey: String { "vibe.tune.\(host)" }
  /// ★ The last squelch sent to THIS host, dBFS (−100 = off) — remembered with the tune (GitHub #28:
  ///   frequency and mode came back, the squelch did not, so NFM opened at full noise every launch).
  private(set) var savedSquelchDb = -100.0
  /// ★★★ ON/OFF IN WORDS, NOT OUT OF THE NUMBER (2026-10-14). "-100 or below = off" sat inside the range
  ///     of real thresholds: an Airspy HF+'s quiet airband channel reads about -110 dBFS, so a needle
  ///     placed just above its noise went out as OFF and the gate never closed (the phone's auto squelch
  ///     hit the same wall). The server reads `on` (vibe_squelch_msg.h); an older one ignores it and
  ///     keeps its old rule, so nothing gets worse there.
  private(set) var savedSquelchOn = false
  /// Bumped when a remembered squelch is restored, so SpikeLink can move its needle to match.
  @Published private(set) var squelchRestoreSeq = 0
  private func saveVibeState() {
    guard isVibe, frequency > 0 else { return }
    UserDefaults.standard.set(["f": frequency, "m": mode, "q": savedSquelchDb, "qOn": savedSquelchOn], forKey: vibeStateKey)
  }
  private func restoreVibeState() {
    guard isVibe, let s = UserDefaults.standard.dictionary(forKey: vibeStateKey),
          let f = s["f"] as? Double, f > 0 else { return }
    frequency = f
    if let m = s["m"] as? String { mode = m; if let bw = Self.modeBW[m] { bwLow = bw.low; bwHigh = bw.high } }
    if let q = s["q"] as? Double { savedSquelchDb = q } else { savedSquelchDb = -100 }
    // ★ Saved before `qOn` existed: -100 or below was the only way to store OFF.
    if let on = s["qOn"] as? Bool { savedSquelchOn = on && savedSquelchDb.isFinite } else { savedSquelchOn = savedSquelchDb > -100 }
    vibeRestored = true
  }
  /// Per-host RTL-SDR memory (VibeServer only) — gain/bias-T/AGC/ppm/rate/de-emphasis, so the dongle comes
  /// back the way you left it instead of wanting a re-dial on every connect.
  private var vibeHwKey: String { "vibe.hw.\(host)" }
  private var vibeHwRestoring = false    // suppress save-on-set while we replay the saved values
  /// ★ Has this socket stated the saved de-emphasis yet? See restoreVibeHw — once per socket, then the server's word.
  private var deemphStated = false
  private func saveVibeHw() {
    guard isVibe, !vibeHwRestoring else { return }
    UserDefaults.standard.set(["auto": gainAuto, "gain": gainValue, "biasT": biasT,
                               "agc": agc, "ppm": ppm, "rate": sampleRate, "deemph": deemph,
                               "rfnotch": rspRfNotch, "dabnotch": rspDabNotch],
                              forKey: vibeHwKey)
  }
  /// Replay the saved settings. Driven by `hwinfo` rather than by connect because the gain steps and capture
  /// rates are SERVER-declared — asserting a value this dongle can't do would just be refused, and the host
  /// may have pinned the rate. Re-runs on every `hwinfo`, so a reconnect (the weak point over Bluetooth) puts
  /// the radio back rather than leaving it on the server's defaults.
  private func restoreVibeHw() {
    guard isVibe, let s = UserDefaults.standard.dictionary(forKey: vibeHwKey) else { return }
    vibeHwRestoring = true
    defer { vibeHwRestoring = false }

    if let v = s["agc"]    as? Bool, v != agc    { setAgc(v) }
    if let v = s["biasT"]  as? Bool, v != biasT  { setBiasT(v) }
    if let v = s["ppm"]    as? Int,  v != ppm    { setPpm(v) }
    /* ★★★ DE-EMPHASIS IS STATED ONCE PER SOCKET, THEN THE SERVER'S REPORT IS SHOWN (2026-10-17). This ran on
     *  EVERY hwinfo and compared against Jr's own mirror, never the server: on a shared dial, when somebody
     *  else changed it, Jr went on showing its old value — the same disagreement the phone had ("it still
     *  showed 75 but i think it was running 50", Stuart). From 11.0.4 the server reports `deemph`
     *  (onHwInfo adopts it); the listener's remembered choice for this host is said once, on connect. */
    if !deemphStated {
      deemphStated = true
      if let v = s["deemph"] as? Int, v != deemph { setDeemph(v) }
    }
    // ★ Restore the notch PREFERENCE even on a radio that lacks them — the user may move
    //   between servers, and a setting silently dropped is a setting that never comes back.
    //   pushAllRadioSettings() gates the actual send on the advertised capability.
    if let v = s["rfnotch"]  as? Bool { rspRfNotch  = v }
    if let v = s["dabnotch"] as? Bool { rspDabNotch = v }

    /* ★★★ THE CAPTURE RATE IS NO LONGER RESTORED, AND MUST NOT BE.
     *
     *  This pushed the saved rate at the server, and restoreVibeHw runs on EVERY hwinfo — so the
     *  watch periodically asserted its own remembered span at a live receiver with nobody touching
     *  the control. On a shared radio that re-spans it under everyone already listening; on
     *  somebody else's it is a stranger changing their hardware. The rate now comes the other way:
     *  hwinfo carries `rateNow` and we adopt it (see the parser above).
     *  ★★ The rest of this function is a different case and stays. Gain, bias-T, ppm and the
     *     notches are settings a listener legitimately chooses FOR THEMSELVES on arrival — but the
     *     gain half deserves the same scrutiny one day, because `gainNow` exists for exactly this
     *     reason and this function still pushes over it. Not tonight, and not silently: noted.
     *  ★ `rate` is left in the saved dictionary deliberately, so an older build of this app that
     *    still reads it is not confused by the key vanishing. */
    /* ★★★ THE GAIN IS NO LONGER RESTORED EITHER, for the same reason the rate is not.
     *
     *  This pushed the gain saved for this host, and restoreVibeHw runs on EVERY hwinfo — so the
     *  wrist repeatedly imposed its own remembered gain on a radio it may not own, overriding the
     *  owner's resting setting and, on a shared receiver, re-gaining it under everyone already
     *  listening. It is the fault the app fixed in August ("I set the RTL-SDR on the server to
     *  return to 12.5db but when I opened it in the app it was at 29.7db") and this reader was
     *  missed. The gain now comes the other way: hwinfo carries `gainNow` and we adopt it.
     *
     *  ★★ AND IT WAS THE WORSE HALF OF THE PAIR. A wrong RATE is a wrong span, which is visible;
     *     a wrong GAIN is a radio quietly overloaded or deaf, which reads as bad reception and
     *     sends somebody hunting an aerial fault. Stuart, 2026-09-11: "fix Jr's gain etc".
     *
     *  ★ `auto`/`gain` stay in the saved dictionary deliberately, so an older build of this app
     *    that still reads them is not confused by the keys vanishing.
     *  ★ bias-T, ppm and the notches above are left: every one of them is admin-gated on the
     *    server, so a receiver that is not yours refuses them outright rather than being changed
     *    by a passing listener. They are settings for a radio you own. */
  }

  private let adpcmL = ImaAdpcmDecoder()   // VibeServer audio: mid / left channel
  private let adpcmR = ImaAdpcmDecoder()   // side / right channel
  /// Server-advertised capabilities from the `hwinfo` message (offered capture rates + the owner's FFT/FPS
  /// ceiling). The adaptive-quality loop clamps to `maxFftRate`.
  @Published var offeredRates: [Int] = []
  @Published var offeredGains: [Int] = []      // tuner gain steps (tenths of dB) from hwinfo
  /// ★★★ THE GAINS THE SERVER WILL ACTUALLY ACCEPT — offeredGains minus everything above the
  /// owner's ceiling. This was wrong before the HackRF existed: the crown ran the whole tuner
  /// table while the server clamped every step above the limit, so the cell read the hardware's
  /// maximum and the radio sat at the cap. Anything that drives a gain control must use THIS,
  /// not offeredGains.
  /// ★ Never returns empty while there are gains: a very low cap must leave a working control
  /// rather than a dead one, and the lowest step is always permitted.
  /// ★★★ IS THIS RADIO SITTING DEAF? A receiver at minimum gain looks EXACTLY like a broken one —
  /// flat waterfall, nothing on it — and the HackRF makes that ordinary rather than rare: every
  /// stage opens at ZERO by design, so a fresh server is deaf until somebody raises it and the
  /// previous listener can leave it that way. Stuart: "dont want people connecting to a server
  /// seeing a flat spectrum thinking this is fucked and then leaving."
  /// ★★ ONLY WHERE THE GAIN IS MANUAL. A radio whose AGC is running is not deaf, it is being
  /// driven, and saying otherwise would be crying wolf on every ordinary connection.
  /// ★ The RSP and HF+ are deliberately out: both normally run their own AGC, and "minimum gain"
  /// on them means a max IF gain REDUCTION or a max attenuator — different quantities, worth
  /// measuring on hardware before claiming.
  var gainIsAtMinimum: Bool {
    if radioDriver == "hackrf" { return hrfLna == 0 && hrfVga == 0 }
    guard !gainAuto, let lowest = offeredGains.min() else { return false }
    return gainValue <= Double(lowest)
  }

  var permittedGains: [Int] {
    guard gainCap >= 0, !offeredGains.isEmpty else { return offeredGains }
    let ok = offeredGains.filter { $0 <= gainCap }
    return ok.isEmpty ? [offeredGains[0]] : ok
  }
  @Published var lockedRate = 0                // >0 = the host pinned the capture rate; hide the picker
  /// ★ The owner has FORCED the AGC on: a listener may not set a gain at all. The server has
  ///   always sent this and the web client has always read it — Jr and the phone never did, so
  ///   both offered a gain the server refuses. Same rule as `lockedRate` above.
  @Published var agcLocked = false
  /// ★★★ THE OWNER'S GAIN CEILING for the frequency in use, TENTHS of a dB, -1 = none.
  /// ★★★ The server clamps whatever arrives (the hackrf_control and gain handlers), so this is
  /// not the enforcement — it is what stops the WATCH LYING. Without it the crown runs to the
  /// hardware maximum, the cell reads 40 dB and the radio is at 20. Stuart: "cant have a client
  /// saying they are max gain when the server is limiting them." Same contract as agcLocked.
  /// ★ Frequency-dependent, so it moves on a retune — live state, not a property of the radio.
  @Published var gainCap = -1
  /// The ceiling in WHOLE dB, floored — never rounded up, which would offer a decibel the
  /// server then refuses. -1 = no limit.
  var gainCapDb: Int { gainCap >= 0 ? gainCap / 10 : -1 }
  /// ★★★ ONE SHARED BUDGET. Both HackRF stages sit AFTER the mixer, so LNA + VGA together is what
  /// drives the 8-bit converter; capping them separately would permit twice the owner's limit.
  /// Each ceiling is the cap minus what the other stage is using.
  var hrfLnaMax: Int { gainCapDb < 0 ? 40 : max(0, min(40, gainCapDb - hrfVga)) }
  var hrfVgaMax: Int { gainCapDb < 0 ? 62 : max(0, min(62, gainCapDb - hrfLna)) }
  // ── Owner policy: session limit + admin lock ────────────────────────────────
  /// ★ The server ENFORCES both of these; the client's job is to SAY SO. A limit
  /// nobody is told about reads as a crash, and controls that are locked but drawn
  /// normally read as a broken radio ("all controls for the SDR still present").
  /// Both arrive on the config message — the shim advertises them precisely so a
  /// client need not guess.
  @Published var sessionLimitMin = 0           // owner's per-listener limit, minutes (0 = none)
  @Published var sessionSecsLeft = -1          // -1 = no limit, or we are exempt (loopback/admin)
  @Published var adminSet = false              // the owner has set an admin password
  @Published var adminOk = false               // …and we are through it
  // ── Which radio the server actually has ─────────────────────────────────────
  @Published var radioDriver = ""              // "rtl" | "sdrplay" | "airspyhf"
  @Published var radioModel = ""               // e.g. "RSPdx", "Airspy HF+ Discovery"
  @Published var radioHasBiasT = true
  // Per-radio gain capability, straight from the server's advert.
  @Published var lnaStates = 0                 // SDRplay: LNA states AT THIS FREQUENCY (see rspstat)
  /** ★ Automatic notching: the SERVER picks the notches from the tuned frequency and refuses a
   *  listener's. A toggle it will refuse must not be offered as live. */
  @Published var rspAutoNotch = false
  /** ★ Whether listeners are allowed the notches at all (the owner's choice). */
  @Published var rspUserNotch = true
  /** ★ OUR RF loop — steps the LNA from where the radio's own IF AGC settles. */
  @Published var rspRfAgc = false
  /** ★ What the IF AGC aims the level at, dBFS. The SERVER moves this on its own (DAB drops it to
   *  −40 for OFDM headroom), so it is live state, never a remembered control position. */
  @Published var rspAgcSet = -30
  /** ★ The SDRplay gain API has frozen: every gain figure is stale and a reset is available. */
  @Published var rspGainStuck = false
  @Published var ifGrMin = 20                  // SDRplay: IF gain-reduction range, dB
  @Published var ifGrMax = 59
  @Published var attSteps = 0                  // Airspy HF+: attenuator positions (9 = 0..8)
  @Published var attStepDb = 6                 // …dB per step
  @Published var hasPreamp = false             // HF+ +6 dB preamp
  @Published var hasRadioAgc = false           // HF+ own AGC
  // Current per-radio gain state (what we last sent — the server does not echo these back).
  @Published var rspLna = 0
  /* ★★★ HackRF stages — and every one opens at ZERO with the amp and bias-T OFF. Stuart: "the
   *   hackrf MUST DEFAULT TO 0 GAIN AND PREAMP, those things have a bad habit of blowing up
   *   their preamps." The server opens the same way and restores NO saved preference into the
   *   amp or the bias-T, because safe on one aerial is not safe on the next — so these must not
   *   be persisted by saveVibeHw() either. */
  @Published var hrfAmp = false
  @Published var hrfLna = 0
  @Published var hrfVga = 0
  @Published var hrfBiasT = false
  @Published var rspIfGr = 40
  @Published var rspIfAgc = true
  /// The RSP's broadcast notches, and whether this model actually has them.
  @Published var rspRfNotch = false
  @Published var rspDabNotch = false
  @Published var radioHasRfNotch = false
  @Published var radioHasDabNotch = false
  @Published var ahfAtt = 0
  @Published var ahfPreamp = false
  @Published var ahfAgc = true
  /// ★ True once the USER has actually set one of these controls in this session.
  /// Until then we have nothing worth asserting and must leave the radio alone.
  private var radioDirty = false
  /// Live from the server's `rspstat`: total system gain and the overload flag.
  /// The owner took this receiver. Terminal — never auto-retried.
  @Published var evicted = false
  /// Our slot expired (server said so). Terminal.
  @Published var sessionEnded = false
  /// Refused because we came back inside our cooldown. Terminal.
  @Published var cooldownRefused = false
  /// Seconds before we may return — the server's number, not a guess.
  @Published var cooldownSecs = 0
  /// ★★ The owner pressed DISCONNECT on us (or we came back inside that cool-off). Terminal —
  /// the server refuses this session until `kickedSecs` have passed. (Stuart, 2026-11-01.)
  @Published var kicked = false
  @Published var kickedSecs = 0
  /// The owner BLOCKED this address. Terminal, with nothing to wait for.
  @Published var banned = false
  @Published var sysGainDb = 0.0
  /// ★★ The RSP's gain loop is still SETTLING — from rspstat. Until this clears, the gain
  /// figures above it are a loop in motion, not a reading. Stuart asked for the controls to be
  /// cycled behind an initialising state on connect so the AGC cannot come up stuck, which is a
  /// bug that has bitten twice; this is the visible half of that.
  @Published var radioSettling = false
  @Published var rspOverload = false
  /// Human name for the hardware sheet's header.
  var radioName: String {
    if radioModel.isEmpty { return radioDriver == "rtl" ? "RTL-SDR" : "—" }
    return radioDriver == "sdrplay" ? "SDRplay \(radioModel)" : radioModel
  }
  /// ★ A dongle's single gain slider is meaningless on an RSP, and an HF+ has NO
  /// variable gain stage. Hide, rather than offer a control whose label lies.
  /// ★★ hackrf joins the exclusion for a THIRD distinct reason: it has three manual stages and
  /// no single gain at all, so a dongle's one slider would be driving nothing. Named drivers
  /// rather than "not an RSP and not an HF+" — the else-means-dongle shape has produced a bug
  /// every single time a new radio appeared.
  var radioHasSimpleGain: Bool {
    radioDriver != "sdrplay" && radioDriver != "airspyhf" && radioDriver != "hackrf"
  }
  /// PPM is an RTL trim. The HF+ calibrates in parts per BILLION and the RSP has its
  /// own scheme — two correction controls disagreeing about units is exactly the
  /// "which one is real?" confusion to avoid.
  /// ★★ hackrf excluded too, and this one is measurable rather than a matter of taste: the
  /// server's setPpm() returns early on `!p->dev` — the LIBRTLSDR handle — so on a HackRF it
  /// does nothing at all. Offering the trim would be offering a control whose every use is a
  /// no-op, which is the fault AGENTS.md names outright.
  var radioHasPpm: Bool {
    radioDriver != "sdrplay" && radioDriver != "airspyhf" && radioDriver != "hackrf"
  }
  @Published var maxFftRate = 0

  // ── VibeServer hardware controls (the client drives the radio over the spectrum WS) ──
  @Published var gainAuto = true
  @Published var gainValue = 0.0               // tenths of dB
  @Published var biasT = false
  @Published var agc = false
  @Published var ppm = 0
  @Published var sampleRate = 0                // current capture rate (= spectrum span)
  @Published var deemph = 50                   // FM de-emphasis µs (50 EU / 75 Americas / 0 off)
  // ★★★ THE BROADCAST-FM TREATMENTS (VibeServer 3.1). FOUR FAULTS, FOUR SWITCHES, and they are not
  //     interchangeable: NR answers continuous NOISE, IMS a REFLECTION too weak for CEQ, CEQ a REFLECTION,
  //     NB IMPULSES. (IMS blends L-R by measured multipath depth as of 2026-08-25; the IF
  //     narrowing it once did is auto bandwidth's adjacent-channel arm, and the dB below is its.) Measured on the server they want OPPOSITE actions — narrowing the IF costs up to
  //     10 dB against noise and gains 10 dB against a close neighbour — so one combined control
  //     would be actively wrong.
  // ★★ Default TRUE, matching the server: each only acts when its own measurements say it will
  //    help, so a listener who never opens this sheet gets the better sound. And the RADIO is the
  //    authority — these are re-rendered from hwinfo, because they are sticky AND shared with
  //    every other listener on that receiver.
  @Published var fmNr  = true
  @Published var fmIms = true
  @Published var fmCeq = true
  @Published var fmNb  = true
  /// ★ The audio-menu NOISE BLANKER (every mode but WFM) — the phone and web's `nbx`. Off until
  ///   chosen, as on both of them; reported by the server once it exists there.
  @Published var fmNbx = false
  /// True once the server has reported any of them — an older VibeServer never does, and Jr then
  /// draws no controls rather than offering ones that cannot work.
  @Published var hasFmDsp = false
  var hasHardwareControls: Bool { isVibe }

  // ── ★★★ AN ICOM TRANSCEIVER (hwinfo.radio.driver "icom", RECEIVE ONLY) ─────────────────────────────
  // docs/ICOM-SUPPORT-PLAN.md "hwinfo + wire contract for clients (built)"; the rules are IcomRadio.swift's, ported
  // from src/services/icomRadio.ts. An IC-7300 is not an IQ radio: the waterfall is the radio's own 475-point scope,
  // the audio is the radio's own demodulator, and the radio IS the dial — its owner's hand moves it, and a client
  // follows. Every IQ control (gain, rate, VibeAGC, IF, RDS, DAB, our squelch, the FM DSP) is hidden, not dimmed.
  /// The radio, as hwinfo described it and the status line has since updated it. nil = not an Icom.
  @Published var icom: IcomRadio? = nil
  /// The S-meter from the `{"type":"icom"}` line, dB over S9. nil = not read yet.
  @Published var icomSDb: Double? = nil
  /// ★ `config.icom` — on every config, so the fact is known even when a config beats hwinfo to the wire.
  private var configSaysIcom = false
  /// True on an Icom. Branch on THIS before any default ("else means dongle").
  var isIcom: Bool { icom != nil || configSaysIcom || icomRemembered }
  /// ★★ REMEMBERED PER RADIO, because the first decisions are made before hwinfo arrives: whether to assert a
  ///    saved tune on connect (never, on an Icom — a resume must not retune a stranger's transceiver) and which
  ///    span the subscribe asks for. Cleared the moment hwinfo names another radio.
  private var icomKey: String { "vibe.icom.\(host)\(radioPath)" }
  private var icomRemembered: Bool { UserDefaults.standard.bool(forKey: icomKey) }
  /// ★★ This radio has said what it is at least once (a config or hwinfo arrived), remembered per radio — so a later
  ///    connect knows before the first message whether it may send its view at once (IcomRadio.sendViewAtOpen).
  private var seenKey: String { "vibe.seen.\(host)\(radioPath)" }
  private var radioSeen: Bool { UserDefaults.standard.bool(forKey: seenKey) }
  /// ★ The first-ever connect held its view back until the first config said what the radio is; this is it.
  private var heldFirstViewBinBw: Double? = nil
  /// ★ Under the OWNER LOCK ("Listeners follow the radio", default ON) only a SIGNED-IN admin may tune, change
  ///   mode, FIL or span — `adminOk` is this socket's sign-in, exactly what the server judges.
  var icomFollowLocked: Bool {
    guard let ic = icom else { return false }
    return !ic.mayTune(admin: adminOk)
  }
  /// A refusal to put on the wrist, with a sequence number SpikeLink watches (one notice per bump).
  private(set) var icomNotice = ""
  @Published private(set) var icomNoticeSeq = 0
  private var icomNoticeAt: Double = -100
  /// ★★ ONE NOTICE PER 4 s — the app's rule. A crown spin under the owner lock is a refusal per detent; a pill
  ///    per detent would be noise, and the server would send one per tune.
  private func icomSay(_ text: String) {
    let now = ProcessInfo.processInfo.systemUptime
    guard now - icomNoticeAt > 4 else { return }
    icomNoticeAt = now
    icomNotice = text
    icomNoticeSeq &+= 1
  }
  /// ★ Refused HERE, before anything moves or is sent, while the owner lock holds this listener — the readout must
  ///   not wander off and snap back 1.5 s later. Returns true when it refused.
  private func icomRefused() -> Bool {
    guard icomFollowLocked else { return false }
    icomSay(IcomRadio.followNote)
    return true
  }
  /// The radio's state changed (hwinfo or the status line): the passband DRAWN for its FIL follows it — written,
  /// never sent — and the mode mirrors the radio's, in the client vocabulary the passband lines use.
  private func applyIcomState() {
    guard let ic = icom else { return }
    if !ic.modeNow.isEmpty, ProcessInfo.processInfo.systemUptime - lastLocalTuneAt > 1.5 {
      let cm = IcomRadio.clientMode(ic.modeNow)
      if cm != mode { mode = cm }
    }
    let d = Self.modeBW[mode] ?? (low: -1_500, high: 1_500)
    if let pb = ic.passband(defaultLow: d.low, defaultHigh: d.high) {
      if bwLow != pb.low { bwLow = pb.low }
      if bwHigh != pb.high { bwHigh = pb.high }
    }
  }
  /// ★ The radio sends no sweeps ON PURPOSE while it transmits or is off CI-V — not a dead link: no re-subscribe,
  ///   no reconnect, no audio self-heal.
  var icomQuiet: Bool { icom?.quiet ?? false }
  /// The radio's own mode by its own name — "USB-D", "RTTY-R". Picked from the radio's list, sent as icom_control.
  func setIcomMode(_ radioMode: String) {
    guard let ic = icom, !icomRefused(), !(sharedDial && dialTuneLocked) else { return }
    if let m = ic.controlMessage(mode: radioMode) { specSock.send(json: m) }   // ★ lit by the radio's answer, never by this tap
  }
  /// FIL1/2/3, from the radio's list.
  func setIcomFil(_ fil: Int) {
    guard let ic = icom, !icomRefused(), !(sharedDial && dialTuneLocked) else { return }
    if let m = ic.controlMessage(fil: fil) { specSock.send(json: m) }
  }

  private func onHwInfo(_ j: [String: Any]) {
    // ★★ SESSION LIMIT AND ADMIN STATE RIDE **HWINFO**, not config. I read them off
    // `config` first and nothing ever appeared — no notice, no countdown, no lock —
    // because that message simply does not carry them (local_sdr_shim.cpp builds
    // them into `{"type":"hwinfo",…}`). A field parsed from the wrong message is
    // silent: no error, no warning, just a feature that never happens.
    if let n = (j["sessionLimitMin"] as? NSNumber)?.intValue { sessionLimitMin = n }
    if let n = (j["sessionSecsLeft"] as? NSNumber)?.intValue { sessionSecsLeft = n }
    /* ★★★ AN ICOM? Decided FIRST, because it decides what everything below may mean: the generic hwinfo fields
     *  outside `radio` (gains, gainNow, rates, rateNow, agc, deemph, the FM DSP …) are still sent on an Icom and
     *  mean NOTHING there (contract: "ignore them when radio.driver === icom"). */
    if let r = j["radio"] as? [String: Any] {
      UserDefaults.standard.set(true, forKey: seenKey)
      icom = IcomRadio.parse(r)
      if icom != nil {
        UserDefaults.standard.set(true, forKey: icomKey)
        applyIcomState()
      } else {
        icomSDb = nil
        UserDefaults.standard.removeObject(forKey: icomKey)
      }
    }
    if let b = j["adminOk"] as? Bool { adminOk = b }   // ★ before the gate below: the owner lock asks it
    let onIcom = icom != nil
    if onIcom { hasFmDsp = false }
    // ★★ THE SERVER'S WORD ON ITS OWN DSP — sticky AND shared, so what this watch last asked for is
    //    irrelevant. Receiving any of them is also what REVEALS the controls: an older VibeServer,
    //    or a backend without them, never sends them and Jr draws nothing.
    if !onIcom, j["wsp"] != nil || j["ims"] != nil || j["ceq"] != nil || j["nb"] != nil {
      hasFmDsp = true
      // ★ Absent means an older server that HAS the treatment but does not talk about it, so the
      //   default is ON rather than OFF — the same rule the phone and the browser use.
      fmNr  = (j["wsp"] as? Bool) ?? true
      fmIms = (j["ims"] as? Bool) ?? true
      fmCeq = (j["ceq"] as? Bool) ?? true
      fmNb  = (j["nb"]  as? Bool) ?? true
      if let b = j["nbx"] as? Bool { fmNbx = b }
    }
    if let b = j["adminSet"] as? Bool { adminSet = b }
    if let b = j["adminOk"] as? Bool { adminOk = b }
    // ★★ WHICH RADIO IS THIS? Jr drew RTL-SDR controls whatever was plugged in, so an
    // Airspy HF+ showed a gain slider it does not have (no variable gain stage at all)
    // and a PPM trim whose units are wrong for it — calibration on an HF+ is in parts
    // per BILLION. Controls that cannot work are worse than absent: the user cannot
    // tell a dead control from a dead radio. The server has always advertised this.
    // See [[one_radio_assumption_family]] — ask what it is, do not assume.
    if let r = j["radio"] as? [String: Any] {
      radioDriver = (r["driver"] as? String ?? "").lowercased()
      radioModel  = (r["model"] as? String ?? "")
      radioHasBiasT = (r["biasT"] as? Bool) ?? (radioDriver == "rtl")
      lnaStates  = (r["lnaStates"] as? NSNumber)?.intValue ?? 0
      ifGrMin    = (r["ifGrMin"] as? NSNumber)?.intValue ?? 20
      ifGrMax    = (r["ifGrMax"] as? NSNumber)?.intValue ?? 59
      attSteps   = (r["attSteps"] as? NSNumber)?.intValue ?? 0
      attStepDb  = (r["attStepDb"] as? NSNumber)?.intValue ?? 6
      hasPreamp  = (r["hfLna"] as? Bool) ?? false
      hasRadioAgc = (r["hfAgc"] as? Bool) ?? false
      // ★ The RSP's two notches. Advertised per MODEL — not every RSP has both — so ask
      //   rather than assume, the same rule as everything else in this block.
      radioHasRfNotch  = (r["rfNotch"] as? Bool) ?? false
      radioHasDabNotch = (r["dabNotch"] as? Bool) ?? false
      /* ★★★ THE HACKRF'S STAGES AS THE RADIO HAS THEM, not as this client last set them. The
       *   server reports amp/lna/vga/biast live (radioCapsJson) and the radio is SHARED — another
       *   listener may have raised the gain, and a reconnect inherits whatever the last session
       *   left. Mirroring only our own writes would show 0 dB on a radio sitting at 24.
       * ★★ It matters more here than on any other radio because 0 is BOTH the safe default AND a
       *   real value, so a stale mirror is indistinguishable from a freshly opened radio — and
       *   gainIsAtMinimum reads these, so a wrong mirror would put "GAIN AT MINIMUM" on the band
       *   pill of a receiver that is hearing perfectly well. */
      if radioDriver == "hackrf" {
        if let v = (r["lna"] as? NSNumber)?.intValue   { hrfLna = v }
        if let v = (r["vga"] as? NSNumber)?.intValue   { hrfVga = v }
        if let v = (r["amp"] as? NSNumber)?.intValue   { hrfAmp = v != 0 }
        if let v = (r["biast"] as? NSNumber)?.intValue { hrfBiasT = v != 0 }
      }
      if rspIfGr < ifGrMin || rspIfGr > ifGrMax { rspIfGr = min(max(40, ifGrMin), ifGrMax) }
    }
    // ★★★ NOTHING BELOW MEANS ANYTHING ON AN ICOM — no gain table, no capture rate, no de-emphasis — and the
    //     replay at the end would PUSH this watch's remembered dongle settings at a transceiver. Stop here.
    if onIcom {
      offeredGains = []; offeredRates = []; lockedRate = 0; agcLocked = false; gainCap = -1
      return
    }
    if let g = j["gains"] as? [Int] { offeredGains = g }
    if let r = j["rates"] as? [Int] { offeredRates = r }
    lockedRate = (j["lockedRate"] as? NSNumber)?.intValue ?? 0
    /* ★★★ WHAT THE RADIO IS ACTUALLY CAPTURING AT — adopt it, never assert over it.
     *  `rates` says what is on OFFER and `lockedRate` whether the owner pinned one; neither says
     *  which the radio is RUNNING. With nothing to read, restoreVibeHw() below could only push its
     *  saved value, on EVERY hwinfo — so this watch re-spanned a receiver it may not own, over and
     *  over, with nobody touching anything. The Pi's V4L was found at 2.56 MS/s with its owner's
     *  page set to 2.4 (Stuart, 2026-09-10).
     *  ★ Absent on an older server, and 0 must not read as "running at nothing". */
    if let rn = (j["rateNow"] as? NSNumber)?.intValue, rn > 0 { sampleRate = rn }
    /* ★★★ AND WHERE THE GAIN ACTUALLY IS — the same rule as rateNow, and the field it was modelled
     *  on. `gainNow` is the radio's own gain in tenths of a dB, -1 meaning its AGC has it. Jr never
     *  read it: it only ever PUSHED the gain it had saved for this host, on every hwinfo, so the
     *  wrist imposed a remembered value on a radio it may not own and re-gained a shared receiver
     *  under everybody already listening. The app stopped doing this in August — "I set the RTL-SDR
     *  on the server to return to 12.5db but when I opened it in the app it was at 29.7db" — and
     *  the fix never reached here. [[one_rule_two_readers]]
     *  ★ The slider FOLLOWS the radio. That is the whole point: a control that shows a value the
     *    radio is not using is worse than no control, because nothing tells you to look. */
    if let gn = (j["gainNow"] as? NSNumber)?.intValue {
      if gn < 0 { if !gainAuto { gainAuto = true } }
      else { if gainAuto { gainAuto = false }; gainValue = Double(gn) }
    }
    agcLocked  = (j["agcLocked"] as? NSNumber)?.boolValue ?? ((j["agcLocked"] as? Bool) ?? false)
    // ★ -1 when absent, never 0 — an older server that never sends it must read as "no limit",
    //   and 0 would read as "no gain allowed at all".
    gainCap    = (j["gainCap"] as? NSNumber)?.intValue ?? -1
    maxFftRate = (j["maxFftRate"] as? NSNumber)?.intValue ?? 0   // owner ceiling (needs a Moto update to appear)
    // ★ De-emphasis as the server runs it (SECONDS on the wire, µs here) — absent on a server before 11.0.4.
    //   Adopted only once our own choice has been stated (restoreVibeHw), so a report taken before it landed
    //   cannot undo it.
    if deemphStated, let d = (j["deemph"] as? NSNumber)?.doubleValue, d >= 0 { deemph = Int((d * 1e6).rounded()) }
    restoreVibeHw()          // the server has now declared what it offers — put the radio back
    pushAllRadioSettings()   // …including the per-radio gain path, see below
  }

  /// All hardware controls ride the SPECTRUM WS as JSON (matches UberSDRClient._sendCtl / the shim).
  /// Guarded to VibeServer — a public UberSDR server would reject them.
  func setGainAuto(_ auto: Bool) { guard isVibe else { return }; gainAuto = auto; specSock.send(json: ["type": "gain", "auto": auto]); saveVibeHw() }
  /// ★★ CLAMPED TO THE OWNER'S CEILING before it is mirrored. The server clamps anyway — this
  /// stops `gainValue` from holding a number the radio never reached, which is what made the
  /// readout claim maximum gain on a limited receiver.
  func setGainValue(_ tenthDb: Double) {
    guard isVibe else { return }
    gainAuto = false
    let v = gainCap >= 0 ? min(tenthDb, Double(gainCap)) : tenthDb
    gainValue = v
    specSock.send(json: ["type": "gain", "value": Int(v)])
    saveVibeHw()
  }
  func setBiasT(_ on: Bool) { guard isVibe else { return }; biasT = on; specSock.send(json: ["type": "biasT", "on": on]); saveVibeHw() }

  // ── ★★★ THE SHARED DIAL, AND THE CANNED CHAT THAT GOES WITH IT ──────────────────
  //
  // On an unlocked VibeServer with room for several listeners the server enforces NOTHING about
  // who tunes — Stuart, 2026-08-20: *"the dial must be like FM-DX where anybody can tune it,
  // otherwise I would need to be on the server 24/7 to allow access to it."* The chat is therefore
  // not decoration beside the mechanism; it IS how two strangers sort the dial out between
  // themselves while the owner is asleep.
  //
  // ★★★ AND A FIXED VOCABULARY IS WHAT PUTS IT ON A WATCH AT ALL. There is no keyboard here worth
  //     the name, so a text chat would be a feature Jr could receive and never join. Twelve
  //     buttons is a conversation the wrist can hold — and it removes moderation, abuse,
  //     translation and injection in the same stroke.
  /// 'exclusive' on an ordinary receiver — the state in which none of this should be shown.
  /** ★★★ ONE VIEW FOR EVERYBODY — from `config`, and deliberately NOT derived from `dialMode`.
   *  A shared dial has a single zoom and a single centring mode: what one listener sees, all of
   *  them see. So anything this client does to the view it does to strangers, and the rule is the
   *  same one `vfo` already encodes for the frequency — a joiner ADOPTS, it never imposes.
   *  ★★ WHY NOT `sharedDial`. That reads `dialMode`, which arrives in a SEPARATE `dial` message,
   *     so during the first `config` — the exact moment we decide what view to ask for — it is
   *     still the default "exclusive". A gate that answers "not shared" on a shared receiver
   *     precisely when it matters is worse than no gate: it looks correct in the source and never
   *     fires. The fact has to travel WITH the decision, so the shim now sends it in `config`.
   *  ★ Defaults false, so an older shim (no such field) behaves exactly as it does today. */
  @Published var sharedView = false
  @Published var dialMode = "exclusive"
  @Published var dialTuner = 0          // whose ordinal moved it last (0 = nobody yet)
  @Published var dialMine = false       // ...and was that us
  @Published var dialYou = 0            // our own ordinal, so "You" can replace a number
  @Published var dialListeners = 0
  @Published var dialDecoding = false
  /// ★★★ ASK BEFORE TUNING (docs/TUNING-ETIQUETTE.md) — the SERVER says this listener may not move the shared dial
  /// yet: it has to ask in the chat first. Only ever the server's word (dial.askFirst + tuneLocked); an older server
  /// sends neither, and this stays false. `dialAskState` is "" | "open" (asked, waiting) | "no" (asked to wait).
  @Published var dialTuneLocked = false
  @Published var dialAskState = ""
  /// ★ The receiver settings a locked listener may not send — the SAME list as the server's (local_sdr_shim.cpp
  /// askRefuses) and the phone's (src/services/dialChat.ts ASK_SHARED_SETTINGS); scripts/test_ask_before_tuning.ts
  /// checks the three agree.
  static let askSharedSettings: Set<String> = [
    "gain", "agc", "rsp_control", "rsp_agc_restart", "ahf_control", "airspy_control", "hackrf_control", "antenna",
    "tunerbw", "sampleRate", "directSampling",
    "nr", "notch", "deemph", "stereo", "nfmvoice", "wsp", "nb", "nbx", "ceq", "ims", "autobw",
    "drm_svc",        // ★ 12-16 the DRM programme picker: on a shared dial the room's choice (dialChat.ts ASK_SHARED_SETTINGS)
    "icom_control",   // ★ an Icom's own controls (ControlMenu sends them) — the server refused them under the lock and Jr never dimmed them
    "freedv_sub",   // ★ V12 FreeDV's sub-mode choice — the server gates it with the mode (dialChat.ts ASK_SHARED_SETTINGS)
    "tef_control",  // ★ b103 a TEF6686's own controls — the server gates them (kGated)
  ]
  /// True when this receiver shares one tuner between its listeners.
  var sharedDial: Bool { isVibe && dialMode != "exclusive" }

  /// ★ `admin` is what the sender WAS when the line was said — the server records it per line, so
  /// it does not change when the lock changes hands mid-conversation.
  struct ChatLine: Identifiable, Equatable {
    let id = UUID(); let from: Int; let phrase: String; var admin = false
    let at = Date()   // ★ when it was said — an open question's answers expire (CannedDial.questionOpen)
  }
  @Published var chatLines: [ChatLine] = []
  /// Unread count for the menu badge. Cleared by the chat view when it appears.
  @Published var chatUnread = 0
  /// Set when a spectator-mode receiver refuses a tune. An explanation, not an error.
  @Published var dialRefusedNote = ""

  // ── ★★★ THE DIAL IS DISARMED UNTIL YOU SAY OTHERWISE ────────────────────────────
  //
  // On a shared VFO the dial belongs to everybody, and a watch is the worst possible place to
  // leave it live: the crown turns in a coat sleeve, the drum takes a stray thumb, and the cost of
  // either is that a stranger's station changes under them for no reason they can see. FM-DX asks
  // before it lets you tune, and it is right to (Stuart, 2026-08-20).
  //
  // ★★ DEFAULT OFF, EVERY TIME. Not remembered between sessions and not remembered across a
  //    reconnect: "armed" is a statement about what you are doing right now, and a persisted one
  //    would be armed at exactly the moment you had forgotten it was.
  // ★ Meaningless on an exclusive receiver, where the dial is yours alone — `canTune` is therefore
  //   true there without anybody arming anything.
  @Published var dialArmed = false {
    didSet { if dialArmed { armedAt = ProcessInfo.processInfo.systemUptime } }
  }
  private var armedAt: Double = 0
  /// ★★ AND IT DISARMS ITSELF. An arm that lasts for ever is just a switch you left on; this one
  ///    exists to cover a deliberate act, so it expires a couple of minutes after the last tune.
  static let armMinutes: Double = 2
  /// May this watch move the dial right now?
  var canTune: Bool {
    guard sharedDial else { return true }           // an ordinary receiver: always yours
    guard !dialTuneLocked else { return false }     // ★★ ask before tuning — the server has not let us in
    guard dialArmed else { return false }
    return ProcessInfo.processInfo.systemUptime - max(armedAt, lastLocalTuneAt) < Self.armMinutes * 60
  }

  /// Say one of the canned phrases.
  /// ★★ AN ID, NEVER TEXT — the vocabulary is the server's (`chatPhrases()` in the shim) and an
  ///    unknown id is dropped at both ends, so this channel cannot carry free text in either
  ///    direction. The server also rate-limits to one phrase every 3s: flood control, not
  ///    moderation. Nothing in the list can offend; anything can be repeated.
  func say(_ id: String) {
    guard sharedDial else { return }
    specSock.send(json: ["type": "say", "id": id])
  }
  func setRspRfNotch(_ on: Bool)  { rspRfNotch = on;  rspSend(["rfnotch": on ? 1 : 0]);  saveVibeHw() }
  func setRspDabNotch(_ on: Bool) { rspDabNotch = on; rspSend(["dabnotch": on ? 1 : 0]); saveVibeHw() }

  // ── Per-radio gain (SDRplay / Airspy HF+) ───────────────────────────────────
  // ★ The wrist gets the GAIN controls and not the calibration: ppm/ppb is a very
  // fine trim that nobody sets from a watch, and it is the one control where a
  // mis-tap is hard to notice and hard to undo. Gain is the opposite — you change
  // it because of what you are hearing right now.
  private func rspSend(_ m: [String: Any]) { guard isVibe else { return }; specSock.send(json: m.merging(["type": "rsp_control"]) { a, _ in a }) }
  private func ahfSend(_ m: [String: Any]) { guard isVibe else { return }; specSock.send(json: m.merging(["type": "ahf_control"]) { a, _ in a }) }
  private func hrfSend(_ m: [String: Any]) { guard isVibe else { return }; specSock.send(json: m.merging(["type": "hackrf_control"]) { a, _ in a }) }

  /// ★★★ HackRF One — THREE MANUAL STAGES AND NO AGC AT ALL. libhackrf exposes no automatic
  /// mode, so there is no AGC switch to offer here; one would be a control that does nothing.
  /// ★★★ THE STAGES ARE IN dB, THE HARDWARE'S OWN STEPS: LNA 0-40 in 8s, VGA 0-62 in 2s. The
  /// server rounds DOWN anything off-step, because rounding up is how you clip a radio with no
  /// headroom to spare — so the steps here match the hardware rather than being a scale we chose.
  /// ★★ CLAMPED TO THE SHARED BUDGET HERE TOO, not only in the view. The server clamps anyway,
  /// but if the client sent a value it then held, our mirrored state would disagree with the
  /// radio and the cell would show gain that is not there — the exact lie this is here to stop.
  func setHrfLna(_ db: Int) {
    radioDirty = true
    hrfLna = max(0, min(hrfLnaMax, (db / 8) * 8))
    hrfSend(["lna": hrfLna])
  }
  func setHrfVga(_ db: Int) {
    radioDirty = true
    hrfVga = max(0, min(hrfVgaMax, (db / 2) * 2))
    hrfSend(["vga": hrfVga])
  }
  /// ★★★ OWNER-ONLY, AND THE SERVER IS WHAT ENFORCES IT (adminGate). The RF amp is the U14
  /// MGA-81563 — a real +14 dB amplifier in FRONT of everything on a radio with no AGC and an
  /// unprotected front end. Max safe RX is -5 dBm and static while swapping an aerial can kill
  /// it. ★★ A dead one acts as an ATTENUATOR, so switching it ON makes the band go QUIETER and
  /// the diagnosis reads backwards. A stranger must not be able to do that to somebody's radio.
  func setHrfAmp(_ on: Bool) {
    radioDirty = true
    hrfAmp = on
    hrfSend(["amp": on ? 1 : 0])
  }
  func setHrfBiasT(_ on: Bool) {
    radioDirty = true
    hrfBiasT = on
    hrfSend(["biast": on ? 1 : 0])
  }

  /// SDRplay LNA. ★ The UI speaks GAIN (higher = more), the hardware wants a STATE
  /// (higher = less), so it is inverted on the way out — same as the web client.
  func setRspLna(_ gainIdx: Int) {
    radioDirty = true
    let g = max(0, min(max(0, lnaStates - 1), gainIdx))
    rspLna = g
    rspSend(["lna": max(0, lnaStates - 1) - g])
  }
  func setRspIfGr(_ db: Int) {
    radioDirty = true
    rspIfGr = max(ifGrMin, min(ifGrMax, db))
    if !rspIfAgc { rspSend(["ifgr": rspIfGr]) }
  }
  func setRspIfAgc(_ on: Bool) {
    radioDirty = true
    rspIfAgc = on
    rspSend(["ifagc": on ? 1 : 0])
    if !on { rspSend(["ifgr": rspIfGr]) }      // hand back the manual value it now owns
  }
  func setAhfAtt(_ step: Int) {
    radioDirty = true
    ahfAtt = max(0, min(max(0, attSteps - 1), step))
    if !ahfAgc { ahfSend(["att": ahfAtt]) }
  }
  func setAhfPreamp(_ on: Bool) {
    radioDirty = true
    ahfPreamp = on
    ahfSend(["lna": on ? 1 : 0])
  }
  /// ★ AGC LAST when turning it OFF, so the manual attenuation we hand back is not
  /// immediately overridden by the AGC that still owns the gain path.
  func setAhfAgc(_ on: Bool) {
    radioDirty = true
    ahfAgc = on
    if on { ahfSend(["agc": 1]) }
    else { ahfSend(["att": ahfAtt]); ahfSend(["agc": 0]) }
  }

  /// Is the server already serving somebody? Also records whether an admin password
  /// exists, so the UI only offers a takeover where one could work.
  private func vibeIsBusy() async -> Bool {
    let httpScheme = secure ? "https" : "http"
    guard let url = URL(string: "\(httpScheme)://\(host)\(radioPath)/vibeserver.json"),
          let (data, _) = try? await httpSession.data(from: url),
          let j = try? JSONSerialization.jsonObject(with: data) as? [String: Any] else {
      return false      // ★ Can't tell ⇒ carry on. A failed probe must not block a connect.
    }
    takeoverPossible = (j["admin"] as? Bool) ?? false
    // ★★★ HOW MANY MAY LISTEN AT ONCE — and therefore whether this dial is SHARED. See
    //     `vibeSharedByCount` and the assert in openVibeSockets: on a receiver several people hear
    //     at once, arriving must not move the frequency. The URL already carries `radioPath`, so on
    //     a multi-radio server this is THAT radio's figure rather than the machine's.
    vibeMaxUsers = (j["maxUsers"] as? Int) ?? 0
    // ★★★ HOW THE LIMIT BEHAVES, not just how long it is. On a SOFT limit the clock is a GUARANTEE,
    //     not a deadline: when it runs out you keep the radio until somebody else actually wants
    //     it. A client that cannot tell the two apart has to assume the worst, and Jr did — it
    //     declared the session over at zero while the audio was still playing (Stuart, 2026-08-21:
    //     "it isnt respecting the soft limit … all I can do is try again or back to servers").
    //  ★ ABSENT MEANS HARD, which is what every older server implies and what the shim documents.
    sessionLimitSoft = (j["limitMode"] as? String) == "soft"
    /* ★★★ AND WHETHER THIS RADIO CAN DO DAB — asked of the RADIO, never of the front door. The URL
     *  above already carries `radioPath`, which is what makes that true here for free. Measured on
     *  the Pi, 2026-09-08: the door answers "dab": false because it owns no radio, while :48001
     *  (the V4 behind it) answers true. Probing the door hides the mode on a receiver that has it.
     *  ★ Only the server can decide this at all: it depends on the tunable set after the owner's
     *    allow/block lists and the rate the receiver will actually run at. */
    dabAvailable = (j["dab"] as? Bool) ?? false
    return (j["busy"] as? Bool) ?? false
  }

  /// The session limit is a GUARANTEE rather than a deadline — see `vibeIsBusy`. Published so the
  /// pill can say something true, and so nothing downstream ends a session the server has not.
  @Published var sessionLimitSoft = false

  /// Whether the owner's password has been proved for the NEXT connection.
  @Published var adminProved = false
  @Published var adminProveFailed = false

  /**
   * Prove the owner's password BEFORE connecting, so the credential rides the connect URL.
   *
   * ★★★ THIS CANNOT BE DONE AFTER CONNECTING. A full server and one holding us on a cooldown both
   *     refuse during the HANDSHAKE — the slot is claimed before any socket message could arrive —
   *     so `admin_unlock`, which is a message, is far too late. That is why the owner of a busy
   *     receiver could only ever get in by being told IN USE first and answering the prompt: the
   *     way in existed, but only as a reaction to being turned away (Stuart, 2026-08-13, wanting
   *     it on the picker so an owner can simply go in).
   * ★★★ AND THE PROOF DOES NOT TRAVEL — THE TICKET DOES. This said the door "owns the
   *     machine-wide password and every radio behind it honours what the door issued", and that
   *     is exactly the belief the browser's adminticket.ts exists to correct: "every radio is a
   *     separate process with its own nonce store, so a credential proved at the door is
   *     meaningless at a radio". So Jr armed a nonce+HMAC at the door, carried it into a radio
   *     that had never issued that nonce, and was let in as an ordinary listener — with the
   *     thirty-minute limit still running (Stuart, 2026-08-15: "admin controls not doing anything
   *     in Jr, when you connect to a radio it still comes up with 30 minute limit").
   * ★★ The server mints a short-lived TICKET from ordinary proof, and every process accepts it.
   *    That is the credential which crosses from the door into whichever radio is picked.
   * ★ A single-radio server has no ticket route and needs none — the process that issues the
   *   nonce is the one that checks it — so a mint failure keeps the nonce proof rather than
   *   giving up.
   * ★ Sets no `serverBusy`/reconnect of its own: this only ARMS the credential. The connection is
   *   made by picking a radio, exactly as it was before.
   */
  func proveAdminForConnect(_ password: String) {
    guard isVibe, !password.isEmpty else { return }
    adminProveFailed = false
    Task { [weak self] in
      guard let self else { return }
      let httpScheme = secure ? "https" : "http"
      guard let url = URL(string: "\(httpScheme)://\(host)\(radioPath)/vibeserver/auth"),
            let (data, _) = try? await httpSession.data(from: url),
            let j = try? JSONSerialization.jsonObject(with: data) as? [String: Any],
            let nonce = j["nonce"] as? String, !nonce.isEmpty else {
        await MainActor.run { self.adminProveFailed = true }
        return
      }
      let mac = HMAC<SHA256>.authenticationCode(for: Data(nonce.utf8),
                                                using: SymmetricKey(data: Data(password.utf8)))
      let token = mac.map { String(format: "%02x", $0) }.joined()
      let proof = "vs_admin_nonce=\(nonce)&vs_admin_auth=\(token)"
      // ★ Mint the cross-process ticket with that proof. On a single-radio server this route does
      //   not exist and the nonce proof is already sufficient, so a failure is not an error.
      let minted = await self.mintAdminTicket(base: "\(httpScheme)://\(host)\(radioPath)",
                                              proof: proof)
      await MainActor.run {
        // ★★ A WRONG PASSWORD CANNOT BE DETECTED HERE. The nonce is handed out to anyone; only the
        //    server can judge the HMAC, and it does that at the handshake. So this reports
        //    "armed", not "correct" — and a wrong one simply connects as an ordinary listener,
        //    which is the same outcome as not trying. Saying "unlocked" here would be a lie we
        //    could not stand behind.
        if let t = minted {
          self.adminTicket = t.ticket
          self.adminSuffix = "&vs_admin_ticket=\(t.ticket)"
          self.startTicketRenewal(ttl: t.ttl, base: "\(httpScheme)://\(host)")
        } else {
          self.adminSuffix = "&\(proof)"
        }
        self.adminProved = true
      }
    }
  }

  /// Ask each radio whether somebody is on it. One small JSON per radio, in parallel, and every
  /// failure is simply left unknown rather than guessed at.
  /// ★ `/vibeserver.json` is the same endpoint the phone's picker uses for exactly this — the
  ///   answer already existed, Jr just never asked.
  private func probeRadioOccupancy(_ radios: [VibeRadio]) {
    let httpScheme = secure ? "https" : "http"
    let h = host
    for r in radios {
      Task { [weak self] in
        guard let self,
              let url = URL(string: "\(httpScheme)://\(h)/r/\(r.id)/vibeserver.json"),
              let (data, resp) = try? await self.httpSession.data(from: url),
              (resp as? HTTPURLResponse)?.statusCode == 200,
              let j = try? JSONSerialization.jsonObject(with: data) as? [String: Any]
        else { return }
        let busy = (j["busy"] as? Bool) ?? false
        await MainActor.run { self.radioBusy[r.id] = busy }
      }
    }
  }

  /// Ask the server for a short-lived admin ticket, using any proof it will accept — a nonce+HMAC
  /// or an existing ticket. Returns nil when the route is absent (a single-radio server) or the
  /// proof is refused, which the caller treats as "carry on with the proof we have".
  private func mintAdminTicket(base: String, proof: String) async -> (ticket: String, ttl: Double)? {
    guard let url = URL(string: "\(base)/vibeserver/admin-ticket?\(proof)"),
          let (data, resp) = try? await httpSession.data(from: url),
          (resp as? HTTPURLResponse)?.statusCode == 200,
          let j = try? JSONSerialization.jsonObject(with: data) as? [String: Any],
          let t = j["ticket"] as? String, !t.isEmpty, t.count <= 512,
          // ★ It is pasted into every URL as `&vs_admin_ticket=…`, so it must be URL-safe as it
          //   stands — a ticket carrying `&` or `#` would rewrite the query it rides in.
          t.unicodeScalars.allSatisfy({ CharacterSet.alphanumerics.contains($0) && $0.isASCII
                                        || "-_.~".unicodeScalars.contains($0) }) else { return nil }
    // ★★ CLAMPED. The ttl becomes UInt64(seconds × 1e9) in startTicketRenewal, which TRAPS for a
    //    huge, negative or NaN figure — one odd server reply took Jr down. 30 s … 24 h.
    let raw = (j["ttl"] as? NSNumber)?.doubleValue ?? 600
    let ttl = raw.isFinite ? min(86_400, max(30, raw)) : 600
    return (t, ttl)
  }

  /// ★★★ A TICKET LAPSES, AND NOTHING RENEWED IT. Ten minutes is shorter than a listening session,
  ///     so the owner would be admin, stay put, and silently become an ordinary listener with the
  ///     countdown running again — the same fault the browser hit and fixed with
  ///     startAdminTicketRenewal(). The ticket renews ITSELF: the route accepts one as proof.
  /// ★ Renewed well before expiry, because a ticket that is valid when we send it can be expired
  ///   by the time the server checks it, and that failure looks exactly like a wrong password.
  private func startTicketRenewal(ttl: Double, base: String) {
    ticketRenewTask?.cancel()
    ticketRenewTask = Task { [weak self] in
      var wait = ttl
      while !Task.isCancelled {
        // Clamped again here, so no caller can hand this a value UInt64() traps on.
        let w = wait.isFinite ? min(86_400, max(30, wait)) : 600
        let sleepFor = max(30.0, w - 60.0)
        try? await Task.sleep(nanoseconds: UInt64(sleepFor * 1_000_000_000))
        if Task.isCancelled { return }
        guard let self else { return }
        let have = await MainActor.run { self.adminTicket }
        if have.isEmpty { return }
        guard let t = await self.mintAdminTicket(base: base,
                                                 proof: "vs_admin_ticket=\(have)") else { return }
        await MainActor.run {
          self.adminTicket = t.ticket
          self.adminSuffix = "&vs_admin_ticket=\(t.ticket)"
        }
        wait = t.ttl
      }
    }
  }

  /// Take the receiver with the owner's admin password. The displaced listener is
  /// told why (`evicted`), which is what makes this safe where plain takeover was not.
  func takeOverWithAdmin(_ password: String) {
    guard isVibe, !password.isEmpty else { return }
    Task { [weak self] in
      guard let self else { return }
      let httpScheme = secure ? "https" : "http"
      guard let url = URL(string: "\(httpScheme)://\(host)\(radioPath)/vibeserver/auth"),
            let (data, _) = try? await httpSession.data(from: url),
            let j = try? JSONSerialization.jsonObject(with: data) as? [String: Any],
            let nonce = j["nonce"] as? String, !nonce.isEmpty else {
        await MainActor.run { self.status = "admin: can't reach server" }
        return
      }
      let mac = HMAC<SHA256>.authenticationCode(for: Data(nonce.utf8),
                                                using: SymmetricKey(data: Data(password.utf8)))
      let token = mac.map { String(format: "%02x", $0) }.joined()
      let proof2 = "vs_admin_nonce=\(nonce)&vs_admin_auth=\(token)"
      let minted2 = await self.mintAdminTicket(base: "\(httpScheme)://\(host)\(radioPath)",
                                               proof: proof2)
      await MainActor.run {
        if let t = minted2 {
          self.adminTicket = t.ticket
          self.adminSuffix = "&vs_admin_ticket=\(t.ticket)"
          self.startTicketRenewal(ttl: t.ttl, base: "\(httpScheme)://\(host)")
        } else {
          self.adminSuffix = "&\(proof2)"
        }
        self.serverBusy = false
        self.status = "taking over"
        // ★ THIS is the deliberate act — the owner typed the password to take the radio — so this
        //   connection, and only this one, may displace the current listener. Cleared as soon as
        //   we are in; see takeoverIntent.
        self.takeoverIntent = true
        self.openVibeSockets()
      }
    }
  }

  /// Re-assert every per-radio setting the moment the radio announces itself.
  ///
  /// ★★ THIS IS WHAT STOPS THE RSP's AGC SITTING INERT. The server-side cause was
  /// fixed in 05f330f (gRdB must be SEEDED before the AGC is handed the register —
  /// writing it afterwards is refused, which is why "disable AGC, wiggle the IF
  /// slider, re-enable" used to be the workaround). The client half is this: send
  /// the settings again on every hwinfo, which covers a server restart, a reconnect
  /// and a fresh launch alike. Without it the radio comes back on defaults while the
  /// sheet still shows the positions you chose — controls and hardware quietly
  /// disagreeing, which is worse than losing them, because nothing looks wrong.
  ///
  /// ★ ORDER MATTERS. AGC LAST, and a manual gain-reduction only while AGC is OFF —
  /// otherwise the server correctly refuses it and the value vanishes in silence.
  func pushAllRadioSettings() {
    guard isVibe else { return }
    // ★★★ NEVER PUSH DEFAULTS WE INVENTED. This re-assert exists so a server restart
    // does not lose the settings the USER chose — but until they have chosen any, our
    // fields hold constructor defaults, and pushing those SETS THE RADIO to them.
    //
    // It did real damage: rspLna starts at 0 and the hardware wants a STATE where
    // higher = less gain, so the push sent lnaStates-1 — MINIMUM GAIN — and on an HF+
    // it sent lna:0, turning the PREAMP OFF. Re-asserted on every hwinfo, so every
    // reconnect quietly wrecked the owner's front end. RDS is the first casualty when
    // sensitivity drops, which is how it surfaced: "struggling on stations that
    // worked before" (Stuart, 2026-07-28).
    //
    // ★ The web client's contract is the same shape but has the precondition Jr
    // lacked: it pushes values the user picked, held in its own prefs. No choice, no
    // push. We only speak when we have something of the user's to say.
    guard radioDirty else { return }
    switch radioDriver {
    case "sdrplay":
      guard lnaStates > 0 else { return }
      rspSend(["lna": max(0, lnaStates - 1) - rspLna])
      if !rspIfAgc { rspSend(["ifgr": rspIfGr]) }
      rspSend(["ifagc": rspIfAgc ? 1 : 0])
      if radioHasRfNotch  { rspSend(["rfnotch": rspRfNotch ? 1 : 0]) }
      if radioHasDabNotch { rspSend(["dabnotch": rspDabNotch ? 1 : 0]) }
    case "airspyhf":
      if hasPreamp { ahfSend(["lna": ahfPreamp ? 1 : 0]) }
      if !ahfAgc, attSteps > 0 { ahfSend(["att": ahfAtt]) }
      if hasRadioAgc { ahfSend(["agc": ahfAgc ? 1 : 0]) }
    default: break
    }
  }

  /// Unlock the owner-protected controls with the admin password.
  ///
  /// ★ SAME HANDSHAKE AS THE PIN — GET /vibeserver/auth for a nonce, HMAC-SHA256 it
  /// with the password, send `admin_unlock`. The server answers with an `admin`
  /// message and re-advertises `adminOk` on the next config, so we do not guess at
  /// success: `adminOk` is whatever the SERVER says it is.
  func adminUnlock(_ password: String) {
    guard isVibe, !password.isEmpty else { return }
    Task { [weak self] in
      guard let self else { return }
      let httpScheme = secure ? "https" : "http"
      guard let url = URL(string: "\(httpScheme)://\(host)\(radioPath)/vibeserver/auth"),
            let (data, _) = try? await httpSession.data(from: url),
            let j = try? JSONSerialization.jsonObject(with: data) as? [String: Any],
            let nonce = j["nonce"] as? String, !nonce.isEmpty else {
        await MainActor.run { self.status = "admin: can't reach server" }
        return
      }
      let mac = HMAC<SHA256>.authenticationCode(for: Data(nonce.utf8),
                                                using: SymmetricKey(data: Data(password.utf8)))
      let token = mac.map { String(format: "%02x", $0) }.joined()
      await MainActor.run {
        self.specSock.send(json: ["type": "admin_unlock", "nonce": nonce, "token": token])
      }
    }
  }
  func setAgc(_ on: Bool) { guard isVibe else { return }; agc = on; specSock.send(json: ["type": "agc", "on": on]); saveVibeHw() }
  func setPpm(_ v: Int) { guard isVibe else { return }; ppm = v; specSock.send(json: ["type": "ppm", "value": v]); saveVibeHw() }
  func setCaptureRate(_ hz: Int) { guard isVibe else { return }; sampleRate = hz; specSock.send(json: ["type": "sampleRate", "value": hz]); saveVibeHw() }
  /// ★★★ THE WIRE WANTS SECONDS, THE UI TALKS MICROSECONDS. `deemph` is 0/50/75 µs because that is
  ///   how the world labels de-emphasis and how the menu shows it — but the shim's handler is
  ///   explicit: "tau in SECONDS (0 = off, 50e-6 or 75e-6)". We were sending the bare 50, i.e.
  ///   asking for a FIFTY SECOND time constant: a one-pole lowpass a few millihertz up, which
  ///   strips everything audible and leaves DC.
  ///
  ///   ★★ It presented as "de-emphasis kills the audio", and it survived a restart because the
  ///   setting is persisted and re-sent on connect. OFF worked only because tau=0 bypasses the
  ///   filter entirely (pipeline.cpp: `useDeemph_ = (tau > 0.0)`), which made "off" look like the
  ///   fix rather than the diagnosis. ★ Nothing detected it: the server keeps sending audio
  ///   packets at the normal rate, so the queue never runs dry, the silence keeper stays quiet and
  ///   Now Playing keeps saying it is playing. Near-silence and silence are not the same thing to
  ///   any of our liveness checks.
  ///
  ///   The web client had it right all along (`f.setDeemph(d * 1e-6)`) — this is Jr's bug alone.
  func setDeemph(_ tau: Int) {
    guard isVibe else { return }
    deemph = tau
    specSock.send(json: ["type": "deemph", "tau": Double(tau) * 1e-6])
    saveVibeHw()
  }
  /// ★ Reaching the server through the paired iPhone's Bluetooth relay? Set by SpikeLink before
  ///   start() and kept current as the watch moves between the relay and its own wifi — the same
  ///   arrangement KiwiClient's `onRelay` uses for `topWfSpeed`, and for the same reason: the
  ///   constrained path deserves a lower frame rate, and only SpikeLink knows which path is live.
  nonisolated(unsafe) var onRelay = false

  /// ★ OUR RF loop on/off, and the IF AGC's target. Wire keys are the server's own — `rfagc` and
  ///   `agcset`, lower case — the same spelling its siblings use in rsp_control.
  func setRspRfAgc(_ on: Bool) { rspRfAgc = on; rspSend(["rfagc": on ? 1 : 0]) }
  func setRspAgcSet(_ dbfs: Int) {
    let v = max(-72, min(-10, dbfs)); rspAgcSet = v; rspSend(["agcset": v])
  }
  /// ★ Ask the server to reset a frozen SDRplay gain API. Never automatic — the freeze is often
  ///   inaudible, and the reset costs everyone listening a moment of audio.
  func rspAgcRestart() { rspGainStuck = false; specSock.send(json: ["type": "rsp_agc_restart"]) }

  /// FFT frame rate — the primary adaptive-quality lever (the shim's `fftRate`).
  func setFftRate(_ fps: Int) { guard isVibe else { return }; specSock.send(json: ["type": "fftRate", "value": fps]) }

  /// ★★★ THE RATE JR ACTUALLY WANTS — AND IT HAD NEVER ONCE ASKED FOR IT.
  ///
  /// `setFftRate` existed, was documented as "the primary adaptive-quality lever", and was CALLED
  /// FROM NOWHERE. Its only occurrence in the app was its own definition. The comment on
  /// `adaptiveRung` states that Jr's lower frame rate is "a DELIBERATE bins/fftRate choice" — the
  /// `bins` half is sent on the URL, and the `fftRate` half was never wired up at all.
  ///
  /// ★★★ AND ASKING FOR NOTHING IS NOT THE SAME AS ASKING FOR THE DEFAULT. A VibeServer with one
  ///     listener who never names a rate sat on its 2 fps IDLE FLOOR — measured on the live RSP1A:
  ///     one silent client got 2.0 fps, and the instant a second client connected both jumped to
  ///     15.0. So Jr was not merely un-optimised, it was getting a fifteenth of the frames, alone
  ///     on a receiver. Stuart: "Jr seems to not be interpolating the VibeServer spectrum and seems
  ///     to be extremely slow and not very detailed" — then, when it was measured, "I KNEW it was
  ///     slower." The server end of that is fixed too, but Jr must still say what it wants.
  ///
  /// ★★ 5 fps ON THE PHONE RELAY, more on the watch's own radio. Stuart: "Jr takes 5FPS over the
  ///    bluetooth connection, only increasing when on Wifi." The relay is the constrained path —
  ///    `LinkManager` already records that 5 is the floor a USER may pin because "the interpolation
  ///    can hide that" — while wifi and cellular have the headroom for the server's own default.
  /// ★ Sent on every spectrum (re)connect and whenever the transport changes, because the watch
  ///   moves between the relay and its own wifi while running — that is the normal case, not an
  ///   edge one, and a rate chosen once at launch would be wrong for most of the session.
  /// ★★★ ONE FRAME RATE: 5 fps ON EVERY CONNECTION (BRIEF-jr-vibeserver-display §5). This used to
  ///     ask 5 on the phone relay and 15 on the watch's own wifi. Stuart: 5 fps looks good on the
  ///     watch and the row interpolation smooths it — and at 1024 bins it is what keeps a
  ///     VibeServer session the same cost as an UberSDR one (~42 kb/s). UberSDR and Kiwi already
  ///     pin 5 through LinkManager's Low Data rung, so this brings the last backend into line.
  /// ★ STILL SENT, on every (re)connect: a listener who never asks sits on the server's 2 fps
  ///   idle floor — the bug described above setFftRate. The rate is fixed; the request is not.
  /// ★ 10, not 5 (2026-09-18). Stuart: "I think I am too cautious with it" — the browser client
  ///   runs 1024 bins + FM stereo at 20 fps for ~35 kB/s; 10 fps on the wrist is ~10 kB/s of
  ///   spectrum on top of the audio, inside what the relay was measured to carry.
  static let fixedFps = 10
  func applyVibeFrameRate() {
    guard isVibe else { return }
    let fps = Self.fixedFps
    setFftRate(fps)
    // ★ Seed the interpolator with the rate we just asked for rather than making it rediscover a
    //   cadence we already know — the same courtesy the UberSDR ladder does in linkMgr's apply.
    waterfall.setExpectedRowRate(Double(fps))
  }
  /// Force mono — the ABR last resort (only meaningful on WFM).
  func setStereo(_ on: Bool) { guard isVibe else { return }; specSock.send(json: ["type": "stereo", "on": on]) }

  // ── The broadcast-FM treatments ───────────────────────────────────────────
  // ★ Optimistic locally so the button responds on the wrist immediately, then corrected by the
  //   next hwinfo — which is authoritative, because another listener may have changed it.
  func setFmNr(_ on: Bool)  { guard isVibe else { return }; fmNr = on;  specSock.send(json: ["type": "wsp", "on": on]) }
  func setFmIms(_ on: Bool) { guard isVibe else { return }; fmIms = on; specSock.send(json: ["type": "ims", "on": on]) }
  func setFmCeq(_ on: Bool) { guard isVibe else { return }; fmCeq = on; specSock.send(json: ["type": "ceq", "on": on]) }
  func setFmNb(_ on: Bool)  { guard isVibe else { return }; fmNb = on;  specSock.send(json: ["type": "nb", "on": on]) }
  func setFmNbx(_ on: Bool) { guard isVibe else { return }; fmNbx = on; specSock.send(json: ["type": "nbx", "on": on]) }

  // ── Published state (the UI mirrors this and nothing else) ────────────────
  @Published var status = "starting"
  /// ★★★ STICKY AUTH DIAGNOSTIC. `status` is owned by the reconnect ladder, which stamps
  /// "reconnecting" over it before every retry — and `SpikeLink.driverTick` only SAMPLES the
  /// status at 20fps, so a reason written and overwritten between two ticks is never even
  /// mirrored, let alone read. That is why the Series 6 showed no error code: the code was
  /// being set correctly and destroyed milliseconds later, every time. This field is written
  /// ONLY by resolveVibeAuth and cleared ONLY when the server actually answers, so it
  /// survives the churn and stays on screen where it can be read off the wrist.
  @Published var vibeDiag = ""
  @Published var frequency: Double = 648_000        // Radio Caroline
  @Published var mode = "am"

  /// RDS from VibeServer (WFM only), pushed on the spectrum socket as `{"type":"rds",...}` ~1/sec.
  /// `rdsPs` is the 8-char station name — surfaced via `stationName` into the band strip in place of
  /// the band label (exactly like Kiwi/FM-DX). ★ FLUSHED the instant the station is lost (server
  /// sends ps="") or we retune / change mode / switch server, so it can NEVER persist onto a
  /// different frequency or backend — the FM-DX stale-RDS bug Stuart called out.
  @Published private(set) var rdsPs = ""
  @Published private(set) var rdsText = ""
  /// ★ In DAB the station is the SERVICE, not an RDS ps — the band strip must say "Planet Rock",
  ///   not go blank because there is no FM carrier to have RDS on.
  var stationName: String {
    if dabActive, let sv = dabProgrammesV.first(where: { $0.id == dabActiveSid }) { return sv.name }
    return rdsPs
  }

  // ── The SDRClient DAB surface, answered from the VibeServer state above ──────────────────────
  // ★ OwrxClient answers these from its own profile-based DAB. Both are real; they are simply
  //   different mechanisms behind one screen, which is why the protocol asks for behaviour
  //   (select a service, step a block) and not for either one's internals.
  var dabProgrammes: [DabProgramme] { dabProgrammesV }
  var dabActiveId: Int { dabActiveSid }
  var dabEnsembleName: String { dabEnsembleV }
  func selectDabService(_ id: Int) { selectDabSid(id) }
  var dabBlockName: String { dabBlockIndex >= 0 ? Self.dabBlocks[dabBlockIndex].name : "" }
  var dabBlockNames: [String: String] { dabBlockNamesV }
  /// ★ Absolute, and it goes through setDab so the stale-report filter is armed with the block we
  ///   asked for — the whole point of picking from a list rather than nudging.
  func setDabBlockIndex(_ index: Int) {
    guard isVibe, dabActive, index >= 0, index < Self.dabBlocks.count, index != dabBlockIndex else { return }
    // ★ The previous mux's services are not this one's, and a stale list you can TAP is worse than
    //   an empty one — same clear-out stepDabBlock does.
    dabProgrammesV = []; dabEnsembleV = ""; dabActiveSid = -1; dabLocked = false; dabDls = ""
    setDab(true, block: index)
  }
  var dabDlsText: String { dabDls }
  var dabNoDecoder: Bool { dabNoServerDecoder }
  func setDabMode(_ on: Bool) { setDab(on) }

  /// ★★★ ONE `dab` MESSAGE A SECOND, CARRYING THE WHOLE MULTIPLEX. Jr takes the four things a
  /// wrist can use — the ensemble, the services, which one is playing, and the label — and
  /// deliberately not the forty measured rows the phone's window shows. There is no room for them
  /// on a 41 mm watch and nothing you could do about them from one.
  ///
  /// ★★ EVERY STRING IS GATED, and that is not paranoia: it is the RDS fault pre-empted, the same
  /// as the phone's dabSafeText. These are bytes off the air, reassembled from packets that may be
  /// corrupt, and a CRC that passes says nothing about the CONTENT. A control character or a lone
  /// surrogate in a SwiftUI Text is the shape of bug that took RDS down. Swift's String is already
  /// valid UTF-8 by construction (invalid bytes became U+FFFD in JSONSerialization), so what is
  /// left to do is strip the controls and BOUND the length — a label longer than any legal one is
  /// corruption, not content, and must not be allowed to grow a row off the screen.
  /// ★★ Now the shared cleaner (SafeText — the port of the app's safeText.ts). This used to blank
  ///    every `.format` scalar, which included the joiners U+200C/U+200D that Indic scripts NEED —
  ///    a Hindi or Bengali service name came out broken — and it re-counted the whole string on
  ///    every scalar. SafeText strips exactly the dangerous format characters and keeps the joiners.
  private func dabSafe(_ v: Any?, _ max: Int = 128) -> String { SafeText.clean(v, max: max) }

  private func onDabJSON(_ type: String, _ j: [String: Any]) {
    /* ★★★ HOLD THE SELF-HEAL FOR DAB CHANGES THIS WATCH DID NOT MAKE, TOO. On a shared dial another
     *  listener can take the radio into DAB, change block or service, and bring it out again — the
     *  same seconds of frames-without-playout that setDab/selectDabSid hold for. The web client missed
     *  exactly this (2026-09-29: a follower's heal reopened its audio mid-change); the phone holds on
     *  the server's reports; Jr now does as well. ONLY ON A CHANGE — the once-a-second report must never
     *  re-hold, or the heal would be off for the whole of DAB. */
    let now = ProcessInfo.processInfo.systemUptime
    if type == "dab_off" && dabActive { heal.hold(now: now, seconds: 15) }
    if type == "dab" {
      let rch = dabSafe(j["channel"], 8)
      let rsid = (j["sid"] as? NSNumber)?.intValue ?? -1
      if !dabActive || (!rch.isEmpty && rch != Self.dabBlocks[max(0, min(Self.dabBlocks.count - 1, dabBlockIndex))].name) {
        heal.hold(now: now, seconds: 15)
      } else if rsid >= 0 && rsid != dabActiveSid {
        heal.hold(now: now, seconds: 6)
      }
    }
    if type == "dab_off" {
      dabActive = false; dabProgrammesV = []; dabEnsembleV = ""; dabActiveSid = -1
      dabLocked = false; dabDls = ""
      return
    }
    if type == "dab_error" {
      // ★ An EXPLANATION, not an error. The receiver is working; it just will not do this.
      dabRefusal = dabSafe(j["why"], 160)
      if dabRefusal.isEmpty { dabRefusal = "DAB is not available on this receiver" }
      dabActive = false; dabProgrammesV = []; dabEnsembleV = ""
      return
    }
    /* ★★★ DROP A REPORT THAT BELONGS TO THE BLOCK WE JUST LEFT. Stuart, 2026-09-10: "it jumped
     *  from 5a - 10a and for some reason started showing the 9A stations." A retune takes the
     *  server a second or two, and every `dab` message still in flight from the OLD multiplex
     *  arrives AFTER the request — carrying that mux's ensemble label, its service list, and its
     *  `channel`, which the follow-the-server rule below then adopts as the truth. The header
     *  went backwards and the list you could tap was the wrong mux's.
     *  ★★ The whole message goes, not just the channel: label, services, DLS and sid all describe
     *     a multiplex the listener is no longer on, and a stale list you can TAP is worse than an
     *     empty one — the same reason stepDabBlock clears the list on the way out.
     *  ★ It EXPIRES (6 s). "Follow the server, not our own request" is still right when the server
     *    genuinely landed somewhere else — refusing a block, or clamping — and a filter with no
     *    timeout would wedge the screen on a block that is never coming. */
    if dabWantIndex >= 0 {
      let want = Self.dabBlocks[dabWantIndex].name
      let ch0 = dabSafe(j["channel"], 8)
      if ProcessInfo.processInfo.systemUptime - dabWantAt > 6.0 { dabWantIndex = -1 }
      else if !ch0.isEmpty && ch0 != want { return }
      else if ch0 == want { dabWantIndex = -1 }
    }
    dabActive = true
    dabLocked = (j["locked"] as? Bool) ?? false
    let sfTried = (j["sfTried"] as? NSNumber)?.intValue ?? 0
    dabNoServerDecoder = sfTried > 0 && ((j["aacServerSide"] as? Bool) ?? true) == false
    dabEnsembleV = dabSafe(j["label"], 32)
    dabDls = dabSafe(j["dls"])
    if let sid = (j["sid"] as? NSNumber)?.intValue { dabActiveSid = sid }
    // ★ FOLLOW THE SERVER'S BLOCK rather than our own request — it may have landed elsewhere, and a
    //   header naming the block we ASKED for while decoding another is a lie about the tuning.
    /* ★★★ WHAT THIS SERVER HAS HEARD, PER BLOCK — for the picker. Sent only when the server has
     *  something to say, so an absent key means "nothing remembered yet", NEVER "forget what you
     *  had": a `dab` message can arrive before the memory is loaded, and wiping the list on every
     *  one of those would leave the picker permanently blank.
     *  ★★ Every name goes through dabSafe like the ensemble label does — it was decoded off the
     *     air, and the same control characters that would break a header break a list row.
     *  ★ Only keys that are real Band III blocks are kept: the picker indexes by block name and a
     *    key that matches none of them is either a corrupt file on the server or not for us. */
    if let raw = j["blocks"] as? [String: Any] {
      var m: [String: String] = [:]
      for (k, v) in raw.prefix(64) {
        let label = dabSafe(v, 40)
        guard !label.isEmpty, Self.dabBlocks.contains(where: { $0.name == k }) else { continue }
        m[k] = label
      }
      if dabBlockNamesV != m { dabBlockNamesV = m }
    }
    let ch = dabSafe(j["channel"], 8)
    if !ch.isEmpty, let i = Self.dabBlocks.firstIndex(where: { $0.name == ch }), i != dabBlockIndex {
      dabBlockIndex = i
      UserDefaults.standard.set(ch, forKey: dabBlockKey)
    }
    // ★★ CAPPED. A corrupt length field is exactly how a service list becomes ten thousand rows,
    //    and the cost of that lands on a watch's render thread. 64 is far above any legal mux.
    if let svcs = j["services"] as? [[String: Any]] {
      // ★★ One row per sid: DabProgramme.id feeds a ForEach, and a duplicate id there crashes.
      var seenSid = Set<Int>()
      let list: [DabProgramme] = svcs.prefix(64).compactMap { sv in
        guard let sid = (sv["sid"] as? NSNumber)?.intValue,   // same conversion as dabActiveSid
              seenSid.insert(sid).inserted else { return nil }
        let name = dabSafe(sv["label"], 32)
        return DabProgramme(id: sid, name: name.isEmpty ? String(sid, radix: 16).uppercased() : name)
      }
      if list != dabProgrammesV { dabProgrammesV = list }
    }
  }
  private func clearRds() { if !rdsPs.isEmpty || !rdsText.isEmpty { rdsPs = ""; rdsText = "" } }
  /// Passband edges as Hz offsets from the carrier (low negative = below). Mirrors the phone's
  /// MODE_BANDWIDTHS server defaults; the UI edits them and setBandwidth pushes them.
  @Published var bwLow: Double  = -5_000            // am default
  @Published var bwHigh: Double =  5_000

  /// Server-side per-mode defaults (websocket.go, verbatim — matches UberSDRClient.ts).
  static let modeBW: [String: (low: Double, high: Double)] = [
    "usb": (50, 2_700),      "lsb": (-2_700, -50),
    "am":  (-5_000, 5_000),  "sam": (-5_000, 5_000),
    "cwu": (-200, 200),      "cwl": (-200, 200),
    "fm":  (-6_000, 6_000),  "nfm": (-5_000, 5_000),
    "wfm": (-100_000, 100_000),
  ]
  @Published var binCount = 0
  @Published var binBandwidth: Double = 0
  @Published var centerHz: Double = 0
  @Published var audioRoute = "—"
  @Published var audioLive = false
  /// Signal readout from the spectrum DSP (near-free — see SignalProcessor). signalDb = SNR in
  /// dB (for the meter text), signalLevel = 0…1 fill for the bar behind the frequency pill.
  @Published var signalLevel: Double = 0
  @Published var signalDb: Double = 0
  /// radiod's per-packet CHANNEL SNR (dBFS, −30 corrected), the zoom-independent meter number. NaN
  /// until the first audio packet lands (then it takes over from the spectrum SNR). Written off-main
  /// in the audio handler, read on the spectrum tick — a benign Double race.
  private var chanSnr: Double = .nan
  /// radiod's raw baseband power in dBFS — the absolute level, used by the dBFS and S-unit meter
  /// units. NaN until the first audio packet. Same benign off-main write as chanSnr.
  var chanDbfs: Double = .nan
  /// Absolute signal level in dBFS for the meter text. NaN while we only have spectrum SNR (which
  /// is a RATIO, not a level — there is no honest dBFS to show then, so the readout falls back).
  @Published var signalDbfs: Double = .nan
  /// ★★★ WHAT THE SQUELCH NEEDLE COMPARES AGAINST, in the unit the GATE speaks (BRIEF-jr §4).
  ///     A VibeServer gate keys off dBFS (SpikeLink.sqlScale: (db+130)/90), so the bar must read
  ///     the dBFS the server's `sig` message carries — never the spectrum SNR, which is what pinned
  ///     it at full. UberSDR's gate takes an SNR, so there the SNR is right. One rule, one place.
  ///     NaN (no `sig` yet) falls back to the SNR so the bar is never blank on an old server.
  var sqlNeedleDb: Double { (isVibe && !signalDbfs.isNaN) ? signalDbfs : signalDb }
  @Published var framesPerSec: Double = 0
  @Published var audioPerSec: Double = 0
  /// DEBUG: total incoming KB/s (spectrum + audio), for the on-wrist counter.
  @Published var kbps: Double = 0
  /// SDRClient — feeds the relay-load glyph. ★ The protocol DEFAULT is 0, which
  /// reads as "comfortable" rather than "unknown", so every client that does not
  /// override this is silently invisible to the bandwidth warning. OWRX was the
  /// only one that did. Covers UberSDR and VibeServer, both of which run through
  /// this client.
  var inboundKbPerSec: Int { Int(kbps.rounded()) }

  /// NONISOLATED, deliberately.
  ///
  /// This class is `@MainActor`, but SwiftUI's `Canvas` draw closure does NOT necessarily
  /// run on the main actor — so reading `client.waterfall` from inside it is an isolation
  /// violation, and it traps the instant frames start arriving. "It crashes when it tries
  /// to render" was exactly that, and it was in the code all along.
  ///
  /// The shipped watch app never hits it because `WatchLink` is a plain ObservableObject
  /// with no actor isolation. The buffer itself is built for this: rows go in from the data
  /// path, pixels come out on the render clock, and it has been doing that on the wrist for
  /// weeks.
  nonisolated(unsafe) let waterfall: WaterfallBuffer

  /// The waterfall buffer is INJECTED by `SpikeLink` so the adapter and the client share one
  /// instance — the processed rows the client pushes land in the exact buffer the UI draws.
  init(waterfall: WaterfallBuffer = WaterfallBuffer()) {
    self.waterfall = waterfall
  }

  /// A STABLE session id, persisted across launches.
  ///
  /// It was a fresh UUID every launch, and that is poison on a watch: watchOS suspends the
  /// app WITHOUT WARNING, so the sockets never close cleanly and the server keeps the
  /// session open. A new uuid next launch means a new session — and the old one is still
  /// sitting there. Six test runs later the server rejects you for being connected six
  /// times, and it is quite right to.
  ///
  /// Reusing one id means a relaunch RE-ATTACHES to the session it left behind instead of
  /// stacking another on top of it. JR needs this for exactly the same reason: a watch app
  /// does not get to run its teardown, so it must not depend on having done so.
  private var uuid: String = {
    let key = "wristsdr.session.uuid"
    if let s = UserDefaults.standard.string(forKey: key), !s.isEmpty { return s }
    let s = UUID().uuidString.lowercased()
    UserDefaults.standard.set(s, forKey: key)
    return s
  }()

  /// Once per launch, and only after a rejection.
  private var rotated = false
  private func rotateSession() -> Bool {
    guard !rotated else { return false }
    rotated = true
    uuid = UUID().uuidString.lowercased()
    UserDefaults.standard.set(uuid, forKey: "wristsdr.session.uuid")
    return true
  }
  // ★★ decodeQueue ONLY (see the spectrum path) — never main, so no lock is needed.
  nonisolated(unsafe) private let proc = SignalProcessor()
  nonisolated(unsafe) private let specDecodeQueue = DispatchQueue(label: "uber.spec")
  private let opus = OpusDecoder()
  private let audio = WatchAudio()

  /// BOTH sockets are Network framework. NEITHER is URLSession.
  ///
  /// Moving only the audio across was not enough: audio then ran perfectly at 50 packets/sec
  /// and the SPECTRUM — the one still on `URLSessionWebSocketTask` — failed with "Socket is
  /// not connected". The loser is not "the second one", it is "the URLSession one". Whatever
  /// watchOS does to a WebSocket task once another stream is live, it does it reliably, and
  /// no arrangement of separate URLSessions avoids it. NWConnection is simply the API that
  /// works here — which is, in the end, the same conclusion the PHONE reached in v5.1.2 when
  /// URLSessionWebSocketTask stalled its audio and we replaced it with NWConnection.
  private let specSock  = AudioSocket(name: "spec")
  private let audioSock = AudioSocket(name: "audio")

  /// ONE URLSession PER SOCKET.
  ///
  /// They shared a session, and the SECOND WebSocket to come up simply never connected —
  /// "Socket is not connected", with the first one running perfectly beside it. Audio at 26
  /// packets/sec and a spectrum socket that had never opened at all.
  ///
  /// The phone never hits this because it runs its audio through native NWConnection and
  /// only the spectrum through a WebSocket: one socket per stack, by accident. Two
  /// concurrent WebSocket tasks on one URLSession is the case nobody tests, and on watchOS
  /// it does not work. Worth knowing for JR, which needs exactly two.
  private lazy var audioSession = Self.makeSession()
  private lazy var httpSession  = Self.makeSession()

  private static func makeSession() -> URLSession {
    let c = URLSessionConfiguration.default
    c.waitsForConnectivity = true
    // ★ BOUND THE WAIT. waitsForConnectivity means a request with no link WAITS — and the default
    // resource timeout is SEVEN DAYS, so on resume (Wi-Fi still reassociating after bedtime/suspend)
    // the /vibeserver/auth GET could hang effectively forever and connect() sat on "authenticating"
    // with no way back. Cap it so a stalled auth FAILS in ~12s and the reconnect path can retry.
    c.timeoutIntervalForRequest = 8
    c.timeoutIntervalForResource = 12
    // The watch's own Wi-Fi/cellular — nothing is proxied through the phone.
    // ★ GitHub #52: the pin delegate. A certificate the system trusts is untouched; a refused one passes only
    //   when it is the exact one the person trusted for this host:port (TlsTrust).
    return URLSession(configuration: c, delegate: TlsSessionDelegate.shared, delegateQueue: nil)
  }

  /// The predicted view, exactly as the phone does it: gestures must move the picture NOW,
  /// not one round-trip later.
  private var viewCenterHz: Double = 0

  /// SPECTRUM ALIGNMENT ACROSS A RECONNECT.
  ///
  /// Every binary frame carries its own centre `freq`, so the centre is always right. The
  /// SPAN it is drawn at is `binBandwidth`, which arrives SEPARATELY in a `config` JSON
  /// message. On a fresh socket the two are briefly out of step: binary rows can land before
  /// the new config does, so they get painted at the PREVIOUS session's scale — signals show
  /// up in the wrong place until config catches up ("wrong, then snaps right").
  ///
  /// So gate the paint: bump `specSubscribeSeq` every time we (re)subscribe, stamp
  /// `specConfigSeq` when a config arrives, and don't paint a row until the two match — the
  /// scale we would draw with is the scale the server just confirmed. Frames are still
  /// COUNTED (the watchdog needs that); we simply hold the picture until it is trustworthy.
  private var specSubscribeSeq = 0
  private var specConfigSeq = -1
  /// Fail-open: if the server never volunteers a config, don't blank forever. After this many
  /// gated frames (~2s at 10fps) accept the scale we have and paint.
  private var gatedFrames = 0
  private var viewBinBw: Double = 0
  /// Which family of receiver this connection is, for [[ViewMemory]] — one client class serves two.
  private var viewKind: String { isVibe ? "vibe" : "uber" }
  /// A remembered SPAN waiting for the first config to tell us the bin count. ★ It cannot be applied
  /// at connect: span → binBandwidth needs `bins`, and until a config arrives we do not know it.
  private var pendingRestoreSpanHz: Double?

  /// ★ How many times we have argued with the server about the centre / span for THIS view.
  ///   Reset when it agrees, and when the user asks for something new — see sendView.
  private var centreAsserts = 0
  private var spanAsserts = 0
  private var everPainted = false
  private var frameCount = 0
  private var audioCount = 0
  /* ★★★ SELF-HEAL (Stuart, 2026-09-28) — IS WHAT ARRIVES ACTUALLY BEING PLAYED? The liveness
   *  watchdog below reopens the audio socket when PACKETS STOP; nothing caught packets arriving and
   *  NOTHING PLAYING, and WatchAudio has a latch that produces exactly that (see rebuildEngine).
   *  `audioRxTotal` counts every frame Jr can play (not DAB+ AAC, which Jr never decodes) the moment
   *  it lands; WatchAudio counts the frames of real audio its player consumed. AudioSelfHeal — the
   *  SAME file the phone compiles — compares them once a second: receiving and nothing played for
   *  3 s → a fresh decoder + engine + player; still silent → reopen the audio socket; round again,
   *  slower, never permanent. Never while the listener has paused, and never before the audio is
   *  live. Each repair is a crumb (Vitals), so a recurrence leaves evidence on the wrist. */
  private var audioRxTotal: Int64 = 0
  private let heal = AudioSelfHeal()
  private var specBytes  = 0        // DEBUG byte tallies for kbps
  private var audioBytes = 0
  private var rateTimer: Timer?

  // ── Lifecycle ─────────────────────────────────────────────────────────────

  func start() {
    // The LUT (the default palette, Jet) is set by SpikeLink on the shared buffer before start().
    waterfall.contrast = 0          // the DSP does the contrast; the buffer just paints
    waterfall.brightness = 0
    proc.autoContrast = 5           // 10 (UberSDR's own) crushes the noise floor to black

    // .common mode. `Timer.scheduledTimer` installs in DEFAULT mode, and while you are
    // turning the crown the run loop is in TRACKING mode — where default-mode timers do not
    // fire at all. The counters would freeze exactly when you were interacting, which is
    // exactly when you want to read them.
    let t = Timer(timeInterval: 1, repeats: true) { [weak self] _ in
      Task { @MainActor in
        guard let self else { return }
        self.framesPerSec = Double(self.frameCount)
        self.audioPerSec  = Double(self.audioCount)
        self.kbps = Double(self.specBytes + self.audioBytes) / 1024.0
        self.specBytes = 0; self.audioBytes = 0
        let hadAudioThisSec = self.audioCount > 0
        let hadSpectrumThisSec = self.frameCount > 0
        self.frameCount = 0
        self.audioCount = 0

        // AUDIO LIVENESS WATCHDOG (Stuart, 2026-07-21). The spectrum self-heals via
        // reconnectIfNeeded/retrySpectrum, but the audio socket only recovered on an EXPLICIT
        // failed/recv: state. A SILENT audio death — bytes just stop while the socket still looks
        // open — left the waterfall running and the audio gone for good ("faded out, server rough,
        // never came back"). The health signal was spectrum frames, so a live waterfall masked a dead
        // audio path entirely. Fix: if audio was ever flowing and the link is otherwise ALIVE (spectrum
        // frames still arriving, proving server + connection are fine), yet no audio packet has landed
        // for a few seconds, reopen it — re-arming every 5s until it comes home.
        if hadAudioThisSec {
          self.lastAudioAt = Date()
          self.everHadAudio = true
          self.audioRetries = 0          // healthy again — reset the backoff
        }
        if self.everHadAudio, self.status == "live", hadSpectrumThisSec,
           Date().timeIntervalSince(self.lastAudioAt) > 5 {
          self.audioWsState = "audio silent — recovering"
          self.lastAudioAt = Date()      // re-arm: try again in another 5s if still silent
          self.retryAudio()
        }
        self.healTick()

        self.stepLinkManagement()
      }
    }
    RunLoop.main.add(t, forMode: .common)
    rateTimer = t

    startPathMonitor()
    Task { await connect() }
  }

  // ── Network path → transport glyph ONLY ──────────────────────────────────────
  //
  // We watch the path solely to tell the UI what the watch is connected THROUGH (wifi /
  // cellular / iPhone relay) for the status glyph. It deliberately drives NO recovery.
  //
  // An earlier version rebuilt the spectrum socket on interface changes to fix the rare "walk
  // out of the house on wifi" stuck case — but that risked disturbing a connection that was
  // otherwise coping, and the field test WITHOUT it was already near-perfect. So recovery is
  // left entirely to the socket's own failed→retry, the ready-but-silent watchdog and
  // resumeSpectrum (which worked great), and the wifi→cellular launch edge case is handled by a
  // simple close-and-reopen. (Stuart's call, 2026-07-17: revert to what worked.)
  private let pathMonitor = NWPathMonitor()
  private let pathQueue = DispatchQueue(label: "wristsdr.path")

  /// How the watch is reaching the server — for the connection-method glyph (SpikeLink mirrors
  /// this). Updated on every path callback, including the first, so the glyph is right from the start.
  @Published var transport: Transport = .none

  private func startPathMonitor() {
    pathMonitor.pathUpdateHandler = { [weak self] path in
      let tr = UberClient.transportFor(path)
      Task { @MainActor in
        guard let self else { return }
        if self.transport != tr { self.transport = tr }
      }
    }
    pathMonitor.start(queue: pathQueue)
  }

  /// `.other` = the paired-iPhone Bluetooth relay on watchOS (Apple TN3135). Heuristic, kept in
  /// this ONE place. No 4G/5G split — CoreTelephony RAT isn't reliable on watchOS and the glyph
  /// only needs "on the watch's own cellular".
  nonisolated private static func transportFor(_ p: NWPath) -> Transport {
    guard p.status == .satisfied else { return .none }
    // ★★ `.other` FIRST — CORRECTED 2026-07-26 against direct evidence, and this
    // file previously claimed the opposite order was field-verified.
    //
    // Proof: with Jr streaming from a VibeServer on the Mac, the SERVER's own
    // peer address was the iPhone's (192.168.86.245 = stuey3ds-iphone.lan), not
    // the watch's — so every byte was relayed, while this function was returning
    // .wifi. The companion bridge advertises BOTH .other AND .wifi, so a
    // .wifi-first test reports WiFi whenever the phone is merely NEARBY.
    //
    // SpikeLink.startPathMonitor() has always had it this way round, so the two
    // monitors in this app disagreed and the glyph (SpikeLink) was right while
    // this one was wrong. ★ When two code paths answer the same question
    // differently, the tie-breaker is an observation from OUTSIDE both of them —
    // here, who the server says is talking to it.
    if p.usesInterfaceType(.other)    { return .iphone }
    if p.usesInterfaceType(.wifi)     { return .wifi }
    if p.usesInterfaceType(.cellular) { return .cellular }
    return .none
  }

  /// The listener has picked a radio behind the front door — take it and connect.
  ///
  /// ★ Clearing the list is what dismisses the chooser, so it happens FIRST: leaving it up while
  ///   the sockets open would let a second tap choose a different radio mid-connect.
  /// ★★ `pin` is the RADIO's own credential, already verified against
  ///    `/vibeserver/auth/verify` by the picker. Empty means "carry on with whatever credential
  ///    this connection already holds" — which is how a MASTER PIN keeps working: the front door's
  ///    PIN is already in `vibePin`, the picker found it opened this radio, and there is nothing
  ///    new to set. Only a radio with a DIFFERENT PIN of its own arrives here with one.
  func chooseRadio(_ r: VibeRadio, pin: String = "") {
    radioPath = "/r/\(r.id)"
    if !pin.isEmpty { vibePin = pin }
    // ★★ Choosing a radio the picker has just labelled "in use · you can take it", holding the
    //    password, is the deliberate act — the row said so before it was tapped. A free radio
    //    displaces nobody, so it does not ask for the permission.
    if radioBusy[r.id] == true, !adminSuffix.isEmpty { takeoverIntent = true }
    radioChoices = []
    Task { await connect() }
  }

  private func connect() async {
    guard !goingIdle else { return }   // discarded mid-connect (server switch) — don't open anything

    // ★★★ WHICH RADIO — BEFORE ANY SOCKET IS OPENED. Resolving after the fact would mean every
    //     connection to a multi-radio server began with a failed handshake against the door, and
    //     the reconnect logic would then race the resolution. It is done HERE, in the one place
    //     the connection is actually made, rather than in the picker: Jr reaches a server from
    //     several directions (a favourite, the last server on launch, the phone handing one over)
    //     and a check placed on one of those paths silently misses the rest.
    // ★ Only when we have not already chosen. A reconnect keeps the radio it was using — being
    //   thrown back to a chooser because the link blipped would be its own bug.
    if isVibe, radioPath.isEmpty, !goingIdle {
        if let door = await FrontDoor.probe(host: host, tls: secure) {
            if door.radios.count == 1 {
                // ★★ A LIST OF ONE IS NOT A CHOICE. A single-radio V3 still needs the prefix, so
                //    it is resolved silently and the watch shows what it always did.
                radioPath = "/r/\(door.radios[0].id)"
            } else {
                await MainActor.run {
                    radioChoiceName = door.name
                    radioChoices = door.radios
                    probeRadioOccupancy(door.radios)
                    status = "choose a radio"
                }
                return          // ContentView offers the list; picking one calls chooseRadio()
            }
        }
    }

    // ★★★ A NEW STREAM GETS A CLEAN PROCESSOR. Without this the waterfall's derived range
    // outlived the connection that produced it, so a run of corrupt frames on a marginal link
    // left a black waterfall that RECONNECTING COULD NOT FIX — only force-quitting the app.
    // ★ Stuart saw it on VibeServer and reports the same on UberSDR, which fits: both paths
    //   share this one processor instance.
    specDecodeQueue.async { self.proc.reset() }

    // VibeServer: resolve the PIN handshake up front (GET /vibeserver/auth → nonce → HMAC), then open the
    // sockets with the auth suffix. No UberSDR /connection preflight — the shim answers that unconditionally
    // and doesn't need it. The nonce is a reusable 1-hour session credential shared by both WS.
    // ★★ THE REMEMBERED ZOOM, FOR EITHER BACKEND THIS CLASS SERVES — outside the `isVibe` branch on
    //    purpose: a plain UberSDR receiver deserves to reopen at the scale you left it just as much
    //    as a VibeServer does (Stuart: "so that UberSDR KiwiSDR etc remember the rate I last used").
    // ★ Only on a COLD open. On a reconnect `viewBinBw` already holds the zoom the user is looking
    //   at, and reaching for the saved one would undo a mid-session change they had not saved yet.
    if viewBinBw == 0 { pendingRestoreSpanHz = ViewMemory.span(kind: viewKind, host: host) }

    if isVibe {
      restoreVibeState()          // reopen where we left it (per host); else adopt the server's tune on config
      status = "authenticating"
      // ★ RESUME-SAFE. On a reconnect after suspend the first auth can fail transiently — the link is
      // still coming back, DNS/route not settled. A single return left "reconnecting/authenticating"
      // stuck on screen with no recovery until a force-quit. Retry a couple of times with a short
      // backoff before giving up; the bounded session timeout (makeSession) keeps each try honest.
      var ok = await resolveVibeAuth()
      var tries = 0
      // ★ needsPin is NOT a transient failure — retrying cannot fix a PIN we do not
      // have, and each attempt walks the server closer to locking us out. Stop and
      // let the UI ask.
      // ★ #52: nor is a certificate the person declined — asking again a second later would be a nag.
      while !ok, !needsPin, status != "certificate not trusted", tries < 2, !goingIdle {
        tries += 1
        try? await Task.sleep(nanoseconds: 1_500_000_000)
        guard !goingIdle else { return }
        status = "reconnecting"
        ok = await resolveVibeAuth()
      }
      if !ok { return }           // status carries the reason (PIN wrong / locked / offline)
      // ★ ASK WHETHER THE SEAT IS FREE before taking it. A busy server refuses the
      // socket, and a client that just retries hammers a receiver somebody else is
      // using — while showing its own user nothing but "reconnecting". /vibeserver.json
      // says both whether it is busy AND whether a takeover is even possible.
      // ★★ ASKED EVERY TIME NOW, not only when we have no credential. It is also where we learn
      //    `maxUsers`, and the OWNER of a shared receiver must not hijack the room either — being
      //    the operator is not a reason to move everybody's frequency by arriving.
      let busy = await vibeIsBusy()
      if adminSuffix.isEmpty, busy {
        serverBusy = true
        status = "in use"
        return
      }
      // ★★★ ON A SHARED DIAL, ARRIVING IS NOT TUNING — the same rule the phone follows, and Jr was
      //     breaking it in the same way: it restored its per-host tune and ASSERTED it half a second
      //     after connecting, dragging every other listener to the station it remembered (Stuart,
      //     2026-08-23). Dropping `vibeRestored` here does both halves at once: nothing is asserted,
      //     and the first config is ADOPTED instead, so Jr shows the frequency the room is actually
      //     on rather than the one it wanted.
      // ★★ AND ON AN ICOM ALWAYS: the radio IS the dial and stays where its owner left it — a resume asserting
      //    our remembered frequency would retune a stranger's transceiver (or, under the owner lock, earn a
      //    refusal on every return). Known before connecting only because it is remembered per radio.
      if isIcom, vibeRestored {
        vibeRestored = false
        NSLog("[UberClient] Icom — not asserting the saved tune; the radio is the dial")
      }
      if vibeSharedByCount, vibeRestored {
        vibeRestored = false
        NSLog("[UberClient] shared dial (%d listeners allowed) — not asserting the saved tune", vibeMaxUsers)
      }
      openVibeSockets()
      return
    }

    status = "registering"
    if !(await postConnection()) {
      // DO NOT overwrite the reason. postConnection() already put the SERVER'S OWN words in
      // `status`, and clobbering them with "REJECTED by server" threw away the only piece of
      // evidence there was.
      //
      // One retry, on a FRESH session id. The stable id is right — it stops a suspended app
      // stacking a new session on top of the one it abandoned — but it has a failure mode:
      // if the server is still holding that id open, we are locked out of our own session
      // forever, and no relaunch can fix it. Rotating once turns a permanent lockout into a
      // single bad connect.
      let old = status
      guard old != "certificate not trusted" else { return }   // ★ #52: a new session id cannot fix a certificate
      guard rotateSession() else { return }
      status = "retrying (fresh session) · was: \(old)"
      if !(await postConnection()) { return }
    }

    // AUDIO FIRST, THEN SPECTRUM WHEN THE AUDIO SOCKET SAYS IT IS UP.
    //
    // This used to be two guessed sleeps — 1.5s for the session to register, 3s for the rate
    // limiter — and guessed sleeps are why the connection was a lottery. Both numbers were
    // invented, neither was observable, and when either was wrong the socket died.
    //
    // The socket already knows. It reports `.ready` the moment the handshake completes, so
    // the spectrum socket now waits for THAT, not for a clock. The remaining 1s is the one
    // delay that is real and documented: UberSDR rate-limits new WebSockets to 2/sec per IP.
    //
    // Order matters and is not arbitrary: the audio socket is the DURABLE one — it survives
    // lock and background, and it is the only one the user can hear die. The spectrum socket
    // is disposable by design; we already drop and reopen it on every pause/resume. So audio
    // gets the clean slot, and the spectrum goes second because it is the one we know how to
    // lose cheaply.
    // RESET THE GATE. `specOpened` is a one-shot guard, and connect() runs more than once —
    // the retry path calls it, the wrist-up reconnect calls it. Leaving it latched from a
    // previous attempt meant the callback returned early and openSpectrum() was NEVER CALLED
    // AT ALL on any connect after the first. Not "failed": never attempted. That is what an
    // empty `S: —` on screen was telling us, and it is the whole reason the waterfall was
    // missing while the audio was fine.
    specOpened = false

    audioSock.onReady = { [weak self] in
      Task { @MainActor in
        guard let self, !self.specOpened else { return }
        // ★★★ CLAIM THE SLOT WHERE THE OPEN HAPPENS, NOT A SECOND EARLIER. This set the flag,
        //     then SLEPT — and the 8s fallback below reads the same flag. Both paths ran on
        //     build 36 and opened the spectrum socket TWICE, a second apart:
        //         20:50:51 UBER spec open wss://…   20:50:52 spec ws ready
        //         20:50:52 UBER spec open wss://…   20:50:53 spec ws ready
        //     The second open cancels the first, and the server had already answered the first
        //     subscribe with the config — so the config for the LIVE socket never arrived, the
        //     bin array was never sized, and the waterfall stayed black. A guard that is read
        //     across a suspension point is not a guard.
        try? await Task.sleep(nanoseconds: 1_000_000_000)   // the server's 2/sec limit
        guard !self.specOpened else { return }              // re-check AFTER the wait
        self.specOpened = true
        self.openSpectrum()
      }
    }
    openAudio()

    // AND NEVER LET THE SPECTRUM BE HOSTAGE TO THE AUDIO. Chaining the waterfall off the
    // audio socket's handshake is right when the audio comes up — but if it never does, the
    // waterfall must not be punished for it. Open it anyway.
    Task { @MainActor in
      try? await Task.sleep(nanoseconds: 8_000_000_000)
      guard !self.specOpened else { return }
      self.specOpened = true
      self.specWsState = "spec: audio never readied — opening anyway"
      self.openSpectrum()
    }

    audio.start { [weak self] ok, info in
      Task { @MainActor in
        self?.audioLive = ok
        self?.audioRoute = ok ? info : "FAILED: \(info)"
      }
    }
    status = "live"
  }

  private var specOpened = false

  private func postConnection() async -> Bool {
    // ★★★ HONOUR THE SCHEME. This was hardcoded `https://` while every other call site in
    //   this file does `secure ? "https" : "http"` — so a LOCAL UberSDR served over plain
    //   HTTP got a TLS handshake against a non-TLS port and could never connect. Public
    //   UberSDR instances are all https, which is why it was invisible for so long.
    //   ★ Found 2026-07-29 by a test of Stuart's: on a Series 6, OWRX connected by LAN
    //     address and UberSDR did not — which isolated it to this client rather than to
    //     the network, the watch or watchOS.
    let httpScheme = secure ? "https" : "http"
    guard let cu = URL(string: "\(httpScheme)://\(host)\(radioPath)/connection?proto=\(JrVersion.proto)") else {
      status = "bad server URL"; return false
    }
    // ★★★ THE NETWORK WAS INVISIBLE IN JR'S OWN LOG. jr-vitals.log carried seventy lines of audio
    //     and scene state and NOT ONE about a socket or a server — so when UberSDR-by-LAN sat on a
    //     black screen, the log could not say whether the preflight ran, what it answered, or
    //     which URL the sockets tried. We reasoned from symptoms for an hour (2026-08-18).
    //     The phone's fault was cracked the moment it could account for itself; this is that.
    Vitals.crumb("UBER preflight POST \(Vitals.redact(cu))")
    var req = URLRequest(url: cu)
    req.httpMethod = "POST"
    req.setValue("application/json", forHTTPHeaderField: "Content-Type")
    // The same headers the phone sends. It is not obvious that the server cares — but a
    // rejection with no reason and an unfamiliar User-Agent is not the moment to be
    // different for the sake of it.
    // ★ UberSDR is the one backend where we announce the PRODUCT rather than spoofing a
    //   browser, so this string is what an operator actually sees in their user list. The spike
    //   is the product now, and it is called VibeSDR Jr.
    req.setValue(jrUserAgent, forHTTPHeaderField: "User-Agent")
    req.setValue("VibeSDR", forHTTPHeaderField: "X-Requested-With")
    req.httpBody = try? JSONSerialization.data(withJSONObject: ["user_session_id": uuid])
    do {
      // ★ #52: a server with its own certificate is asked about HERE — the first request of an UberSDR
      //   connection — and on "Trust" the same request simply goes again.
      let (data, resp) = try await TlsTrustCenter.data(for: req, session: httpSession, ask: true)
      guard let http = resp as? HTTPURLResponse else {
        status = "no HTTP response"
        return false
      }
      let obj = try? JSONSerialization.jsonObject(with: data)
      let j = obj as? [String: Any]
      let allowed = (j?["allowed"] as? Bool) ?? false
      Vitals.crumb("UBER preflight → HTTP \(http.statusCode) allowed=\(allowed)")
      if !allowed {
        // THE SERVER SAID WHY. Throwing that away and printing "REJECTED" was the single
        // most useless thing this app could have done — the answer was in the response
        // body the whole time.
        let reason = (j?["reason"] as? String)
          ?? String(data: data.prefix(80), encoding: .utf8)
          ?? "no reason given"
        // ★★★ TOO OLD FOR THIS SERVER (BRIEF-v11 §6): an instruction, not "connection lost".
        status = reason == "update-app"
          ? "This server needs a newer VibeSDR Jr \u{2014} update the app"
          : reason == "battery-paused"
          ? "Server in low power state \u{2014} battery \((j?["level"] as? Int) ?? 0)%, back above \((j?["resumeAt"] as? Int) ?? 0)%"
          : "HTTP \(http.statusCode): \(reason)"
      }
      return allowed
    } catch {
      status = error is TlsNotTrusted ? "certificate not trusted" : "connection failed: \(error.localizedDescription)"
      Vitals.crumb("UBER preflight FAILED \(error.localizedDescription)")
      return false
    }
  }

  // ── Spectrum ──────────────────────────────────────────────────────────────

  /// Bumped on every (re)open so a stale ready-but-silent watchdog from a superseded socket
  /// bails instead of tearing down the fresh one.
  private var specOpenSeq = 0

  /* ★★★ THE APPLICATION HEARTBEAT (BRIEF-v11 §9, server: kAppLivenessMs). A WebSocket pong proves
   *  a process, not a listener — a Jr that watchOS left half-alive kept ponging and held the radio
   *  (xavxx, 2026-09-17). A proto ≥ 1 client is therefore judged alive by its APPLICATION messages
   *  alone, and this is the one it sends when nothing else is happening: every 10 s, on every
   *  socket that is open. ★ It keeps going with the wrist down while audio is playing, because
   *  the process is running (background audio) and so is this task — that IS a listener, and the
   *  server must not release them. A Jr that has stopped playing and been left in the background
   *  is suspended, sends nothing, and is released after 30 s — whatever its kernel still pongs. */
  private var heartbeatTask: Task<Void, Never>?
  private func startHeartbeat() {
    heartbeatTask?.cancel()
    heartbeatTask = Task { [weak self] in
      while !Task.isCancelled {
        try? await Task.sleep(nanoseconds: 10_000_000_000)
        guard let self, !self.goingIdle else { return }
        self.specSock.send(json: ["type": "ping"])
        self.audioSock.send(json: ["type": "ping"])
      }
    }
  }

  private func openSpectrum() {
    guard !goingIdle else { return }   // never reopen a torn-down client (server switch)
    startHeartbeat()
    deemphStated = false   // ★ a new socket is a new listener to the server — say the choice again (restoreVibeHw)
    specOpenSeq &+= 1
    let seq = specOpenSeq
    // ★★★ OVERSAMPLE: 1024 BINS, REDUCED ON THE WATCH (BRIEF-jr-vibeserver-display §2).
    //     This used to ask for exactly the display width (128), the one backend where Jr did so —
    //     UberSDR and Kiwi send 1024, OWRX its whole FFT — and the result was the coarse, blurry
    //     VibeServer waterfall Stuart saw beside a clean UberSDR one on the same signal. With 128
    //     bins SignalProcessor's 5-tap smooth ran AT display resolution: a one-pixel carrier was
    //     smeared over five pixels and lost ~4.8 dB of peak. At 1024 the same smooth covers less
    //     than one output pixel after the 8× peak-hold decimate(), so the picture is as sharp as
    //     UberSDR's. It also leaves 8× headroom for the instant local zoom (see localCropFactor).
    // ★ SENT EXPLICITLY, never omitted: leaving `bins=` off gives 1024 only because of the server's
    //   current default, which was 4096 before 4 August 2026 — an older server would send 4096.
    // ★ 1024 is also the CEILING: with per-client DSP the server caps `bins` there and sizes its
    //   zoom FFT to the widest request, so this costs other listeners nothing and more would be
    //   silently capped. Do not "optimise" this back to the display width.
    // ★ UberSDR ignores the param (it sends its own count, which we downsample as before).
    // ★ 1024 on EVERY path, the relay included: Stuart, 2026-09-17 — "keep the servers all as
    //   close as possible to each other in terms of how they display". A 512-on-relay cut was
    //   tried for an hour and reverted; the calibrated link detector never showed the relay short
    //   of budget, and the "reconnecting" it was meant to cure was an indicator tuned for 15 fps.
    let binsParam = isVibe ? "&bins=1024" : ""
    // ★★ NAMED IN THE QUERY TOO. The header is set as well, but a platform may own User-Agent on a
    //    WebSocket upgrade — and when it does, the owner's connection log shows "—" for us. The
    //    server prefers a real header and falls back to this.
    // ★★ nil, never a crash: host and radioPath come from a favourite or a directory row, and a
    //    stray character made URL(string:) nil — the force-unwrap took Jr down on connect.
    guard let url = URL(string: "\(scheme)://\(host)\(radioPath)/ws/user-spectrum?user_session_id=\(uuid)&proto=\(JrVersion.proto)&mode=binary8\(binsParam)\(authSuffix)\(adminWire)&client=\(jrUserAgent.addingPercentEncoding(withAllowedCharacters: .alphanumerics) ?? "VibeSDR-Jr")") else {
      Vitals.crumb("UBER spec open ABORT — not a valid URL for host \(host)")
      status = "bad server URL"
      return
    }

    specSock.onData = { [weak self] d in
      Task { @MainActor in self?.onSpectrumBinary(d) }
    }
    specSock.onText = { [weak self] t in
      Task { @MainActor in self?.onSpectrumJSON(Data(t.utf8)) }
    }
    specSock.onState = { [weak self] st in
      // ★ Crumbed OUTSIDE the main hop so a state that arrives while the app is being suspended
      //   is still written down — that is exactly when the interesting ones arrive.
      Vitals.crumb("UBER spec state: \(st)")
      Task { @MainActor in
        guard let self else { return }
        self.specWsState = st
        // ★ GitHub #52: a certificate the person did not trust — say so, and do not knock on (picking the
        //   server again asks again).
        if st.contains("certificate not trusted") { self.status = "certificate not trusted"; return }
        if st.contains("failed") || st.contains("recv:") { self.retrySpectrum() }
      }
    }
    // SUBSCRIBE ONLY ONCE THE SOCKET IS ACTUALLY UP.
    //
    // This used to fire the instant `open()` was called — before the handshake had finished.
    // `NWConnection.send()` on a connection that is not yet `.ready` does not reliably queue;
    // the subscribe simply evaporated. The socket then opened beautifully, the server never
    // learned which band we wanted, and it sent nothing. Forever.
    //
    // And because the socket had not FAILED, the retry never fired — a silent socket looked
    // exactly like a healthy one. That is the same shape as the frozen-waterfall bug v9 just
    // fixed on the phone, and it is worth saying plainly: an open socket is not a working
    // socket, and only FRAMES prove it.
    specSock.onReady = { [weak self] in
      Vitals.crumb("UBER spec READY — subscribing")
      Task { @MainActor in
        guard let self, self.specOpenSeq == seq else { return }
        self.subscribeSpectrum()
        // ★★★ AND ASK FOR A FRAME RATE, WHICH JR NEVER DID.
        self.applyVibeFrameRate()
        self.armSpectrumWatchdog()
      }
    }
    // ★★ SAY WHO WE ARE. The server logs the User-Agent of the WS upgrade, and without one Jr's
    //    sessions appeared in the owner's connection log as "—" — indistinguishable from a bot or
    //    a bare script, next to browsers that name themselves in full (Stuart, 2026-08-13). An
    //    owner deciding whether to BLOCK an address is exactly who needs to know it is our app.
    //    ★ The /connection POST has always sent it; the SOCKET, which is what the log records,
    //      never did.
    // ★★★ REDACTED: this URL carries the PIN proof (vs_nonce/vs_auth) and any admin ticket, and
    //     jr-vitals.log is a file the user shares with us. Credentials never go into it.
    Vitals.crumb("UBER spec open \(Vitals.redact(url))")
    specSock.open(url: url, headers: [("User-Agent", jrUserAgent)])
  }

  /// FRAMES OR IT DIDN'T HAPPEN. Ready and silent is a real state, and it needs its own way
  /// out — first re-ask for the band, then tear the socket down and start again.
  private func armSpectrumWatchdog() {
    let n = frameCount
    let seq = specOpenSeq
    // "Initialised" = BOTH the binary frames flowing AND a config JSON confirmed for THIS
    // subscription. They arrive as separate messages: if the config is lost but the binary
    // frames aren't, the paint gate fails open and draws with a zero/stale span — a waterfall
    // that never scales, while frameCount happily ticks. Checking frames alone let that slide
    // through forever (audio fine, waterfall dead-on-arrival). Require the config too.
    // ★ An Icom transmitting or off CI-V sends no sweeps ON PURPOSE (the server froze the scope) — healthy.
    func healthy() -> Bool { (frameCount != n && specConfigSeq == specSubscribeSeq) || icomQuiet }
    Task { @MainActor in
      try? await Task.sleep(nanoseconds: 5_000_000_000)
      guard !self.goingIdle, self.specOpenSeq == seq else { return }   // torn down / newer socket supersedes
      guard !healthy() else { return }                       // frames AND config — all well
      self.specWsState = "spec ready but not INITIALISED · re-subscribing"
      self.subscribeSpectrum()

      try? await Task.sleep(nanoseconds: 5_000_000_000)
      guard !self.goingIdle, self.specOpenSeq == seq else { return }
      guard !healthy() else { return }
      self.specWsState = "spec not INITIALISED · reopening"
      self.specSock.cancel()
      self.framesPerSec = 0    // we just cancelled — let retrySpectrum's `framesPerSec == 0` guard pass
                               // even though binary frames WERE flowing (only the config was missing)
      self.retrySpectrum()
    }
  }

  /// What the sockets are actually doing. On screen, because a spike that cannot tell you
  /// why it is empty is not a spike, it is a mystery.
  @Published var wsDiag = ""
  @Published var specWsState = ""

  /// WRIST DOWN KILLS THE SOCKETS, and nothing was watching.
  ///
  /// watchOS suspends the app when the screen sleeps; the WebSockets die with it, and on
  /// wake there is nothing to bring them back — so the waterfall stopped and stayed
  /// stopped. This is the SAME class of bug V9 just fixed on the phone (a spectrum socket
  /// with no watchdog), and finding it here within minutes says something: it is not an
  /// UberSDR quirk, it is what happens to any long-lived socket on a device that sleeps.
  ///
  /// JR would need the same starvation watchdog the phone now has. Noting it as a real
  /// cost, not papering over it — the spike just needs to survive long enough to measure.
  /// Going away — say so, rather than being killed and leaving the server holding a socket
  /// it thinks is alive. Best effort: watchOS may suspend us before this ever runs, which
  /// is precisely why the session uuid above is stable and not fresh each launch.
  func suspend() {
    // DROP THE SPECTRUM. KEEP THE AUDIO. This is the whole point of background audio, and we
    // were defeating it ourselves: suspend() used to cancel BOTH sockets, so the moment the
    // wrist dropped the app shut the audio off — and then we went looking for the watchOS
    // setting that would keep it alive. No entitlement can save audio the app itself kills.
    //
    // The asymmetry is the same one the phone already lives by: nobody is looking at the
    // waterfall with the screen off, so the spectrum socket is pure cost and goes. The audio
    // is the reason the app is still running at all, so it stays — that is what
    // WKBackgroundModes=[audio] and .longFormAudio are FOR.
    specSock.cancel()
    specOpened = false
    // Drop the delayed rows too — on resume we start fresh, and a second of pre-pause
    // spectrum flashing up before the live feed catches on would be worse than the brief
    // "syncing" refill.
    specQueue.removeAll()
    spectrumSyncing = true
    status = "background · audio only"
  }

  /// The app is really going away (not just wrist-down) — let the server go too, rather than
  /// leaving it holding a socket it believes is alive.
  func teardown() {
    pathMonitor.cancel()
    specSock.cancel()
    audioSock.cancel()
    audio.stop()
  }

  /// Go quiet without dying — the user backed out to the instance picker. Drop both sockets and
  /// the audio, but leave the once-only timers/path monitor alone so a later reconnect is cheap.
  func goIdle() {
    heartbeatTask?.cancel(); heartbeatTask = nil

    // TEAR DOWN FOR GOOD — this client is being discarded (server switch / back to picker). Without the
    // goingIdle latch the retry Tasks (which pass their `framesPerSec == 0` guard precisely BECAUSE we
    // zero it here) reopen the sockets, so the old client keeps reconnecting and pegs the CPU while the
    // NEXT server starts on top of it (the "2nd server 93% hang"). Latch it and kill the once-only timers.
    goingIdle = true
    rateTimer?.invalidate(); rateTimer = nil
    pathMonitor.cancel()
    specSock.cancel()
    audioSock.cancel()
    audio.stop()
    specOpened = false
    framesPerSec = 0
    clearRds()            // never carry a station name across to the next server
    status = "idle"
  }
  private var goingIdle = false

  /// Point at a DIFFERENT server and connect fresh (from the picker). `start()` did the one-time
  /// setup; this reuses it. Safe because connect() is built to run repeatedly (retry/wrist-up).
  func reconnect(host newHost: String) {
    host = newHost
    specSock.cancel()
    audioSock.cancel()
    audio.stop()
    specOpened = false
    clearRds()               // different server — start with no station name
    _ = rotateSession()      // fresh session id for the new server
    Task { await connect() }
  }

  /// Wrist back up: the audio never stopped, so only the waterfall needs bringing home.
  /// Foreground recovery — ONE entry for every "came back to the app" case, curing the slow
  /// spectrum restore. Resets the retry backoff (so we never inherit the 2→10 s max built up during
  /// an erratic session), then brings back ONLY what actually died: nothing if frames are still
  /// flowing (a quick glance), the spectrum socket ALONE if audio is warm (the common case — fast,
  /// one RTT, the pixels stay on screen), or a full reconnect if the whole pipe went. Replaces the
  /// old resumeSpectrum-vs-reconnectIfNeeded branch, which after a LONGER background left the status
  /// in limbo — neither path fired promptly and recovery fell to the slow accumulated retry backoff
  /// (the "eternity", 2026-07-23).
  func wake() {
    guard !goingIdle, everHadFrames else { return }   // never got going — the initial connect owns it
    specRetries = 0                                     // ★ fresh, immediate backoff — not the 10 s max
    if framesPerSec > 0 { return }                      // spectrum still flowing — the glance survived
    if audioPerSec == 0 {
      // Whole pipe died (a long suspend killed audio too) — full reconnect. Fast: the session uuid
      // is stable, so the server re-attaches us rather than cold-starting.
      status = "reconnecting"
      specSock.cancel(); audioSock.cancel()
      Task { await connect() }
    } else {
      // Audio is warm, only the spectrum socket died → reopen JUST the spectrum, NOW.
      if status.hasPrefix("background") { status = "live" }
      // ★ The reopened spectrum socket dumps a burst that briefly starves audio over the weak watch
      // link → a stutter (VibeServer only — UberSDR's audio is an independent server channel). Give
      // audio a slightly bigger cushion to ride it out. One-shot: the next tune flushes it, so tuning
      // stays snappy. 0.6s vs the usual 0.35s — deliberately modest to keep listening latency low.
      if isVibe { audio.primeCushion(0.6) }
      specOpened = true
      specSock.cancel()
      openSpectrum()
    }
  }

  func resumeSpectrum() {
    guard status.hasPrefix("background") else { return }
    status = "live"
    specRetries = 0
    specOpened = true
    openSpectrum()
  }

  func reconnectIfNeeded() {
    // ONLY IF IT WAS EVER WORKING, and only if it has been dead for a while.
    //
    // Without those two guards this kills the connection it exists to protect: scenePhase
    // fires `.active` the moment the view appears, when fps is legitimately 0 because
    // nothing has arrived YET — and it cancelled the sockets it had just opened. A
    // watchdog that cannot tell "not started" from "died" is worse than no watchdog.
    guard everHadFrames, status == "live" else { return }
    guard Date().timeIntervalSince(lastFrameAt) > 3 else { return }
    status = "reconnecting"
    specSock.cancel()
    audioSock.cancel()
    Task { await connect() }
  }
  private var everHadFrames = false
  private var lastFrameAt = Date.distantPast
  // Audio-liveness watchdog state (see the rateTimer). lastAudioAt tracks the last second in which
  // an audio packet arrived; everHadAudio gates the watchdog so it never fires before audio has begun.
  private var everHadAudio = false
  private var lastAudioAt = Date.distantPast

  /// UberSDR sends its JSON config as a GZIPPED BINARY frame, not a text frame — the magic
  /// bytes are the only way to tell it from a spectrum frame. (The web client sniffs for
  /// exactly this before reaching for DecompressionStream.)
  private func onSpectrumBinary(_ raw: Data) {
    /* ★★★ EVERY REFUSAL BELOW IS COUNTED AND LOGGED (MsgFaults). These were bare `return`s: a
     *  server sending short, truncated or foreign frames looked exactly like one sending nothing —
     *  a black waterfall and not one line saying why. One bad frame is one dropped row; the socket
     *  and the next frame are untouched.
     * ★ Re-based if it is a slice, because the byte subscripts assume the first byte is index 0. */
    let d = raw.startIndex == 0 ? raw : Data(raw)
    if d.count >= 2, d[0] == 0x1f, d[1] == 0x8b {
      if let un = Gzip.inflate(d) { onSpectrumJSON(un) }
      else { MsgFaults.note("uber spec", "gzip", "\(d.count) B gzip frame would not inflate") }
      return
    }
    guard d.count >= 22 else {
      MsgFaults.note("uber spec", "short", "\(d.count) B binary frame, header is 22")
      return
    }

    let magic: UInt32 = d.withUnsafeBytes { $0.loadUnaligned(fromByteOffset: 0, as: UInt32.self) }
    guard magic == 0x4345_5053 else {             // "SPEC" little-endian
      MsgFaults.note("uber spec", "magic", String(format: "bad magic 0x%08x", magic))
      return
    }

    // COUNT IT HERE. It used to be counted after the `flags` switch — which `return`s early
    // on frame types we don't decode — so a working feed could report 0 fps and the whole
    // measurement was of nothing at all. Count the frame when the frame ARRIVES; whether we
    // like its format is a separate question.
    frameCount += 1
    specBytes += d.count
    everHadFrames = true
    lastFrameAt = Date()

    let flags = d[5]
    let lo: UInt32 = d.withUnsafeBytes { $0.loadUnaligned(fromByteOffset: 14, as: UInt32.self) }
    let hi: UInt32 = d.withUnsafeBytes { $0.loadUnaligned(fromByteOffset: 18, as: UInt32.self) }
    let freq = Double(lo) + Double(hi) * 4_294_967_296

    let body = d.subdata(in: 22..<d.count)

    // binary8: uint8 = clamp(dBFS,-256,0)+256  →  dBFS = uint8 - 256
    switch flags {
    case 0x03:                                     // full uint8
      if bins.count != body.count { bins = [Float](repeating: -120, count: body.count) }
      body.withUnsafeBytes { raw in
        let p = raw.bindMemory(to: UInt8.self)
        for i in 0..<body.count { bins[i] = Float(Int(p[i]) - 256) }
      }
    case 0x04:                                     // delta uint8
      guard body.count >= 2 else { return }
      // ★ If a delta somehow arrives before the config that sizes the array (a reconnect where
      //   the server does not re-send config), fall back to the last declared bin count rather
      //   than dropping the frame. Silently discarding is what made this invisible.
      if bins.isEmpty && binCount > 0 { bins = [Float](repeating: -120, count: binCount) }
      let changes: UInt16 = body.withUnsafeBytes { $0.loadUnaligned(fromByteOffset: 0, as: UInt16.self) }
      var off = 2
      for _ in 0..<Int(changes) {
        guard off + 3 <= body.count else {
          MsgFaults.note("uber spec", "delta8", "claims \(changes) changes, \(body.count) B body — kept what fitted")
          break
        }
        let idx: UInt16 = body.withUnsafeBytes { $0.loadUnaligned(fromByteOffset: off, as: UInt16.self) }
        let val = body[body.startIndex + off + 2]
        off += 3
        if Int(idx) < bins.count { bins[Int(idx)] = Float(Int(val) - 256) }
      }
    case 0x01:                                     // full float32
      let n = body.count / 4
      if bins.count != n { bins = [Float](repeating: -120, count: n) }
      body.withUnsafeBytes { raw in
        // ★ A NaN or infinite bin is a corrupt frame, not a very loud signal: it would poison the
        //   floor tracker's running average for every frame after it. Floor it instead.
        for i in 0..<n {
          let v = raw.loadUnaligned(fromByteOffset: i * 4, as: Float32.self)
          bins[i] = v.isFinite ? v : -120
        }
      }
    case 0x02:                                     // delta float32
      guard body.count >= 2 else { return }
      if bins.isEmpty && binCount > 0 { bins = [Float](repeating: -120, count: binCount) }
      let changes: UInt16 = body.withUnsafeBytes { $0.loadUnaligned(fromByteOffset: 0, as: UInt16.self) }
      var off = 2
      for _ in 0..<Int(changes) {
        guard off + 6 <= body.count else {
          MsgFaults.note("uber spec", "delta32", "claims \(changes) changes, \(body.count) B body — kept what fitted")
          break
        }
        let idx: UInt16 = body.withUnsafeBytes { $0.loadUnaligned(fromByteOffset: off, as: UInt16.self) }
        let v: Float32 = body.withUnsafeBytes { $0.loadUnaligned(fromByteOffset: off + 2, as: Float32.self) }
        off += 6
        if Int(idx) < bins.count { bins[Int(idx)] = v.isFinite ? v : -120 }
      }
    default:
      // Say so, loudly. An unhandled frame type used to be a silent `return` — the frame
      // counter ticked up and the waterfall stayed black, which looks like a render bug and
      // is a protocol bug.
      unknownFlags = flags
      MsgFaults.note("uber spec", "flags", "frame format 0x\(String(flags, radix: 16)) not decoded")
      return
    }

    centerHz = freq

    // GATE ON A FRESH CONFIG. Until the server has confirmed the scale for THIS subscription,
    // any row we draw would use a span left over from the last one — the reconnect-misalignment
    // bug. Hold the paint (frames are already counted above, so the watchdog still sees life).
    // Fail open after ~2s so a server that never re-sends config can't blank us forever.
    /* ★★★ INSTANT LOCAL ZOOM (BRIEF-jr-vibeserver-display §3). While the server has not yet
     *  confirmed a ZOOM-IN, the rows still arriving carry the OLD, wider span — and at 1024 bins
     *  over WaterfallBuffer.width columns (256 → 4×) there is real resolution to spare. So instead of holding the paint
     *  and leaving the crown feeling stuck for a beat, crop the last real row around the VFO by
     *  the ratio asked for and draw it at once; the server's own rows take over the moment its
     *  config lands (specConfigSeq catches up). Nothing is stretched: the crop is clamped so at
     *  least one genuine bin lands on every pixel. A zoom OUT has nothing to crop from, and a
     *  crop beyond 8× would be invented pixels — both keep the old hold-the-last-row behaviour.
     *  ★ The crop is taken AFTER the unwrap below; cropping the raw frame centres on the wrong bin.
     *  ★ VibeServer only to start with, as the brief says. */
    var cropFactor = 1.0
    if specConfigSeq != specSubscribeSeq {
      gatedFrames += 1
      let n0 = bins.count
      let maxCrop = Double(n0) / Double(WaterfallBuffer.width)
      let want = (isVibe && viewBinBw > 0 && binBandwidth > 0) ? binBandwidth / viewBinBw : 1
      if n0 >= 2 * WaterfallBuffer.width, want > 1.001, want <= maxCrop + 0.001 {
        cropFactor = min(want, maxCrop)
        if gatedFrames == 1 { Vitals.crumb("UBER local zoom ×\(String(format: "%.2f", cropFactor)) while waiting for config") }
      } else {
        if gatedFrames == 1 { Vitals.crumb("UBER paint GATED — waiting for config (sub=\(specSubscribeSeq) cfg=\(specConfigSeq))") }
        if gatedFrames < 20 { return }
        Vitals.crumb("UBER paint gate FAILED OPEN after 20 frames — drawing anyway")
        specConfigSeq = specSubscribeSeq          // give up waiting; draw with what we have
      }
    } else {
      gatedFrames = 0
    }
    // ★ The one line that says the picture is real. Everything else in this file can be healthy
    //   while this never happens — which is precisely what the black waterfall was.
    if !everPainted { everPainted = true; Vitals.crumb("UBER FIRST ROW PAINTED (bins=\(bins.count))") }

    // ── THE COST JR PAYS. Unwrap, then the full DSP, then the paint. Every frame.
    var n = bins.count
    guard n > 1 else { return }
    if unwrapped.count != n { unwrapped = [Float](repeating: 0, count: n) }
    let half = n / 2
    // radiod sends [DC→+Nyquist, −Nyquist→DC]; the display wants [negative, positive].
    // Without this every signal is drawn half a span from where it actually is.
    for i in 0..<half { unwrapped[i] = bins[half + i] }
    for i in 0..<half { unwrapped[half + i] = bins[i] }
    // The local crop, centred: the view is VFO-centred by design (sendView is always sent with
    // the tuned frequency), so the middle of the unwrapped row IS the VFO.
    let fullSpan = binBandwidth * Double(n)
    var rowSpan = fullSpan
    if cropFactor > 1 {
      let keep = max(WaterfallBuffer.width, Int((Double(n) / cropFactor).rounded()))
      let start = (n - keep) / 2
      unwrapped = Array(unwrapped[start ..< start + keep])
      rowSpan = fullSpan * Double(keep) / Double(n)
      n = keep
    }

    // ★★★ THE DSP RUNS OFF MAIN. It used to run here, on the main actor, every frame — the
    // histogram, the 5-tap smooth, the normalise/clip/stretch and the decimate. On a watch that
    // competes with UI rendering and keeps a core awake that could otherwise idle, so it costs
    // responsiveness AND battery (Stuart, 2026-07-28: "we need to optimise for CPU and Power
    // consumption"). Main now only hands over a buffer and takes back a finished row.
    // ★ `proc`, `out256` and the working copy live on specDecodeQueue and are touched nowhere else.
    let work = unwrapped
    let centre = freq, span = rowSpan, packetSnr = chanSnr, packetDbfs = chanDbfs
    specDecodeQueue.async { [weak self] in
      guard let self else { return }
      let row = self.proc.process(work, centerHz: centre, bwHz: span)
      let dec = self.decimate(row, to: WaterfallBuffer.width)
      let lvl = self.proc.level, snr = self.proc.snrDb
      Task { @MainActor in
        self.signalLevel = lvl      // SNR bar — computed for free inside process()
        // Meter SNR from radiod's per-packet CHANNEL SNR (zoom-independent, the true number, same
        // as the phone) when we have it; fall back to the spectrum SNR only until the first audio
        // packet lands.
        self.signalDb   = packetSnr.isNaN ? snr : packetSnr
        self.signalDbfs = packetDbfs
        // WaterfallBuffer DROPS rows that aren't exactly its width, silently. A blank waterfall
        // with a healthy frame count is exactly what that looks like.
        // DELAY THE ROW instead of drawing it now. The audio runs a ~1s cushion for stability,
        // so a live spectrum sits ~1s AHEAD of the sound — you see a signal, then hear it a beat
        // later, which with a trace on screen is glaring. Hold each row the same ~1s and the two
        // line up. Drained on the main actor from the render tick (see drainSpectrum).
        if dec.count == WaterfallBuffer.width {
          self.rowsPushed += 1
          let t = ProcessInfo.processInfo.systemUptime
          /* ★★★ A BURST IS ONE ROW. While the app is suspended (wrist down) the socket's bytes
           *  queue in the network stack; on wake the whole backlog lands in one go, is decoded in
           *  one go and stamped with the WAKE time — so the drain's age check (which only catches
           *  rows that aged in the queue) saw them as fresh and played the lot: still "speeding up
           *  on wrist up" after 106 (Stuart, 2026-09-17). Rows are due one per interval; two rows
           *  stamped within half an interval of each other cannot both be "now", so the newer
           *  REPLACES the older. A waterfall is a record of now, not a tape. */
          let burstGap = 0.5 / Double(Self.fixedFps)
          if let last = self.specQueue.last, t - last.t < burstGap {
            self.specQueue[self.specQueue.count - 1] = (t, dec)
          } else {
            self.specQueue.append((t, dec))
          }
        }
      }
    }
  }

  // ── Spectrum delay (audio-sync) ─────────────────────────────────────────────
  private var specQueue: [(t: Double, row: [UInt8])] = []
  private var lastSpecPush: Double = 0
  /// Match the audio cushion (WatchAudio.targetQueued), less the spectrum's own inherent
  /// latency (~0.20s), so signal and sound arrive together. COUPLED to targetQueued: when the
  /// cushion moves, this must move with it or the waterfall and audio de-sync.
  /// Dialled in by ear against the buzzer (UVB-76). The audio cushion breathes a little with
  /// network jitter, so no fixed delay is always perfect — this minimises the average error.
  /// LOWERED 0.35 -> 0.15 (2026-07-17) tracking targetQueued 0.55 -> 0.35 (same 0.20 gap) —
  /// see the WatchAudio.targetQueued note for why the cushion shrank.
  private let spectrumDelay: Double = 0.15
  /// True while the delay buffer is refilling after a resume — nothing old enough to draw
  /// yet, so the UI says "syncing" rather than showing a frozen picture.
  @Published var spectrumSyncing = false

  /// Push every row that has now waited out the delay. MUST be called on the main actor
  /// (the WaterfallBuffer is drawn from a non-isolated Canvas closure — pushing from there
  /// would trap). ContentView calls this from its 20fps driver tick.
  private var lastDrainAt: Double = 0
  func drainSpectrum(now: Double) {
    /* ★★★ THE WRIST CAME BACK UP — DO NOT REPLAY WHAT IT MISSED. This queue is drained by the
     *  20 fps render clock, which stops while the screen is off; rows kept arriving (the socket
     *  stays open through the wrist-down grace period). On wake every one of them had aged past
     *  spectrumDelay, so all of them went to the waterfall in ONE tick, its catch-up rate kicked
     *  in, and the last few seconds played "at hyper speed" (Stuart, 2026-09-17). A waterfall is
     *  a record of NOW: after a gap keep only the freshest row and start from there. */
    if lastDrainAt > 0, now - lastDrainAt > 1.0, specQueue.count > 1 {
      Vitals.crumb("UBER spectrum queue: dropped \(specQueue.count - 1) rows aged during a \(Int(now - lastDrainAt))s pause")
      specQueue.removeFirst(specQueue.count - 1)
    }
    lastDrainAt = now
    // ★ And a ceiling regardless: more than ~2 s of rows waiting is latency, never insurance.
    if specQueue.count > 12 { specQueue.removeFirst(specQueue.count - 12) }
    while let first = specQueue.first, now - first.t >= spectrumDelay {
      waterfall.push(row: first.row)
      specQueue.removeFirst()
      lastSpecPush = now
    }
    // Refilling after a pause: rows are arriving but none has aged in yet, and we haven't
    // drawn for a moment. Say so.
    spectrumSyncing = !specQueue.isEmpty && (now - lastSpecPush) > 0.3
  }

  /// UberSDR sends 1024 bins; the watch draws 256. So three quarters of every frame is
  /// received, DSP'd, and then thrown away — which is the concrete argument for making
  /// `binCount` requestable in the VibeServer protocol rather than inherited.
  ///
  /// PEAK, not mean. Averaging four bins together buries a narrow carrier in the noise
  /// beside it — the signal you are hunting is exactly the one a mean would erase.
  nonisolated private func decimate(_ row: [UInt8], to width: Int) -> [UInt8] {
    let n = row.count
    if n == width { return row }
    guard n > 0 else { return [] }
    if out.count != width { out = [UInt8](repeating: 0, count: width) }
    let ratio = Double(n) / Double(width)
    for i in 0..<width {
      let lo = Int(Double(i) * ratio)
      let hi = min(n, max(lo + 1, Int(Double(i + 1) * ratio)))
      var m: UInt8 = 0
      for k in lo..<hi where row[k] > m { m = row[k] }
      out[i] = m
    }
    return out
  }

  private var bins: [Float] = []
  private var unwrapped: [Float] = []
  nonisolated(unsafe) private var out: [UInt8] = []   // specDecodeQueue only, with proc
  /// Non-zero = the server is sending a frame format we do not decode, and the waterfall is
  /// black for a reason that has nothing to do with the waterfall.
  @Published var unknownFlags: UInt8 = 0
  /// Rows actually handed to the renderer. `fps` counts frames RECEIVED — if these two
  /// disagree, the data is arriving and being thrown away, which is a completely different
  /// bug from the data not arriving.
  /* ★ A diagnostic counter, read by SpikeLink's poll — NOT @Published: that invalidated every
   *  observer of this object at frame rate for a number nobody draws. */
  var rowsPushed = 0

  private func onSpectrumJSON(_ d: Data) {
    // ★ Parsed through MsgFaults, not `try?`: a message we cannot read is dropped, counted and
    //   logged — the old `try?` made it indistinguishable from a message never sent.
    guard let j = MsgFaults.json("uber spec", d) else { return }
    let type = j["type"] as? String
    if type == "hwinfo" { onHwInfo(j); return }         // VibeServer: offered gains/rates + owner ceiling
    /* ★★★ THE GATE'S OWN READING (BRIEF-jr-vibeserver-display §4). A VibeServer sends, on every
     *  spectrum frame, the value its squelch compares — `chan` is THIS listener's tuned-channel
     *  power in dBFS (per-listener squelch, 5.6.14) and `floor` the noise floor beside it. Jr
     *  ignored the message and fed the dBFS needle scale ((db+130)/90) with the SPECTRUM SNR,
     *  so 25 dB of SNR read as 1.7 and the bar sat pinned at full (xavxx, Discord, 2026-09-17).
     *  ★ NO −30 here: that correction is radiod's audio-packet offset and is UberSDR-only. */
    if type == "sig", isVibe {
      if let chan = j["chan"] as? Double, chan.isFinite {
        chanDbfs = chan
        if let floor = j["floor"] as? Double, floor.isFinite { chanSnr = chan - floor }
      }
      return
    }
    if type == "rds" {
      // Station naming from WFM RDS. An empty ps IS the "station lost" signal (the server change-detects
      // and sends it once), so assigning it straight through clears the band strip — no stale name.
      // ★★ Decoded off the air — cleaned (SafeText) like every other station name.
      rdsPs   = SafeText.clean(j["ps"], max: 16)
      rdsText = SafeText.clean(j["radiotext"], max: 128)
      return
    }
    // ★ Session warnings arrive as their own message (T-120 / T-30). Treat them as a
    // clock correction, not as the only source of truth: driving the countdown purely
    // off these showed a 30-minute listener NOTHING for 28 minutes, which reads as the
    // limit not having taken. `sessionSecsLeft` on config is the deadline; this is the
    // nudge.
    // The server's verdict on an unlock attempt. `refused` means the password was
    // wrong (or we are locked out); either way adminOk is the server's word.
    // ★ THE AGC MADE VISIBLE. sysGain moves as the loop works, which is the only way
    // to tell a working AGC from a stuck one without disabling it and wiggling a
    // slider — the very workaround that diagnosed the original bug.
    // ★★ EVICTED — the owner took the receiver with an admin override. TERMINAL: the
    // shim's comment is explicit that the displaced client must not retry, because
    // every client auto-reconnecting is what made plain takeover unworkable (two
    // listeners displacing each other forever). Jr ignored this message entirely, so
    // the watch just saw the socket close and started reconnecting — the listener was
    // thrown off with no idea why (Stuart, on the wrist, 2026-07-28).
    // ★★ THE SERVER TURNING US AWAY IS TERMINAL — never retried. Each of these is
    // a deliberate refusal, and the default reconnect would hammer a receiver that
    // is busy telling us to go away, while showing our own user nothing but
    // "reconnecting". The web client has said this properly for a while; Jr and the
    // phone handled NEITHER message, so a listener whose time ran out simply
    // dropped and started reconnecting (2026-07-28).
    if type == "session_expired" {
      sessionEnded = true
      cooldownSecs = (j["cooldown"] as? NSNumber)?.intValue ?? 0
      // ★ goIdle(), not just the latch: the latch stops REOPENING, but the audio
      // socket already open keeps playing. The web client had exactly this —
      // audio came back under a "TIME UP" screen once the cooldown lapsed. A
      // terminal refusal must reach EVERY socket, not only the one that heard it.
      goIdle()
      status = "session ended"
      return
    }
    if type == "cooldown" {
      cooldownRefused = true
      cooldownSecs = (j["secs"] as? NSNumber)?.intValue ?? 0
      // ★ goIdle(), not just the latch: the latch stops REOPENING, but the audio
      // socket already open keeps playing. The web client had exactly this —
      // audio came back under a "TIME UP" screen once the cooldown lapsed. A
      // terminal refusal must reach EVERY socket, not only the one that heard it.
      goIdle()
      status = "cooldown"
      return
    }
    // ★★★ DISCONNECTED BY THE OWNER, OR BLOCKED. Jr parsed neither, so a kicked watch saw the
    //     socket close and reconnected — straight back in, or into a refusal it then retried for
    //     ever (Stuart, 2026-11-01: "the apple watch needs to handle being booted"). `secs` is the
    //     time LEFT, and comes with every refused reconnect too, so it is never stale.
    if type == "kicked" {
      kicked = true
      kickedSecs = (j["secs"] as? NSNumber)?.intValue ?? 0
      goIdle()
      status = "disconnected by the owner"
      return
    }
    if type == "banned" {
      banned = true
      goIdle()
      status = "no access"
      return
    }
    if type == "evicted" {
      evicted = true
      // ★★ AND LET THE CREDENTIAL GO. Somebody proved the same password more recently, and the
      //    newest login wins. Keeping the ticket would make the next reconnect a takeover and put
      //    the two clients into a fight over the radio.
      adminSuffix = ""; adminTicket = ""; adminProved = false
      // ★ goIdle(), not just the latch: the latch stops REOPENING, but the audio
      // socket already open keeps playing. The web client had exactly this —
      // audio came back under a "TIME UP" screen once the cooldown lapsed. A
      // terminal refusal must reach EVERY socket, not only the one that heard it.
      goIdle()
      status = "taken over by the owner"
      return
    }
    /* ★★★ THE SERVER'S REFUSALS, WHICH JR NEVER PARSED AT ALL.
     *
     *  `notice` carries two different things: `text` is the owner's STANDING message to
     *  listeners, and `why` is a REFUSAL of something this watch just asked for — "the notches
     *  are on automatic — …", "the operator has reserved the notch filters", "the operator has
     *  fixed this …". Jr handled neither, so a control an owner had locked simply did nothing and
     *  said nothing. Stuart, 2026-09-13: "the controls just appear dead."
     *
     *  ★★ INTO `status`, WHICH IS JR'S TRANSIENT LINE — no new UI, and the same slot the takeover
     *     and admin refusals above already use. The owner's standing `text` is deliberately NOT
     *     shown here: it is persistent by nature and the watch has no slot that can hold it
     *     without displacing the tuning readout. Refusals are what a listener needs at the moment
     *     they press something.
     *  ★ Same omission as the phone's, where `notice` WAS handled but only `text` was read. One
     *     rule, three readers, and the refusal half was missing in every one. */
    if type == "notice" {
      if let why = j["why"] as? String, !why.isEmpty {
        // ★ On an Icom a refusal is the owner lock or the radio saying no — into the wrist's notice pill, at most
        //   once per 4 s (icomSay), never into `status`, which the audio self-heal and link logic read as state.
        if isIcom { icomSay(SafeText.clean(why, max: 140)) } else { status = why }
      }
      return
    }
    /* ★★★ AN ICOM'S STATUS LINE — the S-meter (≤ 4/s), TX, link, mode, FIL, span; on join straight after hwinfo and
     *  on every change. The S-meter is drawn from THIS, never from SPEC bins: the scope is relative to the radio's
     *  REF level, not dBFS. The status line is newer than the last hwinfo for what it carries (merged()). */
    if type == "icom" {
      guard let st = IcomStatus.parse(j) else { return }
      icomSDb = st.sDbOverS9
      if let ic = icom {
        let next = ic.merged(st)
        if next != ic { icom = next; applyIcomState() }
      }
      return
    }
    if type == "rspstat" {
      /* ★★★ HOW MANY LNA STATES EXIST **AT THIS FREQUENCY** — and it is not what hwinfo said.
       *  `lnaStates` arrives from hwinfo as a per-MODEL capability, but the count is per BAND: an
       *  RSP1A offers seven states on medium wave and ten higher up, per the API's own tables. So
       *  the stepper's range covered states the radio silently clamps away, AND the displayed
       *  figure was wrong, because rspLna is computed by subtracting from this very number. Only
       *  the server knows which band the radio is in, so only the server may say — it sends
       *  `lnaN` on every rspstat, and the web client has used it for weeks.
       *  ★ Guarded on > 0 so an older server, or the moment before the first stat arrives, keeps
       *    the capability value rather than collapsing the range to nothing. */
      if let n = (j["lnaN"] as? NSNumber)?.intValue, n > 0 { lnaStates = n }
      sysGainDb = (j["sysGain"] as? NSNumber)?.doubleValue ?? sysGainDb
      rspLna    = max(0, lnaStates - 1) - ((j["lna"] as? NSNumber)?.intValue ?? 0)
      rspIfGr   = (j["ifgr"] as? NSNumber)?.intValue ?? rspIfGr
      /* ★★★ AND THE REST OF WHAT THE SERVER HAS ALWAYS SENT. rspstat carries seventeen fields;
       *  Jr read five. Each of these drives something that was wrong or missing:
       *  · autoNotch/userNotch — WHO OWNS THE NOTCHES. With automatic notching on the server
       *    refuses a listener's notch outright, so a live toggle here was a dead control.
       *  · rfAgc/agcSet — our RF loop and the IF AGC's target, neither of which Jr knew existed.
       *  · gainStuck — the SDRplay gain API has frozen; every figure above is stale. */
      rspAutoNotch = ((j["autoNotch"] as? NSNumber)?.intValue ?? 0) != 0
      rspUserNotch = ((j["userNotch"] as? NSNumber)?.intValue ?? 1) != 0
      rspRfAgc     = ((j["rfAgc"] as? NSNumber)?.intValue ?? 0) != 0
      rspAgcSet    = (j["agcSet"] as? NSNumber)?.intValue ?? rspAgcSet
      rspGainStuck = ((j["gainStuck"] as? NSNumber)?.intValue ?? 0) != 0
      rspOverload = ((j["overload"] as? NSNumber)?.intValue ?? 0) != 0
      radioSettling = ((j["settling"] as? NSNumber)?.intValue ?? 0) != 0
      return
    }
    if type == "admin" {
      adminOk = (j["ok"] as? Bool) ?? false
      if (j["refused"] as? Bool) == true { status = "admin password refused" }
      // ★★ SUPERSEDED — an owner proved the same password more recently elsewhere, and admin is
      //    exclusive with the newest login winning. Let the credential GO: holding it would leave
      //    this watch believing it is still admin, and re-presenting it on the next reconnect.
      //    Not a refusal — nothing was mistyped — so it does not take the refused wording.
      if (j["superseded"] as? Bool) == true {
        adminSuffix = ""; adminTicket = ""; adminProved = false
        status = "admin moved to a newer login"
      }
      return
    }
    // ── The shared dial's own messages ─────────────────────────────────────────
    if type == "dial" {
      Task { @MainActor in
        self.dialMode      = (j["mode"] as? String) ?? "exclusive"
        self.dialTuner     = (j["tuner"] as? NSNumber)?.intValue ?? 0
        self.dialMine      = (j["mine"] as? Bool) ?? false
        self.dialYou       = (j["you"] as? NSNumber)?.intValue ?? 0
        self.dialListeners = (j["listeners"] as? NSNumber)?.intValue ?? 0
        self.dialDecoding  = (j["decoding"] as? Bool) ?? false
        // ★★ Ask before tuning: read, never worked out. Absent (an older server, or the owner's switch off) = free.
        let askFirst = (j["askFirst"] as? Bool) ?? false
        self.dialTuneLocked = askFirst && ((j["tuneLocked"] as? Bool) ?? false)
        self.dialAskState   = askFirst ? ((j["askState"] as? String) ?? "") : ""
        if self.dialTuneLocked { self.dialArmed = false }   // ★ an arm from before the lock must not survive it
        // ★★ AND THE ROOM'S RECEIVER SETTINGS (Stuart, 2026-10-21: "lock gain too") — gain, AGC, the RSP / HF+
        //    rows, de-emphasis, stereo, the FM DSP: everybody's on a shared dial, so not sent while locked.
        self.specSock.refusedTypes = self.dialTuneLocked ? Self.askSharedSettings : []
      }
      return
    }
    // ★★★ ALREADY LISTENING ON ANOTHER RADIO OF THIS SERVER — one radio per address, deliberately,
    //     so one visitor cannot hold every radio of a multi-radio server at once. The server says so
    //     within microseconds and names the radio; Jr ignored the message entirely and sat on
    //     "waiting for signal" until something else timed out, so a rule working exactly as designed
    //     looked like a dead server.
    //  ★★ A WATCH IS THE MOST LIKELY THING TO TRIP IT AND THE LEAST OBVIOUS: it tunnels through its
    //     paired iPhone, so the two share ONE address and count as one listener — while an iPad,
    //     having its own, never does. That asymmetry is exactly how ff-mish found it (GitHub #21).
    //  ★ Terminal: there is no slot to wait for, so retrying cannot help. Closing the other radio
    //    frees this one at once, and that is the only instruction worth putting on a watch screen.
    if type == "elsewhere" {
        let radio = (j["radio"] as? String) ?? "another radio"
        Task { @MainActor in
            self.vibeDiag = "Already listening to \(radio) on this server — one radio per address. "
                          + "Close it (or the phone/watch sharing this address) to free this one."
            self.status = "refused: already listening elsewhere"
        }
        return
    }
    if type == "dial_refused" {
      Task { @MainActor in
        self.dialRefusedNote = "This receiver is listen-only — the owner tunes it."
      }
      return
    }
    if type == "said" {
      let from = (j["from"] as? NSNumber)?.intValue ?? 0
      let id   = (j["id"] as? String) ?? ""
      let isAdmin = (j["admin"] as? NSNumber)?.boolValue ?? ((j["admin"] as? Bool) ?? false)
      // ★ AN ID WE CANNOT DRAW IS DROPPED, not shown raw: a newer server may know a phrase this
      //   build does not, and showing `decode_done` on the wrist would be worse than silence.
      guard !id.isEmpty, CannedDial.text(id) != nil else { return }
      Task { @MainActor in
        self.chatLines.append(ChatLine(from: from, phrase: id, admin: isAdmin))
        if self.chatLines.count > 40 { self.chatLines.removeFirst(self.chatLines.count - 40) }
        // ★ Your own phrase echoing back as an unread badge would be absurd.
        if from != self.dialYou { self.chatUnread += 1 }
      }
      return
    }
    if type == "dab" || type == "dab_off" || type == "dab_error" {
      onDabJSON(type ?? "", j)
      return
    }
    if type == "session_warning" {
      if let left = (j["secsLeft"] as? NSNumber)?.intValue { sessionSecsLeft = left }
      return
    }
    Vitals.crumb("UBER json: type=\(type)")
    guard type == "config" else { return }
    configSaysIcom = (j["icom"] as? Bool) == true   // ★ the Icom fact rides every config — see isIcom
    if isVibe { UserDefaults.standard.set(true, forKey: seenKey) }   // ★ the radio has said what it is — see radioSeen
    /* ★★★ THE SCALE IS CHECKED BEFORE IT IS ADOPTED. binCount sizes an array (a negative one
     *  TRAPS, a vast one is an allocation the watch cannot make), and centreFreq/binBandwidth feed
     *  every Int conversion of the view below — Int(Double) traps on NaN, infinity and anything past
     *  Int's range, which on arm64_32 is ±2.1 billion. A config with a nonsense scale is refused
     *  field by field, counted and logged; the rest of the message still applies. */
    if j["binCount"] != nil, Wire.inRange(j["binCount"], 1...65_536) == nil {
      MsgFaults.note("uber spec", "config", "binCount \(String(describing: j["binCount"]).prefix(24)) refused")
    }
    if j["binBandwidth"] != nil, Wire.inRange(j["binBandwidth"], 0.001...1.0e9) == nil {
      MsgFaults.note("uber spec", "config", "binBandwidth \(String(describing: j["binBandwidth"]).prefix(24)) refused")
    }
    if j["centerFreq"] != nil, Wire.inRange(j["centerFreq"], 0...1.0e11) == nil {
      MsgFaults.note("uber spec", "config", "centerFreq \(String(describing: j["centerFreq"]).prefix(24)) refused")
    }
    if let bcD = Wire.inRange(j["binCount"], 1...65_536) {
      let bc = Int(bcD)
      binCount = bc
      // ★★★ SIZE THE BIN ARRAY HERE — A DELTA CANNOT CREATE IT.
      //
      //     ★ CORRECTED 2026-08-18, same night: I claimed the server sends "nothing but deltas".
      //       It does NOT — `scripts/probe-ubersdr.py` sees flags 0x03 (full) AND 0x04 (delta).
      //       The full frame arrives IMMEDIATELY on subscribe, and my capture windows all began
      //       after it. I read the absence of evidence in a badly-timed sample as evidence of
      //       absence, and wrote it into a commit message as a fact.
      //     What actually starved this path was the DOUBLE SUBSCRIBE (see connect()): the config
      //     and the full frame both went to a socket that was cancelled a second later, so the
      //     live socket had neither. Our delta path writes through `if Int(idx) < bins.count`
      //     and `bins` was only ever sized by a full frame, so every change was then discarded
      //     in silence — the symptom, not the cause.
      //     Frames counted, fps healthy, socket green, waterfall BLACK, audio perfect (Stuart,
      //     2026-08-18: "spectrum doesn't work until I zoom… soon as I zoom it snaps into
      //     existence"). Zooming worked because a parameter change makes the server emit one
      //     full frame, which sized the array the deltas needed all along.
      // ★★ THE CONFIG IS THE RIGHT PLACE. It is the message that DECLARES the bin count, it
      //    arrives before the frames, and it is re-sent on every subscription — so the array
      //    exists before the first delta can need it, and it is re-made whenever the scale
      //    changes. Waiting for a full frame was an assumption about the server's encoder, not
      //    a fact about the protocol.
      // ★ −120 dBFS is the same floor a full frame initialises with, so a partially-filled
      //   first row reads as noise rather than as signal.
      if bc > 0 && bins.count != bc {
        bins = [Float](repeating: -120, count: bc)
        Vitals.crumb("UBER config: binCount=\(bc) → sized the bin array")
      }
    }
    if let bb = Wire.inRange(j["binBandwidth"], 0.001...1.0e9) { binBandwidth = bb }
    if let cf = Wire.inRange(j["centerFreq"], 0...1.0e11) { centerHz = cf }
    // The server has confirmed the scale for the current subscription — rows may paint now.
    specConfigSeq = specSubscribeSeq

    // ADOPT THE VIBESERVER'S CURRENT TUNE. Unlike real UberSDR (where the client drives the radio),
    // VibeServer holds its OWN state — it's already tuned (e.g. 96.6 FM, set on the phone) and streaming
    // that audio. So on the FIRST config we must MATCH the server, not force our 648 kHz/AM default onto
    // it (which left the spectrum viewing off-band as a bouncing line while the audio played 96.6 FM).
    // If we have a saved tune for this host we've already restored + asserted it in openVibeSockets, so
    // skip.
    if isVibe, !vibeAdopted {
      vibeAdopted = true
      if !vibeRestored, centerHz > 0 {
        frequency = centerHz
        viewCenterHz = centerHz
        /* ★★★ TAKE THE MODE THE SERVER SENDS. The comment here said "the shim doesn't send the
         *     current MODE, so infer it" — and it DOES: every config carries `mode`, which the
         *     follow-the-dial branch below has been reading since 2026-08-20. So this guessed at
         *     something it was being told, and the guess only covers FM: join a room listening on
         *     6.8 MHz USB and Jr showed its own default instead.
         * ★★★ WHICH IS NOT A COSMETIC ERROR ON A SHARED DIAL. Jr's mode rides every tune it sends,
         *     so the first time the wearer moves the crown the room is switched to whatever Jr
         *     happened to be showing — the same fault the phone shipped twice today, arriving one
         *     step later (Stuart, on the phone: "still changed WFM into USB").
         *  ★ The FM inference stays as a FALLBACK, for a server old enough not to say. */
        if let m = j["mode"] as? String, !m.isEmpty {
          mode = m
          if let d = Self.modeBW[m] { bwLow = d.low; bwHigh = d.high }
        } else if centerHz >= 87_000_000, centerHz <= 108_500_000 {
          mode = "wfm"
          if let d = Self.modeBW["wfm"] { bwLow = d.low; bwHigh = d.high }
        }
      }
    }

    // ★★★ FOLLOW THE DIAL WHEN SOMEBODY ELSE TURNS IT. On a shared-VFO VibeServer (unlocked radio,
    //     more than one user) the frequency moves because ANOTHER listener moved it. Jr adopted the
    //     server's tune only once, in the first-config negotiation above — so the audio followed and
    //     the readout, the mode, the RDS keying and the band plan did not. The browser and the phone
    //     both had the identical gap; this is the same fix on the wrist (2026-08-20).
    //
    // ★★ TWO QUESTIONS, TWO THRESHOLDS, and collapsing them is the bug the phone shipped first.
    //    The READOUT adopts EVERY move over 100 Hz, because a dial that lags reads as wrong: gated
    //    on the demodulator bandwidth instead (~200 kHz on WFM), 100 kHz steps never qualified and
    //    the watch settled on a different station from the one it was playing — "on the webclient i
    //    am on 96.6 but on the moto its on 96.4" (Stuart, 2026-08-20). The COSTLY half — moving the
    //    view — still waits for a move bigger than the passband, because recentring on every small
    //    nudge of somebody else's drum would stutter the waterfall for everyone.
    //
    // ★ Never inside our own echo: `lastLocalTuneAt` is stamped by tune()/tuneTo(), and the server
    //   answers each of those with a config carrying the frequency we just asked for.
    // ★ Read before any decision below uses it — see `sharedView`.
    if isVibe, let sh = j["shared"] as? Bool { sharedView = sh }
    // ★ What the server says it is ACTUALLY on, recorded before any guard below can skip it — the tune
    //   fallback needs it to tell "the audio socket delivered" from "nobody heard me". See sendTune().
    // ★ Bounded like centreFreq above: a VFO past 100 GHz, or NaN, is a corrupt field — it would be
    //   adopted as the frequency and trap the first Int conversion that met it.
    if j["vfo"] != nil, Wire.inRange(j["vfo"], 0...1.0e11) == nil {
      MsgFaults.note("uber spec", "config", "vfo \(String(describing: j["vfo"]).prefix(24)) refused")
    }
    if let sv = Wire.inRange(j["vfo"], 1...1.0e11) { lastServerVfo = sv }

    if isVibe, vibeAdopted,
       let sv = Wire.inRange(j["vfo"], 1...1.0e11),
       ProcessInfo.processInfo.systemUptime - lastLocalTuneAt > 1.5 {
      let moved = abs(sv - frequency)
      // ★★ ON AN ICOM THE RADIO IS THE DIAL, and its owner tunes in 10 Hz steps at the knob: every move is news,
      //    and the readout must not lag the radio by up to 100 Hz.
      if moved > (isIcom ? 0.5 : 100) {
        Vitals.crumb("UBER shared dial: another listener moved it to \(Wire.i64(sv))")
        frequency = sv
        clearRds()          // it is a different station now — the old name must not linger
        // The shim sends the mode with the config on a shared dial, so the passband follows too.
        if let m = j["mode"] as? String, !m.isEmpty, m != mode {
          mode = m
          if let d = Self.modeBW[m] { bwLow = d.low; bwHigh = d.high }
        }
        let bw = max(abs(bwHigh - bwLow), 3_000)
        // ★ Never a view request on an Icom: the scope's window is the RADIO's, and the server re-sends config
        //   whenever its edges move. A zoom from here could only re-span somebody else's radio.
        if isIcom {
          viewCenterHz = centerHz
        } else if moved > bw {
          viewCenterHz = sv
          sendViewCoalesced(sv, viewBinBw > 0 ? viewBinBw : binBandwidth)
        }
        saveVibeState()
        // ★ Adopted, so the centre-assert below must not now "correct" the server back to where
        //   we used to be — it compares centerHz against `frequency`, which we have just moved.
      }
    }
    if isVibe, vibeAdopted, !isIcom { adoptRoomPassband(j) }
    // ★ On an Icom the mode is the RADIO's, whether or not the frequency moved with it (the owner can switch
    //   USB → RTTY without touching the knob) — and the passband drawn is its FIL's. Our own change is not undone
    //   by a config that was sent before it landed.
    if isIcom, ProcessInfo.processInfo.systemUptime - lastLocalTuneAt > 1.5,
       let m = (j["mode"] as? String)?.lowercased(), !m.isEmpty, m != mode, Self.modeBW[m] != nil {
      mode = m
      if let d = Self.modeBW[m] { bwLow = d.low; bwHigh = d.high }
      applyIcomState()
    }

    /* ★★★ THE VIEW HELD BACK ON A FIRST VISIT (subscribeSpectrum): the radio has now said what it is. An ordinary
     *  per-listener SDR gets the view Jr would have sent at open, at once; an Icom or a shared dial is adopted as it
     *  stands (IcomRadio.sendHeldViewOnFirstConfig). `return` like the restore branch below: the sendView bumps the
     *  subscribe seq, so this config's scale is not painted and the answer's is. */
    if let held = heldFirstViewBinBw {
      heldFirstViewBinBw = nil
      if IcomRadio.sendHeldViewOnFirstConfig(isIcom: isIcom, shared: sharedView) {
        sendView(frequency, held)
        return
      }
      Vitals.crumb("UBER first visit — \(isIcom ? "an Icom" : "a shared dial"): adopting the server's view")
    }

    // VFO-LOCKED CENTRE. drawVFO puts the needle at the display centre, so the view must stay
    // centred on the tuned frequency. A config whose centre has drifted from it — the wide
    // default a FRESH session starts at (spectrum shows mid-band with the needle stuck centre
    // until a zoom nudges it, the "starts centre not at 648 kHz" bug), or a reset — must be
    // forced back to the VFO. The bin-width tolerance absorbs the server snapping the centre
    // to its bin grid, so a legitimately-acked centre doesn't ping-pong.
    // ★★★ ASK TWICE, THEN BELIEVE THE SERVER. A centre the server CANNOT honour makes this an
    //     infinite loop: we correct, it answers with the same clamped centre, we correct again.
    //     Every sendView bumps `specSubscribeSeq`, so the paint gate below is permanently one
    //     behind and the 20-frame fail-open never arrives either — frames flow, nothing paints,
    //     and the watchdog eventually calls it "lost the server".
    //
    // ★★★ IT IS TRIVIAL TO PROVOKE: tune 693 kHz and zoom out past ~1.4 MHz of span. Centring
    //     693 kHz in a 30 MHz view would put the left edge below 0 Hz, so the server clamps the
    //     centre — correctly — and cannot ever agree with us. Stuart, 2026-08-18: "at low zoom
    //     levels the spectrum effectively disconnects… zoom in it works, zoom back out and when
    //     you hit a certain level it freezes and a few seconds later a disconnection warning
    //     appears." The crumb log had it plainly: sub=969 cfg=968, climbing, one per config.
    //
    // ★★ A CORRECTION THAT IS NOT ACCEPTED IS INFORMATION, NOT A REASON TO REPEAT IT. Two goes
    //    per subscription, then adopt what the server says and PAINT — a view slightly off-centre
    //    is a cosmetic complaint; a frozen waterfall is a broken app.
    if abs(centerHz - frequency) > max(binBandwidth, 1) {
      // ★★★ ON A SHARED VIEW, THE SERVER'S CENTRE IS NOT A DRIFT TO BE CORRECTED — it is where
      //     the other listeners are looking. Correcting it drags their waterfall to our VFO.
      //     Adopt it, exactly as we already adopt their `vfo`.
      if sharedView || isIcom {   // ★ an Icom: the centre is the RADIO's (fixed scope mode is not centred on the VFO)
        viewCenterHz = centerHz          // adopt in silence — this is normal, not a clamp
      } else {
        if centreAsserts < 2 {
          centreAsserts += 1
          sendView(frequency, viewBinBw > 0 ? viewBinBw : binBandwidth)
          return
        }
        Vitals.crumb("UBER centre clamped by server (\(Wire.i64(centerHz)) vs \(Wire.i64(frequency))) — adopting it")
        viewCenterHz = centerHz
      }
    } else {
      centreAsserts = 0                 // it agreed — the next disagreement starts fresh
    }

    // PRESERVE THE ZOOM ACROSS A RECONNECT. A fresh/reconnected server session starts at
    // FULL SPAN, so a config that arrives at a different scale than the zoom we want — with
    // no request of ours just sent — is a session reset, NOT a real change. Re-assert our
    // view instead of adopting the wide default (the "waterfall snaps zoomed-out after a
    // blip" bug — present on the UberSDR site too). Ported from the phone client's onConfig
    // unsolicited-change handling (UberSDRClient.ts).
    //
    // The recent-send guard is essential: the server snaps binBandwidth to a ladder, so the
    // config that ACKs our OWN zoom can differ slightly from what we asked. Adopt that (it's
    // the truth); only re-assert when the mismatch is NOT the echo of a request we just made.
    let recentlyRequested = ProcessInfo.processInfo.systemUptime - lastViewSentAt < 1.5
    if viewBinBw == 0, binBandwidth > 0 {
      viewBinBw = binBandwidth          // first config of the session — adopt
      viewCenterHz = centerHz
      // ★★★ ...UNLESS WE REMEMBER THIS RECEIVER'S ZOOM. Adopting the server's opening span is right
      //     for a receiver you have never opened and wrong for one you have: it lands you on a scale
      //     nobody chose (GitHub #21). Now the bin count is known, so the remembered span converts.
      //  ★★ REQUESTED, NOT ASSERTED. We set our want and send it once; the block below already
      //     handles a server that answers with something else — bounded to two tries, then it
      //     adopts what the server will actually give. A remembered zoom must never be able to
      //     start the freeze loop that machinery exists to prevent.
      // ★★★ NEVER RESTORE A REMEMBERED SPAN ONTO A SHARED VIEW. ViewMemory is right on a
      //     receiver that is yours — you reopen at the scale you left. On a shared dial there is
      //     ONE zoom for everybody, so restoring ours re-scales the waterfall of every listener
      //     already watching, and on an RTL with the zoom-following IF filter it moves the
      //     tuner's real selectivity under them too. Exactly what `vfo` exists to stop us doing
      //     to the frequency (Stuart, 2026-08-27: "they must not effect the current view when
      //     connecting the same as the app and web client").
      //  ★ DROPPED, not deferred: adopt what the server is showing and leave the memory on disk
      //    for the next time this receiver is opened exclusively.
      if sharedView || isIcom { pendingRestoreSpanHz = nil }   // ★ an Icom: never restore a span onto the radio
      if let want = pendingRestoreSpanHz, bins.count > 0 {
        pendingRestoreSpanHz = nil
        let wantBinBw = want / Double(bins.count)
        if wantBinBw > 0, abs(wantBinBw - binBandwidth) > binBandwidth * 1e-3 {
          Vitals.crumb("UBER restoring remembered span \(Wire.i64(want)) Hz")
          viewBinBw = wantBinBw
          sendView(viewCenterHz > 0 ? viewCenterHz : frequency, wantBinBw)
          return
        }
      }
      pendingRestoreSpanHz = nil
    } else if recentlyRequested {
      viewBinBw = binBandwidth          // ack of our own zoom (ladder-snapped) — adopt
      viewCenterHz = centerHz
      // ★ SAVED ON THE ACK, which is both the settled value and a natural throttle: a crown spin
      //   fires many zooms and exactly one of these per server reply. Saving inside zoom() would
      //   write UserDefaults per detent and remember a span the server never granted.
      if bins.count > 0 { ViewMemory.save(kind: viewKind, host: host,
                                          spanHz: binBandwidth * Double(bins.count)) }
    } else if viewBinBw > 0, abs(binBandwidth - viewBinBw) > viewBinBw * 1e-3 {
      // Unsolicited reset to full span after a blip — force our zoom back and hold the paint
      // (sendView bumps the subscribe seq, so the gate won't draw the wide frame).
      // ★ Bounded for the same reason as the centre above: if the server will not give us this
      //   span it never will, and repeating the request is how a waterfall freezes for ever.
      // ★★★ ON A SHARED VIEW AN UNSOLICITED SPAN CHANGE IS ANOTHER PERSON ZOOMING, NOT A BLIP.
      //     This block cannot tell the two apart — and its guess was "session reset", so Jr
      //     forced its own zoom back and FOUGHT a live user mid-session, twice, before giving in.
      //     Worse than imposing on arrival, because it happens while they are using the dial.
      //     Where the view is shared, a change we did not request is simply the news.
      if sharedView || isIcom {   // ★ an Icom: the owner changed the span at the radio — that is the news
        // ★ ADOPTED BUT NOT REMEMBERED. This span is somebody else's choice; writing it to
        //   ViewMemory would have a stranger's zoom decide where THIS receiver opens the next
        //   time you have it to yourself. Only our own acked zoom (the branch above) is saved.
        viewBinBw = binBandwidth
        viewCenterHz = centerHz
      } else if spanAsserts < 2 {
        spanAsserts += 1
        sendView(viewCenterHz > 0 ? viewCenterHz : frequency, viewBinBw)
        return
      } else {
        Vitals.crumb("UBER span not honoured (\(Wire.i64(binBandwidth)) vs \(Wire.i64(viewBinBw))) — adopting it")
        viewBinBw = binBandwidth
        viewCenterHz = centerHz
      }
    } else {
      spanAsserts = 0
    }

    // RE-ASSERT THE RATE. A binBandwidth change means the session may have MIGRATED between
    // the shared default channel and a private one — and `set_rate` works only on a private
    // session (the shared SSRC is hardcoded to every 2nd tick, and ignores us). So a zoom
    // can silently take away the rate we asked for, or hand us one we didn't. The phone
    // client re-sends on exactly this signal for exactly this reason.
    if binBandwidth != lastRateBinBw {
      lastRateBinBw = binBandwidth
      // Open at whatever rung Link Management starts on (middle, not full) — see LinkManager.init.
      if rateDivisor != linkMgr.rung { rateDivisor = linkMgr.rung }   // didSet sends set_rate
      else if rateDivisor > 1 { sendRate() }
    }
  }
  private var lastRateBinBw: Double = 0

  /// When we last asked the server for a view. A config arriving within a short window of
  /// this is the ACK of our own request (possibly ladder-snapped) and must be adopted;
  /// a config arriving OUTSIDE it at the wrong scale is an unsolicited reset to re-assert
  /// against. See onSpectrumJSON.
  private var lastViewSentAt: Double = 0
  /// When THIS watch last moved the dial. The server confirms every tune we send as a config, so
  /// without this the shared-dial follow below would adopt our own echo and fight a held step key.
  private var lastLocalTuneAt: Double = 0
  /// When THIS watch last moved the passband — the same guard, for the room's passband. See adoptRoomPassband.
  private var lastLocalBwAt: Double = 0

  /// ★★★ THE ROOM'S MODE AND PASSBAND, WHETHER OR NOT THE DIAL MOVED (2026-10-17) — the app's and the web
  /// client's rule (src/services/roomPassband.ts), in Swift. Stuart: "on shared VFO, if a user changes the
  /// bandwidth sliders I am hearing them but they aren't synchronising with mine." The shared chain applied
  /// the edges and config never carried them; it does now (`bandwidthLow`/`bandwidthHigh`, only while they
  /// belong to the mode the radio is in), and the mode above was adopted only with a move of the dial.
  /// ★★★ WRITTEN STRAIGHT INTO bwLow/bwHigh/mode — never through setBandwidth()/setMode(), which send. An
  ///     adopted value sent back as a change is the loop the shared-dial contract forbids.
  /// ★ Not inside our own echo (1.5 s, as the dial), and only on a shared dial.
  private func adoptRoomPassband(_ j: [String: Any]) {
    guard sharedView else { return }
    let now = ProcessInfo.processInfo.systemUptime
    guard now - max(lastLocalTuneAt, lastLocalBwAt) > 1.5 else { return }
    guard let m = (j["mode"] as? String)?.lowercased(), !m.isEmpty else { return }
    if m != mode.lowercased(), let d = Self.modeBW[m] {
      Vitals.crumb("UBER shared dial: room mode \(m)")
      mode = m
      clearRds()
      bwLow = d.low; bwHigh = d.high          // the mode's default, until the room says otherwise
      saveVibeState()
    }
    guard m == mode.lowercased(),
          let lo = Wire.inRange(j["bandwidthLow"], -1.0e6...1.0e6),
          let hi = Wire.inRange(j["bandwidthHigh"], -1.0e6...1.0e6), hi > lo,
          abs(lo - bwLow) >= 1 || abs(hi - bwHigh) >= 1 else { return }
    Vitals.crumb("UBER shared dial: room passband \(Int(lo))..\(Int(hi))")
    bwLow = lo; bwHigh = hi
  }
  /// ★ The frequency the SERVER last said it was on — tells "the audio socket delivered my tune" from
  ///   "nobody heard me". See the fallback in sendTune().
  private var lastServerVfo: Double = 0

  // ── Coalesced view sends (rapid gestures) ─────────────────────────────────────
  private var pendingView: (freq: Double, binBw: Double)?
  private var viewFlushWork: DispatchWorkItem?

  /// For RAPID gestures (crown zoom, drum tune). Update the local view IMMEDIATELY — so the
  /// zoom factor compounds detent-to-detent and the needle math stays right — but DEBOUNCE the
  /// network send + the paint gate. A fast spin fired one sendView per detent, each
  /// re-subscribing and re-arming the paint gate, which froze the waterfall mid-spin then
  /// snapped it ("gets stuck, then jumps"). This collapses the flurry into one clean
  /// re-subscribe once the gesture settles.
  private func sendViewCoalesced(_ freq: Double, _ binBw: Double) {
    // ★ The USER asking for something new is a fresh argument — let the client make its case
    //   again rather than inheriting a truce from the last view.
    centreAsserts = 0
    spanAsserts = 0
    viewCenterHz = freq
    viewBinBw = binBw
    pendingView = (freq, binBw)
    viewFlushWork?.cancel()
    let work = DispatchWorkItem { [weak self] in
      guard let self, let p = self.pendingView else { return }
      self.pendingView = nil
      self.sendView(p.freq, p.binBw)
    }
    viewFlushWork = work
    DispatchQueue.main.asyncAfter(deadline: .now() + 0.12, execute: work)
  }

  /// The span a (re)subscribe asks for. ★★ On an Icom it is the radio's OWN current span, which the server treats as
  /// no change — a joiner adopts, it never imposes (a zoom there re-spans the transceiver for everybody). Before
  /// the radio has said, the server's last scale; before that, the old default.
  private var subscribeBinBw: Double {
    if isIcom {
      let n = Double(binCount > 0 ? binCount : 1024)
      if let sp = icom?.span, sp > 0 { return sp / n }
      if binBandwidth > 0 { return binBandwidth }
    }
    return viewBinBw > 0 ? viewBinBw : 100
  }

  /// Ask for the band. ★ On an Icom whose span is not known yet there is nothing honest to ask for — any span would
  /// be ours, not the radio's — so ask only for the config (`reset`, which the server answers on an Icom with
  /// sendConfig and nothing else); the frames are the radio's sweeps either way.
  private func subscribeSpectrum() {
    if isIcom, (icom?.span ?? 0) <= 0, binBandwidth <= 0 {
      specSock.send(json: ["type": "reset"])
      return
    }
    /* ★★★ A VIBESERVER JR HAS NEVER SEEN: no zoom until the first config says what the radio is (an Icom's span is
     *  the transceiver's — see IcomRadio.sendViewAtOpen). Ask for the state (the server answers with config +
     *  hwinfo at once, as it does on join) and hold the view; onSpectrumJSON sends it — or adopts — on that config.
     *  ★ Costs one round trip, on the first connect to a server only: every later connect knows. */
    if !IcomRadio.sendViewAtOpen(isVibe: isVibe, knownIcom: isIcom, seenBefore: radioSeen) {
      if heldFirstViewBinBw == nil { heldFirstViewBinBw = subscribeBinBw }
      specSubscribeSeq &+= 1   // ★ hold the paint until the config comes, exactly as a sent view would
      gatedFrames = 0
      Vitals.crumb("UBER first visit — holding the view until the radio says what it is")
      specSock.send(json: ["type": "state"])
      return
    }
    sendView(frequency, subscribeBinBw)
  }

  private func sendView(_ freq: Double, _ binBwRequested: Double) {
    // ★★★ CLAMP HERE — THE ONE PLACE EVERY VIEW GOES THROUGH. The first cut bounded the span
    //     inside zoom(), which is only ONE of the paths that sends a view: a restored view, a
    //     re-assert after a reconnect and the initial subscribe all arrive here without passing
    //     through it. And it did its arithmetic with `max(binCount, 256)` while the SERVER
    //     multiplies by its real binCount — 1024 — so whenever binCount was not yet known the
    //     span came out FOUR TIMES wider than intended and the clamp achieved nothing. Stuart
    //     tested build 40 and got the identical picture: fully zoomed out, every signal below
    //     0 kHz.
    // ★★ A LIMIT APPLIED ON ONE PATH IS NOT A LIMIT. Put it where the request leaves the client,
    //    use the server's OWN bin count, and no caller can route around it.
    let bins = Double(binCount > 0 ? binCount : 1024)     // the server's count, not a guess
    let widestUsefulSpan = 2_000_000.0                    // ~11 kHz/px on this screen — see zoom()
    let lowestHz = 10_000.0
    let centrable = max(2 * (freq - lowestHz), 100_000)   // a VFO-centred view cannot cross 0 Hz
    let maxBinBw = min(widestUsefulSpan, centrable) / bins
    // ★ Not on an Icom: its zoom IS the span ladder (5 kHz … 1 MHz), the server picks the nearest rung, and the
    //   VFO-centring bound would refuse the 1 MHz rung below ~510 kHz for no reason the radio has.
    let binBw = isIcom ? binBwRequested : min(binBwRequested, maxBinBw)
    if binBw < binBwRequested {
      Vitals.crumb("UBER span clamped: asked \(Wire.i64(binBwRequested * bins)) Hz, sending \(Wire.i64(binBw * bins)) Hz (VFO \(Wire.i64(freq)))")
    }
    viewCenterHz = freq
    viewBinBw = binBw
    lastViewSentAt = ProcessInfo.processInfo.systemUptime
    // New subscription state — hold the paint until the server confirms the scale (see the
    // gate in onSpectrumBinary). Reset the fail-open counter for this fresh wait.
    specSubscribeSeq &+= 1
    gatedFrames = 0
    // ★ The scale is about to change under us — drop the derived range with it rather than
    //   average the new span against the old one's history.
    specDecodeQueue.async { self.proc.reset() }
    let msg: [String: Any] = ["type": "zoom",
                              "frequency": Wire.i64(freq),
                              "binBandwidth": binBw]
    specSock.send(json: msg)
  }

  // ── Audio ─────────────────────────────────────────────────────────────────

  private func openAudio() {
    guard !goingIdle else { return }   // never reopen a torn-down client (server switch)

    let url: URL?
    if isVibe {
      // VibeServer: /ws/audio. Ask for Opus — Jr decodes it (OpusDecoder), and it is ~4x lighter
      // than PCM, which is what makes VibeServer usable over Bluetooth. An OLD (pre-Opus) VibeServer
      // simply ignores the codec param and sends ADPCM, which decodeVibeAudio still handles.
      // ★ user_session_id MUST match the spectrum socket's. VibeServer's single-occupant guard keys
      // on it: our spectrum socket carries `uuid`, so the audio socket MUST carry the SAME uuid or
      // the server sees two different clients and REFUSES the second as "busy" — which killed the
      // spectrum entirely (audio claimed the slot anonymously, spectrum was turned away). 2026-07-23.
      var extra = authSuffix.isEmpty ? "" : "&" + authSuffix.dropFirst()
      if !adminSuffix.isEmpty { extra += adminWire }
      // ★★ ALWAYS THE STEREO STREAM, even on the speaker. Jr used to ask `channels=1` on a mono
      //    route so all of a 64 kb/s budget went into one channel — and reopened the socket on
      //    every AirPods-in/out. Since 5.6.1 the server keeps ONE stream shape for the life of a
      //    socket (stereo Opus at 96 kb/s, mono content duplicated) so no client ever rebuilds its
      //    decoder mid-session — the cause of the Safari drops at a mode/DAB change. WatchAudio.play
      //    folds stereo to mono for the speaker itself (Stuart: "we play stereo FM on Jr's speaker
      //    downmixed to mono"). Cost on Bluetooth: 12 KB/s of the ~19 the link carries.
      url = URL(string: "\(scheme)://\(host)\(radioPath)/ws/audio?user_session_id=\(uuid)&proto=\(JrVersion.proto)&codec=opus\(extra)")
      audioSock.onData = { [weak self] d in
        guard let self else { return }
        self.decodeVibeAudio(d)
        let n = d.count
        let playable = d.count >= 6 && d[1] != 4        // DAB+ AAC: Jr does not decode it
        Task { @MainActor in self.audioCount += 1; self.audioBytes += n; if playable { self.audioRxTotal += 1 } }
      }
    } else {
      // UberSDR: `/ws`, tune rides the query string. Taken verbatim from VibePowerModule.audioWsURL.
      // ★★ HONOUR THE SCHEME. Hardcoded "wss://" — the THIRD place in this client that
      //    assumed a public UberSDR: a LOCAL instance on plain ws got a TLS handshake
      //    against a non-TLS port, so it connected partway and then had no audio socket.
      //    Symptom on a Series 6, 2026-07-29: "local UberSDR partially connected, no
      //    spectrum". (The other two were postConnection's https and SpikeLink never
      //    deriving `secure` at all.)
      url = URL(string:
        "\(scheme)://\(host)\(radioPath)/ws?user_session_id=\(uuid)" +
        "&frequency=\(Int(frequency))&mode=\(mode)&format=opus&version=2")
      audioSock.onData = { [weak self] d in
        guard let self else { return }
        // radiod carries the CHANNEL SNR (basebandPower − noiseDensity, both dBFS) in the 21-byte
        // packet header — zoom-INDEPENDENT, the true meter number (same source the phone uses). Feed
        // signalDb from this. −30 corrects radiod's known audio-stream floor offset (its SNR over-reads).
        if d.count > 21 {
          let bb = Float(bitPattern: d.withUnsafeBytes { $0.loadUnaligned(fromByteOffset: 13, as: UInt32.self) })
          let nd = Float(bitPattern: d.withUnsafeBytes { $0.loadUnaligned(fromByteOffset: 17, as: UInt32.self) })
          if bb > -900, nd > -900 { self.chanSnr = Double(bb - nd) - 30 }
          // Baseband power on its own is the dBFS reading — what the "dBFS" and "S-unit" meter
          // units want. Keep it raw; the −30 above is an SNR correction and must NOT apply here.
          if bb > -900 { self.chanDbfs = Double(bb) }
        }
        // Decode + play OFF the main actor: ~50 packets/sec, and it must never fight the
        // waterfall for the main thread.
        if let out = self.opus.decode(d) {
          self.audio.play(pcm: out.pcm, rate: out.rate, channels: out.channels)
          let n = d.count
          Task { @MainActor in self.audioCount += 1; self.audioBytes += n; self.audioRxTotal += 1 }
        } else if d.count > 21 {
          // ★ Self-heal: a packet that ARRIVED and would not decode still arrived — a decoder that
          //   has wedged is exactly what the monitor exists to notice.
          Task { @MainActor in self.audioRxTotal += 1 }
        }
      }
    }
    guard let url else { return }
    audioSock.onState = { [weak self] s in
      Vitals.crumb("UBER audio state: \(s)")
      Task { @MainActor in
        guard let self else { return }
        self.audioWsState = s
        if s.contains("certificate not trusted") { self.status = "certificate not trusted"; return }   // ★ #52
        // A rate-limited socket is not a broken socket — it is an EARLY socket. Back off and
        // come back, rather than sitting there dead until the app is relaunched.
        if s.contains("failed") || s.contains("recv:") { self.retryAudio() }
      }
    }
    audioSock.open(url: url, headers: [("User-Agent", jrUserAgent)])
  }

  // ── VibeServer: auth + sockets + ADPCM ───────────────────────────────────────

  /// GET /vibeserver/auth → nonce → HMAC-SHA256(pin, nonce) → `authSuffix`. Reusable 1-hour credential.
  /// Returns false (with `status` carrying the human reason) on offline / wrong-PIN / locked-out.
  private func resolveVibeAuth() async -> Bool {
    // ★ AN EMPTY HOST IS NOT A NETWORK PROBLEM, so it must not be reported as one. "http:///path"
    //   passes `URL(string:)` happily, and the resulting timeout blamed the server, the Wi-Fi and
    //   the watch for a fault entirely inside the app. Say what is actually wrong.
    guard !host.isEmpty else {
      Vitals.crumb("VIBE auth ABORT empty host")
      status = "bad server URL"
      vibeDiag = "no host in this favourite"
      return false
    }
    let httpScheme = secure ? "https" : "http"
    guard let url = URL(string: "\(httpScheme)://\(host)\(radioPath)/vibeserver/auth") else { status = "bad server URL"; return false }
    // ★ WHAT DID WE ACTUALLY ASK FOR, AND WHAT CAME BACK. A Series 6 on watchOS 26 reaches
    //   every internet backend but never reaches a LAN VibeServer — and the server sees ZERO
    //   packets, on Wi-Fi and on the phone relay, same subnet, with the Mac able to ping the
    //   watch. Server, network, subnet, mDNS, transport and Local Network permission are all
    //   eliminated from outside, so the remaining candidates are invisible without this: the
    //   URL not being what we think (a .local name cannot resolve on the watch), or URLSession
    //   declining to send. One attempt with these crumbs settles it.
    Vitals.crumb("VIBE auth GET \(Vitals.redact(url))")
    do {
      // ★ #52: the first request of a VibeServer connection — a server with its own certificate is asked
      //   about here, and on "Trust" this request goes again.
      let (data, _) = try await TlsTrustCenter.data(for: URLRequest(url: url), session: httpSession, ask: true)
      Vitals.crumb("VIBE auth OK \(data.count)B")
      vibeDiag = ""          // we reached it — drop any stale reason
      guard let j = try? JSONSerialization.jsonObject(with: data) as? [String: Any] else {
        status = "not a VibeServer?"; return false
      }
      if !((j["required"] as? Bool) ?? false) { authSuffix = ""; return true }   // no PIN
      guard let nonce = j["nonce"] as? String, !nonce.isEmpty else {
        let locked = (j["lockedFor"] as? NSNumber)?.intValue ?? 0
        // ★ Do NOT re-prompt while locked out: more attempts extend the lockout,
        // so asking for a PIN we cannot try yet actively harms the user.
        if locked > 0 {
          status = "locked \(locked)s — too many PIN tries"
        } else {
          needsPin = true
          status = "PIN needed"
        }
        return false
      }
      // ★ No PIN and one is required ⇒ ASK, do not sign with an empty key. Signing
      // anyway produces a token the server must refuse, which the retry loop then
      // reads as a flaky connection and hides behind "reconnecting".
      if vibePin.isEmpty {
        needsPin = true
        status = "PIN required"
        return false
      }
      // HMAC key = the PIN bytes, message = the nonce's ASCII-hex STRING (not decoded), lowercase hex out.
      // ★★ THE SUM LIVES IN FrontDoor NOW, because the per-radio PIN check is a second reader of
      //    the same wire format and a copy of it here would be free to drift. Behaviour unchanged.
      authSuffix = FrontDoor.authSuffix(pin: vibePin, nonce: nonce)
      needsPin = false
      return true
    } catch {
      // ★ The REASON, not just the verdict. "can't reach server" is what the user sees;
      //   the crumb is what tells us whether it was a timeout, a refusal, a DNS failure or
      //   no route at all — four different bugs that look identical on the wrist.
      let ns = error as NSError
      Vitals.crumb("VIBE auth FAIL \(ns.domain) \(ns.code): \(ns.localizedDescription)")
      // ★ SHOW THE CODE ON THE WRIST. The crumb lands in jr-vitals.log, which we have no way
      //   to get off a watch Xcode cannot see — so the number goes in the status line, where
      //   it can simply be read. It is the whole diagnosis in one integer:
      //     -1003 cannot find host      → the URL is a name that will not resolve
      //     -1004 could not connect     → refused, or no route to that host
      //     -1001 timed out             → reached the network, got no answer
      //     -1009 offline               → no usable interface at all
      //   Four different bugs that are indistinguishable behind "can't reach server".
      // ★ RELEASE: the raw URLSession code is a DIAGNOSTIC and does not belong in front of a
      //   user — "can't reach server (-1004)" reads as an internal error escaping. The code is
      //   still recorded in the crumb log above, where it is just as useful to us and invisible
      //   to them. Put it back in the status line only for an internal TestFlight build.
      status = error is TlsNotTrusted ? "certificate not trusted" : "can't reach server"
      // ★ vibeDiag stays for the reasons a PERSON can act on ("no host in this favourite"); a
      //   bare errno and a hostname is not one of them.
      vibeDiag = ""
      return false
    }
  }

  /// LAN, single-user, no 2/sec rate limit — open both sockets straight away (no UberSDR audio-ready dance).
  private func openVibeSockets() {
    specOpened = true          // suppress the UberSDR "audio never readied" fallback path
    // ★ A route flip (AirPods in/out) no longer reopens the audio socket: the stream is stereo
    //   whatever the route, and WatchAudio.play folds it for a mono output. One less reconnect.
    audio.onRouteChange = nil
    openAudio()
    openSpectrum()
    // ★★ THE TAKEOVER IS SPENT. Both URLs have been built by now, so both carried the intent if
    //    there was one; every reconnect from here rebuilds them with 0 and displaces nobody.
    //    Cleared here rather than on a timer so it lasts exactly as long as the act that set it.
    takeoverIntent = false
    audio.start { [weak self] ok, info in
      Task { @MainActor in self?.audioLive = ok; self?.audioRoute = ok ? info : "FAILED: \(info)" }
    }
    // If we restored a saved tune, ASSERT it so the server matches our remembered freq+mode. (Without a
    // saved tune we adopt the server's current state on the first config instead — see onSpectrumJSON.)
    if vibeRestored {
      Task { @MainActor in
        try? await Task.sleep(nanoseconds: 500_000_000)   // let the audio socket come up first
        guard !self.goingIdle else { return }
        guard !self.isIcom else { return }   // ★ hwinfo said Icom meanwhile — the radio is the dial, and has no squelch of ours
        self.sendTune()
        // ★ And the remembered squelch, on the same beat — the gate is per session server-side.
        if self.savedSquelchOn {
          self.specSock.send(json: ["type": "squelch", "db": self.savedSquelchDb, "on": true])
          self.squelchRestoreSeq += 1
        }
      }
    }
    status = "live"
  }

  /// Decode one /ws/audio binary frame: [0]=ch [1]=format(0 raw/1 ADPCM mono/2 ADPCM mid-side)
  /// [2..5]=rate LE. Raw → int16 from offset 6. ADPCM → [6..7]=count/ch, one self-seeded block per channel
  /// from offset 8. Format is read PER FRAME (stereo silently drops to mono when the pilot is unlocked).
  private func decodeVibeAudio(_ raw: Data) {
    /* ★★★ A HEADER IS A CLAIM, AND IT IS CHECKED BEFORE IT IS BELIEVED. The rate used to go
     *  `Int(UInt32)` — which on arm64_32 (Int is 32 bits below watchOS 27) TRAPS for anything at or
     *  above 2^31, so one corrupt frame took the watch app down mid-listen. The channel byte went
     *  straight to the Opus decoder and the player. Now a frame whose header is nonsense is
     *  refused, counted and logged (MsgFaults), and the next frame is judged on its own.
     * ★ Re-based to a zero-indexed copy only if it is a slice: the byte subscripts below assume
     *   index 0 is the first byte, which a slice of a larger Data does not promise. */
    let d = raw.startIndex == 0 ? raw : Data(raw)
    guard d.count >= 6 else {
      if !d.isEmpty { MsgFaults.note("vibe audio", "short", "\(d.count) B frame, header is 6") }
      return
    }
    let format = d[1]
    let rate32 = d.withUnsafeBytes { $0.loadUnaligned(fromByteOffset: 2, as: UInt32.self) }
    guard rate32 >= 4_000, rate32 <= 384_000 else {
      MsgFaults.note("vibe audio", "rate", "format \(format) claims \(rate32) Hz — refused")
      return
    }
    let rate = Int(rate32)                             // safe now: ≤ 384000 fits any Int
    let ch = max(1, Int(d[0]))
    if (format == 0 || format == 3) && ch > 2 {
      MsgFaults.note("vibe audio", "channels", "format \(format) claims \(ch) channels — refused")
      return
    }

    if format == 3 {                                   // Opus (VibeServer compressed audio)
      let packet = d.subdata(in: 6..<d.count)
      if let pcm = opus.decodeRaw(packet, rate: Int32(rate), ch: Int32(ch)) {
        audio.play(pcm: pcm, rate: Int32(rate), channels: Int32(ch))
      } else if !packet.isEmpty {
        // ★ Said, not swallowed: a packet Opus will not decode is a dropped 20 ms of audio, and a
        //   run of them is a decoder the self-heal should be looking at.
        MsgFaults.note("vibe audio", "opus", "\(packet.count) B packet at \(rate) Hz/\(ch) ch would not decode")
      }
      return
    }
    if format == 0 {
      let pcm = d.subdata(in: 6..<d.count).withUnsafeBytes { Array($0.bindMemory(to: Int16.self)) }
      audio.play(pcm: pcm, rate: Int32(rate), channels: Int32(ch))
      return
    }

    /* ★★★ FORMAT 4 IS DAB+ AAC AND JR DOES NOT TOUCH IT. Stuart, 2026-09-08: "dab+ audio should
     *  always be handled on the server the client shouldnt do anything other then play the Opus
     *  audio." The server decodes DAB+ with the platform's own decoder and fans out PCM or Opus
     *  like everything else, so a frame of AAC here means that server has no working decoder —
     *  which the DAB screen now SAYS, rather than leaving a silent radio to be guessed at.
     *  ★ Returning here is not merely tidiness: below, offset 6 would be read as an ADPCM sample
     *    count out of the middle of an ADTS header. It happens to fall through today; it would not
     *    survive the next edit to this function. */
    if format == 4 { return }
    guard format == 1 || format == 2 else {
      MsgFaults.note("vibe audio", "format", "unknown audio format \(format)")
      return
    }

    guard d.count >= 8 else { MsgFaults.note("vibe audio", "short", "ADPCM frame \(d.count) B"); return }
    let count = Int(d.withUnsafeBytes { $0.loadUnaligned(fromByteOffset: 6, as: UInt16.self) })
    guard count > 0 else { return }
    let blockBytes = 4 + (count + 1) / 2                    // [pred i16][index u8][pad] + ceil(count/2) nibbles

    if format == 1 {
      guard d.count >= 8 + blockBytes else {
        MsgFaults.note("vibe audio", "truncated", "ADPCM mono claims \(count) samples, \(d.count) B arrived")
        return
      }
      let mono = decodeAdpcmBlock(d.subdata(in: 8..<(8 + blockBytes)), count: count, dec: adpcmL)
      audio.play(pcm: mono, rate: Int32(rate), channels: 1)
    } else if format == 2 {
      guard d.count >= 8 + 2 * blockBytes else {
        MsgFaults.note("vibe audio", "truncated", "ADPCM stereo claims \(count) samples, \(d.count) B arrived")
        return
      }
      let mid  = decodeAdpcmBlock(d.subdata(in: 8..<(8 + blockBytes)), count: count, dec: adpcmL)
      let side = decodeAdpcmBlock(d.subdata(in: (8 + blockBytes)..<(8 + 2 * blockBytes)), count: count, dec: adpcmR)
      let n = min(mid.count, side.count)
      var inter = [Int16](repeating: 0, count: n * 2)
      for i in 0..<n {                                       // L = M+S, R = M-S
        inter[i * 2]     = Int16(clamping: Int(mid[i]) + Int(side[i]))
        inter[i * 2 + 1] = Int16(clamping: Int(mid[i]) - Int(side[i]))
      }
      audio.play(pcm: inter, rate: Int32(rate), channels: 2)
    }
  }

  /// One self-seeded IMA-ADPCM block → PCM. Seed: [pred i16 LE][index u8][pad]; nibbles low-then-high.
  private func decodeAdpcmBlock(_ block: Data, count: Int, dec: ImaAdpcmDecoder) -> [Int16] {
    guard block.count >= 4 else { return [] }
    let pred = Int(block.withUnsafeBytes { $0.loadUnaligned(fromByteOffset: 0, as: Int16.self) })
    dec.setState(index: Int(block[2]), predictor: pred)
    var out = [Int16](); out.reserveCapacity(count)
    var off = 4
    var i = 0
    while i < count, off < block.count {
      let byte = Int(block[off]); off += 1
      out.append(Int16(clamping: dec.decodeNibble(byte & 0x0f)))          // even sample = low nibble
      if i + 1 < count { out.append(Int16(clamping: dec.decodeNibble((byte >> 4) & 0x0f))) }  // odd = high
      i += 2
    }
    return out
  }

  /// What the audio socket is doing, in its own words.
  @Published var audioWsState = ""

  private var specRetries = 0
  private func retrySpectrum() {
    // NEVER STOP TRYING. It gave up after four attempts, which on a wrist — where the app is
    // suspended, the radio sleeps and the path changes under you — means "dead until you
    // relaunch". A receiver that quits on you is not a receiver.
    specRetries += 1
    let wait = UInt64(min(specRetries, 5)) * 2_000_000_000   // 2s → 10s, then hold
    Task { @MainActor in
      try? await Task.sleep(nanoseconds: wait)
      guard !self.goingIdle, self.framesPerSec == 0 else { return }   // torn down, or recovered on its own
      self.specWsState = "spec retry \(self.specRetries)…"
      self.openSpectrum()
    }
  }

  /// Main actor, once a second (the rate timer). See the note on `heal`.
  private func healTick() {
    let snap = audio.healthSnapshot
    // ★ An Icom transmitting or off CI-V: the server MUTED the audio on purpose — silence is not a fault to repair.
    let expected = status == "live" && everHadAudio && snap.live && !snap.paused && !goingIdle && !icomQuiet
    let d = heal.tick(now: ProcessInfo.processInfo.systemUptime, rx: audioRxTotal,
                      played: snap.played, expected: expected)
    guard d.action != .none else { return }
    let what = d.action == .reopenSocket ? "reopening the audio socket" : "new decoder + engine + player"
    Vitals.crumb("AUDIO SELF-HEAL #\(heal.repairs) \(d.state.rawValue): \(d.reason) — \(what) "
               + "(attempt \(d.attempt)) · rx=\(audioRxTotal) played=\(snap.played) · \(audio.stateLine)")
    switch d.action {
    case .rebuildPipeline:
      opus.requestReset()
      audio.rebuildEngine("self-heal")
    case .reopenSocket:
      audioWsState = "audio not playing — reopening"
      openAudio()                    // open() cancels the old socket first (AudioSocket.open)
    case .none:
      break
    }
  }

  private var audioRetries = 0
  private func retryAudio() {
    audioRetries += 1
    let wait = UInt64(min(audioRetries, 5)) * 2_000_000_000
    Task { @MainActor in
      try? await Task.sleep(nanoseconds: wait)
      guard !self.goingIdle, self.audioPerSec == 0 else { return }   // torn down, or recovered on its own
      self.audioWsState = "audio retry \(self.audioRetries)…"
      self.openAudio()
    }
  }

  private func sendTune() {
    // ★ Int64: on arm64_32 `Int` is 32-bit and traps past 2.147e9, which a tune in Hz
    //   reaches on an SDRplay RSP (2 GHz) — uncomfortably close, and a trap is a crash.
    let msg: [String: Any] = ["type": "tune", "frequency": Int64(frequency), "mode": mode]
    /* ★★ AN ICOM: THE SPECTRUM SOCKET — the one that carries admin_unlock and icom_control, so every control that
     *    asks the owner lock travels on the socket the sign-in was made on (the server's adminNow can judge per
     *    socket when several listeners are allowed; against the fake IC-7300 both sockets of one session passed,
     *    2026-10-22, but one route cannot disagree with itself). The reason for the audio route below does not
     *    apply: on an Icom every server-side tune is ignored — the radio is the state. */
    if isIcom { specSock.send(json: msg); return }
    /* ★★★ THE AUDIO SOCKET, AND ONLY IT — see the long note in the phone’s SdrWsClient._routeTune.
     *  Routing a tune past the side that holds the session’s frequency makes a reconnect re-tune backwards. */
    audioSock.send(json: msg)
    // NOTE: we deliberately do NOT flush the audio/spectrum on tune. The buffer draining at the
    // old frequency is the "swishing through the stations" sweep as you cross signals — Stuart
    // likes it, and it keeps audio+waterfall in sync. The residual tune lag is the server
    // round-trip + this cushion, and the cushion is wanted, so we leave it. (flush() exists on
    // WatchAudio if we ever want an instant-jump mode.)
  }

  // ── Crown-tune DEBOUNCE (100ms) — MATCH THE MAIN APP / COMPANION ──────────────
  //
  // The main app debounces tuning to 100ms (UberSDR's supported rate; m9psy/MadPsy's
  // advice) — it feels "heavier" but tunes rock-solid. The spike sent a tune per detent,
  // which felt slicker but meant the two modes felt DIFFERENT. Stuart's call: keep the
  // heavier feel for reliability AND make direct (spike) and remote (companion) feel the
  // SAME. So the spike throttles the SERVER send to the latest frequency ≤1/100ms too —
  // `frequency` still updates instantly (the readout/needle stay snappy), only the network
  // tune is rate-limited, trailing-edge so the final freq always lands.
  private var lastTuneSentAt: Double = 0
  private var tuneFlushWork: DispatchWorkItem?
  private func sendTuneThrottled() {
    let now = ProcessInfo.processInfo.systemUptime
    let wait = lastTuneSentAt + 0.1 - now
    if wait <= 0 {
      lastTuneSentAt = now
      tuneFlushWork?.cancel(); tuneFlushWork = nil
      sendTune()
    } else if tuneFlushWork == nil {
      let work = DispatchWorkItem { [weak self] in
        guard let self else { return }
        self.tuneFlushWork = nil
        self.lastTuneSentAt = ProcessInfo.processInfo.systemUptime
        self.sendTune()   // sends self.frequency — the latest, already updated by tune()
      }
      tuneFlushWork = work
      DispatchQueue.main.asyncAfter(deadline: .now() + wait, execute: work)
    }
  }

  // ── Controls ──────────────────────────────────────────────────────────────

  /// Tuning range. UberSDR is HF-only (≤30 MHz); a VibeServer serves an RTL-SDR dongle that reaches VHF/UHF
  /// (up to ~1.8 GHz), so the 30 MHz clamp would have locked the whole VHF/UHF band away.
  /// ★ On an Icom, the RADIO's receive range (hwinfo `ranges`) — the server would refuse a tune outside it anyway.
  private var freqMin: Double { if let ic = icom, ic.rangeHi > ic.rangeLo { return max(ic.rangeLo, 1) }; return 10_000 }
  private var freqMax: Double {
    if let ic = icom, ic.rangeHi > ic.rangeLo { return ic.rangeHi }
    return isVibe ? 1_800_000_000 : 30_000_000
  }
  var tuneMinHz: Double { freqMin }
  var tuneMaxHz: Double { freqMax }
  func setAutoContrast(_ v: Double) { proc.autoContrast = v }
  func setManualRange(_ on: Bool, floor: Double, ceil: Double) {
    proc.manualRange = on; proc.manualFloorDb = floor; proc.manualCeilDb = ceil
  }
  /// SNR audio gate → radiod, same wire as the phone: +30 corrects radiod's audio-stream floor offset.
  /// ★★★ TWO BACKENDS, TWO DIFFERENT MESSAGES — and Jr only ever sent UberSDR's.
  ///
  /// `set_audio_gate` with `min_snr` is an **UberSDR** message. The VibeServer shim does not
  /// implement it at all: its squelch is `{"type":"squelch","db":…}` on the SPECTRUM control
  /// channel, keyed off the tuned-channel power — with `on` saying on/off since 2026-10-14 (before,
  /// **db <= -100 meant off**, which made a real threshold below -100 an OFF; see savedSquelchOn) (see
  /// local_sdr_shim.cpp, and `setSquelchDb` in the phone's UberSDRClient, which has always sent
  /// the right one). So on a VibeServer the wrist's squelch did precisely nothing — the needle
  /// moved, the bar said "Muting", and the audio carried on. Reported from the field by ff-mish
  /// (GitHub #21, 2026-08-21: *"the squelch looks like not muting on jr version"*).
  ///
  /// ★★ A message a server does not implement is DISCARDED IN SILENCE, which is why this survived:
  ///    nothing failed, nothing logged, and every part of the UI that could be checked locally
  ///    looked correct.
  /// ★ The value arrives already in this backend's own unit — dBFS for a VibeServer, SNR dB for
  ///   UberSDR — because SpikeLink.sqlScale converts the needle per backend.
  func setSquelch(_ value: Double) {
    if isVibe {
      savedSquelchOn = value > -999 && value.isFinite
      savedSquelchDb = savedSquelchOn ? value : -100.0   // -100 = OFF to an older server too
      saveVibeState()
      specSock.send(json: ["type": "squelch", "db": savedSquelchDb, "on": savedSquelchOn])
    } else {
      audioSock.send(json: ["type": "set_audio_gate",
                            "min_snr": value <= -999 ? -999 : Int((value + 30).rounded())])
    }
  }

  /// Crown tuning. The audio socket carries the tune; the spectrum view follows it.
  func tune(delta: Int, step: Double) {
    guard delta != 0 else { return }
    // ★ The shared dial is disarmed by default — see `canTune`. Silently ignoring a crown turn is
    //   correct here: the UI shows the disarmed state, so this is not a surprise, and beeping at
    //   somebody whose sleeve moved would be worse than doing nothing.
    guard !icomRefused() else { return }   // ★ the owner lock: refused here, one notice per 4 s — before the arm
    guard canTune else { return }
    let base = delta > 0 ? (frequency / step).rounded(.down) : (frequency / step).rounded(.up)
    let f = max(freqMin, min(freqMax, (base + Double(delta)) * step))
    guard f != frequency else { return }
    frequency = f
    lastLocalTuneAt = ProcessInfo.processInfo.systemUptime
    clearRds()            // moved off the old station — don't show its name on the new frequency
    saveVibeState()
    sendTuneThrottled()   // 100ms debounce — match the companion/main app (see sendTuneThrottled)
    // ★ Not on an Icom: its scope follows the VFO by itself (centre mode) and a zoom could only re-span it.
    if !isIcom { sendViewCoalesced(f, viewBinBw > 0 ? viewBinBw : binBandwidth) }
  }

  /// App playback gain (0…1), forwarded to the audio engine's master mixer — the only volume a
  /// watch app can actually set (no system-volume API on watchOS).
  func setVolume(_ v: Double) { audio.setVolume(Float(v)) }

  /// Set the passband edges (Hz offsets from the carrier) and push them to the server. Sent as
  /// a `tune` message carrying bandwidthLow/High on the AUDIO socket — the exact message the
  /// phone's native path emits (VibePowerModule.swift `sendWsJson(["type":"tune", ...])`).
  func setBandwidth(_ low: Double, _ high: Double) {
    guard !(sharedDial && dialTuneLocked) else { return }   // ★★ ask before tuning — the passband is everybody's
    // ★★ An Icom has FIL1/2/3, not a passband: the menu draws the FIL picker instead (setIcomFil). Nothing that
    //    reaches here can be honoured as drawn, so nothing is sent.
    guard !isIcom else { return }
    bwLow = low
    bwHigh = high
    lastLocalBwAt = ProcessInfo.processInfo.systemUptime   // ★ so its echo is not the room's — see adoptRoomPassband
    audioSock.send(json: ["type": "tune",
                          "bandwidthLow":  Int(low.rounded()),
                          "bandwidthHigh": Int(high.rounded())])
  }

  func setMode(_ m: String) {
    guard m != mode else { return }
    guard !(sharedDial && dialTuneLocked) else { return }   // ★★ ask before tuning — the demodulator is everybody's
    /* ★★ AN ICOM: the mode is the RADIO's. A client mode (a bookmark's "usb") goes as a `mode` message — the server
     *    maps it and refuses one the radio has not got — and the mirror is NOT moved: the radio's answer moves it. */
    if isIcom {
      guard !icomRefused() else { return }
      specSock.send(json: ["type": "mode", "mode": m])
      return
    }
    mode = m
    lastLocalTuneAt = ProcessInfo.processInfo.systemUptime   // ★ configs already sent with the OLD mode must not undo it
    clearRds()            // RDS is WFM-only; leaving/among modes must not leave a station name up
    // A mode change resets the passband to that mode's server default (the fresh socket below
    // applies the same default server-side; we just mirror it for the VFO lines / UI).
    if let d = Self.modeBW[m] { bwLow = d.low; bwHigh = d.high }
    saveVibeState()
    if isVibe {
      // VibeServer: /ws/audio carries NO query, so the mode rides a tune JSON — reopening the socket
      // (the UberSDR trick) wouldn't change the server's demod. The shim rebuilds its ADPCM stream itself.
      sendTune()
      return
    }
    // REOPEN THE AUDIO SOCKET — do NOT just send a `tune`. The server builds its Opus
    // encoder ONCE, when the socket opens, at the sample rate that suits the mode (SSB is
    // narrower than AM/FM). A mid-session tune changes the DEMOD but not the encoder, so the
    // stream keeps carrying the OLD rate in its header while the audio behind it is the new
    // rate: the decoder plays it back too fast — chipmunks. A fresh socket = a fresh encoder
    // at the right rate, and the OpusDecoder re-inits itself from the new header. (The audio
    // URL bakes mode+frequency into the query string, so no separate tune message is needed.)
    audioSock.cancel()
    openAudio()
  }

  /// Absolute tune, for the numpad — jump straight from 648 kHz AM to the 40m band
  /// without spinning the crown across 6 MHz.
  func tuneTo(_ hz: Double) {
    guard !icomRefused() else { return }   // ★ first: under the owner lock, arming the shared dial changes nothing
    guard canTune else { return }
    let f = max(freqMin, min(freqMax, hz))
    guard f != frequency else { return }
    frequency = f
    lastLocalTuneAt = ProcessInfo.processInfo.systemUptime
    clearRds()            // jumped bands — drop the old station's name immediately
    saveVibeState()
    sendTune()
    if !isIcom { sendViewCoalesced(f, viewBinBw > 0 ? viewBinBw : binBandwidth) }
  }

  /// FRAME RATE, in our back pocket.
  ///
  /// UberSDR polls radiod every 100ms — 10 Hz — and `set_rate` divides that server-side, so
  /// halving the frame rate costs us NOTHING to try: no re-render, no re-decode, no rebuild.
  /// The server simply sends half as many frames, and every per-frame cost we are here to
  /// measure (the receive, the unwrap, the DSP, the decimate, the paint) halves with it.
  ///
  /// If 10fps proves too expensive on the wrist, 5fps is the answer — and the waterfall
  /// already interpolates to a 20fps render clock, so the SCROLL stays smooth either way.
  /// What you lose is time resolution, not fluidity. Being able to A/B it on the wrist is
  /// the whole reason it is a toggle and not a constant.
  @Published var rateDivisor = 1 {
    didSet { sendRate() }
  }

  // ── LINK MANAGEMENT (UberSDR only) ───────────────────────────────────────────
  //
  // Ask the server for FEWER waterfall frames when the link can't carry them, and step back up
  // when it recovers. Measured against a real server: divisor 1/2/3 = 10/5/3.3 fps and
  // 12.4/6.1/4.2 KB/s — the byte rate scales linearly, so a rung is a true ~⅓ cut each time.
  //
  // Why this is safe to do behind the user's back: the waterfall already interpolates onto a
  // 20fps render clock, so a lower frame rate costs TIME RESOLUTION, not scroll smoothness. A
  // stuttering link, by contrast, is visible and ugly. Trading the former for the latter is the
  // whole point — but it IS a trade, hence the toggle.
  //
  // ASYMMETRIC ON PURPOSE. Degrade after 3s of starvation, recover only after 20s of health. A
  // wrong step down costs a little time resolution nobody sees; a wrong step up costs a visible
  // stutter. Ladder stops at 3: below ~3fps the interpolator is inventing most of what you see.
  /// Read live from defaults each tick rather than held as state, so the toggle can live anywhere in
  /// the menu tree (as `@AppStorage("vibeAutoLink")`) without plumbing UberClient into the root menu.
  /// Adaptive waterfall rate. UberSDR ladder: divisor 1/2/3 = 10/5/3.3 fps (measured).
  /// Low Data may pin rung 2 (5 fps) but never rung 3 — 3.3 fps is jerky and reserved for a
  /// genuinely poor link. VibeServer has richer levers and is driven separately.
  // ★ Low Data pins rung 1 = 10 fps now (was rung 2 = 5): one rate on every backend, 2026-09-18.
  lazy var linkMgr = LinkManager(ladder: [10, 5, 10.0 / 3.0], lowDataRung: 1) { [weak self] rung, fps in
    self?.rateDivisor = rung                     // didSet sends set_rate
    self?.waterfall.setExpectedRowRate(fps)      // don't make the interpolator rediscover it
  }
  /// How far the controller has had to back off (1 = not throttled). Mirrors to SpikeLink for
  /// the link glyph — see LinkManager.adaptiveRung for why this is not `rateDivisor`.
  /// VibeServer isn't rung-throttled (tick() is skipped for it), so linkMgr.adaptiveRung would sit
  /// at its init value (2 = throttled amber) forever. Its lower fps is a DELIBERATE bins/fftRate
  /// choice, not a symptom — the glyph must read healthy (1), never a throttled/red indicator.
  var adaptiveRung: Int { isVibe ? 1 : linkMgr.adaptiveRung }
  /// ★ VibeServer NEVER "settles": stepLinkManagement() guards on `!isVibe`, so linkMgr.tick() is
  /// never called for it — and `settling` inits TRUE in adaptive/AUTO mode, so it would otherwise
  /// stay true FOREVER (VibeServer showed a permanent "Initialising" pill + breathing/colour-cycling
  /// link icon, including on every wrist-up). VibeServer sets bins/fftRate directly at both ends, so
  /// there is no rate to "work out" — the honest answer is not-settling. UberSDR still settles (and
  /// the 12s deadline in LinkManager.tick clears a stuck hold-band case there).
  var linkSettling: Bool { isVibe ? false : linkMgr.settling }

  private func stepLinkManagement() {
    // UberSDR only: VibeServer has fftRate/bins and we own both ends there.
    guard !isVibe, !goingIdle else { return }
    linkMgr.tick(fps: framesPerSec,
                 live: status == "live" && everHadFrames,
                 // A zoom/tune re-subscribes and legitimately pauses frames.
                 settled: ProcessInfo.processInfo.systemUptime - lastViewSentAt > 3)
  }

  private func sendRate() {
    let msg: [String: Any] = ["type": "set_rate", "divisor": max(1, min(8, rateDivisor))]
    specSock.send(json: msg)
  }

  /// Crown zoom. The REAL server zoom — finer bins, not a magnified crop. That is the only
  /// thing that beats the bin-resolution ceiling, and it is why the watch feels sharp.
  func zoom(delta: Int) {
    guard delta != 0, viewBinBw > 0 else { return }
    /* ★★★ AN ICOM: ZOOM IS THE RADIO'S SPAN LADDER (plan §2.2) — 475 real points over one of its rungs, nothing
     *  in between and nothing past the narrowest (zooming the picture would invent resolution). One rung per
     *  detent, compounding through the coalesced send; the server picks the nearest rung and its config is the
     *  answer. The span is the radio's, so the owner lock covers it. */
    if let ic = icom, !ic.spans.isEmpty {
      guard !icomRefused() else { return }
      let n = Double(max(binCount, 1))
      var rung = viewBinBw * n
      for _ in 0..<min(abs(delta), 8) { rung = IcomRadio.spanStep(ic.spans, current: rung, dir: delta) }
      sendViewCoalesced(frequency, rung / n)
      return
    }
    // Half an octave per detent. The server zooms in DISCRETE octaves, so a small per-detent
    // creep (was /6 = 6 clicks) produced no visible change until the server's nearest level
    // finally flipped — the "ring fills as you spin, then pops back" stickiness. Half-octave
    // steps cross a server level every ~1–2 clicks, snappy without being a full-octave lurch.
    let factor = pow(2.0, -Double(delta) / 2.0)
    let n = Double(max(binCount, 256))
    // ★★★ DO NOT ASK FOR A SPAN THE SERVER CANNOT CENTRE ON THE VFO.
    //
    //     This display is VFO-CENTRED by design — drawVFO puts the needle in the middle and the
    //     scale is drawn around it. So a span wider than TWICE the distance from the VFO to the
    //     bottom of the receiver's range cannot be honoured: at 648 kHz, a 30 MHz view would need
    //     to start 14.35 MHz below zero. The server clamps the centre — correctly — and then
    //     every bin we receive is offset from where we draw it: the signals bunch into the left
    //     half and the right half is empty, with the needle stranded at "0.0M" (Stuart's
    //     screenshot, 2026-08-18, tuned to 648 kHz and fully zoomed out).
    //
    // ★★ AND IT IS THE SAME ROOT AS THE FREEZE. Asking for an un-centrable span is what made the
    //    client and server argue for ever (see the bounded re-assertions in the config handler).
    //    Bounding the argument stopped the freeze; bounding the REQUEST stops the disagreement
    //    from happening at all — which is the better half of the fix, because the picture is then
    //    honest rather than merely unfrozen.
    //
    // ★ 10 kHz is the bottom of UberSDR's range (its own client clamps 10 kHz–30 MHz), and 30 MHz
    //   remains the ceiling for a VFO high enough to allow it.
    // ★★ AND A PRACTICAL CEILING, BECAUSE THE SCREEN IS THE OTHER CONSTRAINT. The waterfall is
    //    ~180 px wide: 30 MHz across it is ~170 kHz PER PIXEL, which is a smear, not a view — a
    //    whole broadcast band collapses into three pixels. Stuart: "no point being able to zoom
    //    out to the full 0-30MHz anyway." 2 MHz is ~11 kHz/px, which still shows an entire
    //    broadcast band with its stations distinguishable, and it is the widest view on this
    //    screen that is worth drawing.
    // ★ One constant, deliberately: if a wider view ever earns its place, this is the only line
    //   to change.
    // ★ No ceiling here any more: sendView() clamps every request with the SERVER'S bin count,
    //   which is the only arithmetic that matches what the server will actually do.
    let bb = max(6_000 / n, viewBinBw * factor)
    // Anchor the zoom on the TUNED frequency, not viewCenterHz. viewCenterHz gets
    // overwritten by the server's reported frame centre (see line ~578), which can
    // drift a touch from where we're actually tuned — so zooming off viewCenterHz
    // pulled the spectrum to a stale centre and it only snapped back on the next
    // tune nudge (which resets viewCenterHz to the truth). The VFO is always the
    // source of truth here, exactly as the phone anchors zoom on the tuned freq.
    sendViewCoalesced(frequency, bb)
  }

  var spanHz: Double { binBandwidth * Double(max(binCount, 1)) }

  /// The span the ticker should draw at — the width actually ON SCREEN, which is the DESIRED
  /// view (`viewBinBw`), not the server's raw `binBandwidth`. They agree in steady state, but
  /// across a reconnect the server sends a wide-default config first: `binBandwidth` jumps to
  /// full span for a moment before our re-asserted zoom lands, so `spanHz` would snap wide and
  /// then narrow. The waterfall doesn't snap — its rows are held until the scale is trustworthy
  /// — and `viewBinBw` holds the user's zoom throughout, so the ticker built on it stays put
  /// too. (Zoom stays instant: `viewBinBw` is the PREDICTED width, updated the moment you zoom.)
  var displaySpanHz: Double { (viewBinBw > 0 ? viewBinBw : binBandwidth) * Double(max(binCount, 1)) }
}
