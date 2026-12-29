/* ★★★ 12-27 VIBESURROUND (Stuart: "if we can make it an invisible bridge that lives in the menu bar then that would be ace" · "vibesurround will be what steer is
 * now just in the menubar"): the Mac plays into our sound card, this plays it through his room to the headphones. The engine is Steer's own (../steer/Core.swift);
 * the room comes from Steer, which is inside this app as "Settings…". Sleeps when nothing plays; steps aside for speakers and calls. */
import SwiftUI
import AVFoundation
import CoreAudio
import ServiceManagement
import CoreMotion

let SYS = AudioObjectID(kAudioObjectSystemObject), OUTS = kAudioObjectPropertyScopeOutput
let TUNER = "net.vibesdr.steer-test"

/** what to do, from what is true now — on its own so it can be tested without a sound card */
enum Act: Equatable { case nothing, play, aside, handBack, lost }
func decide(on: Bool, yielded: Bool, card: Bool, defIsCard: Bool, defUsed: Bool, defCall: Bool, outAlive: Bool, outUsed: Bool, outCall: Bool) -> Act {
  if !card { return .nothing }
  if !on { return defIsCard ? .handBack : .aside }   // before the settings window: off with it open left the Mac on a card nobody played
  if yielded { return .aside }
  if defIsCard { return !outAlive ? .lost : outUsed && !outCall ? .play : .handBack }   // .lost: the headphones went, the speakers take over
  return defUsed && !defCall ? .play : .aside }

/* ★★ 12-27 HIS PICK WINS (Stuart: "I can no longer connect directly to the airpods to A/B"): choosing the headphones in the Sound menu while we play through them
 *  = straight to them, until he chooses the card or turns the switch on again, or they go away. Not a pick: the moment we took over ourselves, or macOS moving
 *  the sound as they go on or off the head. */
func picked(running: Bool, defIsOut: Bool, sinceTook: Double, sinceWear: Double) -> Bool { running && defIsOut && sinceTook > 1 && sinceWear > 3 }

/** what happened, for finding faults: Application Support/VibeSurround/log.txt, the last ~200 KB */
func vlog(_ t: String) { let u = RoomFile.url.deletingLastPathComponent().appendingPathComponent("log.txt"), f = DateFormatter(); f.dateFormat = "dd/MM HH:mm:ss.SSS"; let l = Data((f.string(from: Date()) + "  " + t + "\n").utf8)
  if let n = (try? FileManager.default.attributesOfItem(atPath: u.path))?[.size] as? Int, n > 200_000 { try? FileManager.default.removeItem(at: u) }
  if let h = try? FileHandle(forWritingTo: u) { h.seekToEndOfFile(); h.write(l); try? h.close() } else { try? FileManager.default.createDirectory(at: u.deletingLastPathComponent(), withIntermediateDirectories: true); try? l.write(to: u) } }
/* ★★ 12-27 TAKEN OFF = PAUSE (Stuart: "our app blocks the airpods so removing them from my head doesnt auto pause"): macOS pauses only when the AirPods are the
 *  chosen output, and now that is our card. The headphones' motion sensors come and go with the head (to be proven: the log says); we pause the player and
 *  start it again when they are back on. */
final class Wear: NSObject, CMHeadphoneMotionManagerDelegate { private let m = CMHeadphoneMotionManager(); private var act: Any?; var changed: ((Bool) -> Void)?; private(set) var worn: Bool?
  func start() { guard !m.isConnectionStatusActive else { return }; vlog("motion: allowed \(CMHeadphoneMotionManager.authorizationStatus().rawValue) available \(m.isDeviceMotionAvailable)"); m.delegate = self; m.startConnectionStatusUpdates()
    if #available(macOS 15.0, *) { let a = CMHeadphoneActivityManager(); act = a; if a.isStatusAvailable { a.startStatusUpdates(to: .main) { s, e in vlog("activity status \(s.rawValue) \(e?.localizedDescription ?? "")") } } } }
  func headphoneMotionManagerDidConnect(_ x: CMHeadphoneMotionManager) { DispatchQueue.main.async { self.set(true) } }
  func headphoneMotionManagerDidDisconnect(_ x: CMHeadphoneMotionManager) { DispatchQueue.main.async { self.set(false) } }
  private func set(_ v: Bool) { vlog("headphones \(v ? "on" : "off") the head (motion)"); guard worn != v else { return }; worn = v; changed?(v) } }
/** pause or play whatever is playing: the system's own command first, then the players that take instructions */
enum Player { static let send: (@convention(c) (UInt32, CFDictionary?) -> Bool)? = { guard let h = dlopen("/System/Library/PrivateFrameworks/MediaRemote.framework/MediaRemote", RTLD_NOW), let f = dlsym(h, "MRMediaRemoteSendCommand") else { return nil }; return unsafeBitCast(f, to: (@convention(c) (UInt32, CFDictionary?) -> Bool).self) }()
  static func command(_ play: Bool) -> Bool { let ok = send?(play ? 0 : 1, nil) ?? false; vlog("system \(play ? "play" : "pause"): \(ok)"); return ok }
  static func script(_ play: Bool, _ ids: [String]) -> [String] { ids.filter { id in guard !NSRunningApplication.runningApplications(withBundleIdentifier: id).isEmpty else { return false }; var e: NSDictionary?
    let r = NSAppleScript(source: "tell application id \"\(id)\"\n" + (play ? "play\nreturn true" : "if player state is playing then\npause\nreturn true\nend if\nreturn false") + "\nend tell")?.executeAndReturnError(&e); vlog("\(id) \(play ? "play" : "pause"): \(r?.booleanValue ?? false) \(e?[NSAppleScript.errorMessage] ?? "")"); return r?.booleanValue ?? false } } }

@MainActor final class Surround: ObservableObject { static let shared = Surround()
  let d = UserDefaults.standard
  @Published var on = UserDefaults.standard.object(forKey: "on") as? Bool ?? true { didSet { d.set(on, forKey: "on"); direct = false; reconcile() } }
  @Published var direct = false; private var took = Date.distantPast, wore = Date.distantPast
  var live: Bool { on && !direct }
  @Published var status = ""
  @Published var outName = ""
  @Published var playing = false
  var open = false
  @Published var vol: Double { didSet { d.set(vol, forKey: "vol"); lev() } }
  @Published var avol = UserDefaults.standard.object(forKey: "avol") as? Double ?? -3 { didSet { d.set(avol, forKey: "avol"); lev() } }   // films and Atmos; vol = stereo. −3: his own pick 12-29, Sound Check off
  func lev() { core.level(vol, surround: avol) }
  @Published var away = UserDefaults.standard.object(forKey: "away") as? Double ?? 10 { didSet { d.set(away, forKey: "away"); refilter() } }
  /** ★★★ 12-27 his own lounge as a second room (Live.swift loungeRoom) — to compare with the tuned one */
  let loungeFile = Bundle.main.url(forResource: "Lounge", withExtension: "vibesurround").flatMap(RoomFile.read)
  @Published var lounge = UserDefaults.standard.bool(forKey: "lounge") { didSet { d.set(lounge, forKey: "lounge"); refilter() } }
  @Published var solid = UserDefaults.standard.object(forKey: "solid") as? Bool ?? true { didSet { d.set(solid, forKey: "solid"); core.solid = solid } }
  /** ★★ 12-28 GAME MODE: the engine is made again at the other size, with nothing running */
  @Published private(set) var game = UserDefaults.standard.bool(forKey: "game")
  func setGame(_ v: Bool) { guard v != game else { return }; game = v; d.set(v, forKey: "game"); let was = io != .off; stopIO(); q.sync {}; Thread.sleep(forTimeInterval: 0.03); LB = v ? 128 : 512; core = LiveCore(); flipTold = 0; dryTold = 0; jumpTold = 0; if let f = file { take(f) }; vlog("game mode \(v)"); DistributedNotificationCenter.default().postNotificationName(VS_GAME, object: v ? "1" : "0", userInfo: nil, deliverImmediately: true); if was { reconcile() } }
  @Published var stereoUp: Bool { didSet { d.set(stereoUp, forKey: "stereoUp"); core.stereoUp = stereoUp } }
  @Published var bass: Double { didSet { d.set(bass, forKey: "bass"); refilter() } }
  @Published var highs: Double { didSet { d.set(highs, forKey: "highs"); refilter() } }
  @Published var shighs = UserDefaults.standard.object(forKey: "shighs") as? Double ?? 3 { didSet { d.set(shighs, forKey: "shighs"); refilter() } }
  @Published var avoices = UserDefaults.standard.object(forKey: "avoices") as? Bool ?? true { didSet { d.set(avoices, forKey: "avoices"); refilter() } }
  @Published var avroom = UserDefaults.standard.object(forKey: "avroom") as? Double ?? 0 { didSet { d.set(avroom, forKey: "avroom"); refilter() } }
  @Published var vroom = UserDefaults.standard.object(forKey: "vroom") as? Double ?? 0 { didSet { d.set(vroom, forKey: "vroom"); refilter() } }
  @Published var voices = UserDefaults.standard.object(forKey: "voices") as? Bool ?? true { didSet { VibeUpmix51.voicesDown = voices; d.set(voices, forKey: "voices"); refilter() } }
  @Published var sbass: Double { didSet { d.set(sbass, forKey: "sbass"); refilter() } }
  @Published var room = [Float](repeating: 0, count: LCH)
  @Published var ears: [Float] = [0, 0]
  @Published var cut: Float = 0
  @Published var hasCard = CA.find(LIVE_UID) != nil
  @Published private(set) var yielded = false   // Settings has the sound: its sliders are the ones that work
  @Published var oldName = CA.find(LIVE_UID).map { CA.name($0) != CARD_NAME } ?? false   // the card still says "Steer Surround": the panel offers the new one
  @Published var made = ""
  @Published var canTell = CA.find(LIVE_UID).map { CA.canTell($0) } ?? true   // an older card cannot say how late it is: the panel offers the new one
  @Published var canWhole = CA.find(LIVE_UID).map { CA.canWhole($0) } ?? true   // card 1.4: no crackle as the volume moves
  private(set) var core = LiveCore(); private var file: RoomFile?, busy = false, again = false, q = DispatchQueue(label: "vibesurround.filters", qos: .userInitiated)
  private var card: AudioObjectID = 0, out: AudioObjectID = 0, pIn: AudioDeviceIOProcID?, pOut: AudioDeviceIOProcID?, tm: Timer?, loud = Date(), teller = Teller(), rate = 0.0, ticks = 0
  private var watched = Set<String>()
  enum IO { case off, asleep, listening, playing }; private(set) var io = IO.off

  init() { let d = UserDefaults.standard; if d.bool(forKey: "game") { LB = 128; core = LiveCore() }; let f = Surround.load()
    if !d.bool(forKey: "clear1") { d.set(true, forKey: "clear1"); d.set(3.0, forKey: "highs") }   // a new Mac starts with his 12-29 05:00 lock
    if !d.bool(forKey: "nolim") { d.set(true, forKey: "nolim"); if let v = d.object(forKey: "vol") as? Double { d.set(max(-20, v - 6), forKey: "vol") } }   // no limiter any more: the headroom is in the Volume   // the tone is built in now: Highs starts from it
    if !d.bool(forKey: "trim0") { d.set(true, forKey: "trim0"); d.set(TRIM0, forKey: "vol") }   // 1.34: as loud as the original
    vol = trimmed(d.object(forKey: "vol") as? Double ?? TRIM0, TRIM0); stereoUp = d.object(forKey: "stereoUp") as? Bool ?? f?.stereoUp ?? true
    bass = d.object(forKey: "bass") as? Double ?? (f?.big == false ? 0 : f?.bass ?? 0); highs = d.object(forKey: "highs") as? Double ?? 3; sbass = d.object(forKey: "sbass") as? Double ?? 3
    take(f) }
  static func load() -> RoomFile? { RoomFile.read(RoomFile.url) ?? Bundle.main.url(forResource: "Room", withExtension: "vibesurround").flatMap(RoomFile.read) }
  private func take(_ f: RoomFile?) { guard let f else { status = "No room yet: open Settings"; return }
    file = f; f.statics(); core.foldC = f.foldC; core.stereoUp = stereoUp; core.solid = solid; lev(); let t = DateFormatter(); t.dateFormat = "d MMM, HH:mm"; made = t.string(from: f.made)
    let g = lounge ? loungeFile ?? f : f; core.set(g.sur.spectra(bass, highs, clear: true, away: away, voice: avoices, vroom: avroom / 100), g.st.spectra(sbass, shighs, clear: false, up: true, voice: voices, vroom: vroom / 100), LiveUp(f.up)); VibeUpmix51.voicesDown = voices }
  /** the sliders: new filters off the main thread, the newest figures win */
  private func refilter() { guard let f = lounge ? loungeFile ?? file : file else { return }; if busy { again = true; return }; busy = true; let b = bass, h = highs, s = sbass, sh = shighs, w = away, vo = voices, vr = vroom / 100, av = avoices, ar = avroom / 100, k = core
    q.async { let x = f.sur.spectra(b, h, clear: true, away: w, voice: av, vroom: ar), y = f.st.spectra(s, sh, clear: false, up: true, voice: vo, vroom: vr); k.set(x, y); DispatchQueue.main.async { self.busy = false; if self.again { self.again = false; self.refilter() } } } }
  /** the sliders as they stand in Settings; only what moved, so the filters are made once */
  func take(_ s: Sliders) { func p<T: Equatable>(_ k: ReferenceWritableKeyPath<Surround, T>, _ v: T) { if self[keyPath: k] != v { self[keyPath: k] = v } }
    p(\.vol, s.vol); p(\.avol, s.avol); p(\.bass, s.bass); p(\.highs, s.highs); p(\.sbass, s.sbass); p(\.shighs, s.shighs); p(\.away, s.away); p(\.vroom, s.vroom); p(\.avroom, s.avroom); p(\.stereoUp, s.stereoUp); p(\.solid, s.solid); p(\.voices, s.voices); p(\.avoices, s.avoices) }
  /** ★ 12-29 for the room picture (RoomWindow.swift): where the speakers stand, and how many frames ago what is heard now went past (the upmix writes its own later) */
  var place: RoomPlace { RoomPlace((lounge ? loungeFile ?? file : file)?.about ?? "") }
  var heardLag: Int { Int(late(core.mode, core.holds) * 48 - (core.mode == 1 ? core.path(1) - core.path(0) : 0)) }
  /** a new room from the tuner, with its sliders */
  func newRoom() { guard let f = RoomFile.read(RoomFile.url) else { return }; file = nil; vol = trimmed(f.vol, TRIM0); avol = trimmed(f.avol ?? avol, 0); stereoUp = f.stereoUp; bass = f.big ? f.bass : 0; highs = f.big ? f.highs : 0; sbass = f.sbass; shighs = f.shighs ?? shighs; voices = f.voices ?? voices; vroom = f.vroom ?? vroom; avoices = f.avoices ?? avoices; avroom = f.avroom ?? avroom; if let v = f.solid { solid = v }; if let v = f.away { away = v }; take(f) }

  func start() { watch(SYS, kAudioHardwarePropertyServiceRestarted)
    watch(SYS, kAudioHardwarePropertyDefaultOutputDevice); watch(SYS, kAudioHardwarePropertyDevices)
    let n = DistributedNotificationCenter.default(), m = OperationQueue.main
    n.addObserver(forName: VS_ROOM, object: nil, queue: m) { _ in MainActor.assumeIsolated { self.newRoom() } }
    n.addObserver(forName: VS_SLIDERS, object: nil, queue: m) { x in guard let t = x.object as? String, let s = try? JSONDecoder().decode(Sliders.self, from: Data(t.utf8)) else { return }; MainActor.assumeIsolated { self.take(s) } }
    n.addObserver(forName: VS_YIELD, object: nil, queue: m) { _ in MainActor.assumeIsolated { self.yielded = true; self.reconcile() } }   // the Mac stays on the card (12-29): Settings reads "out" for the headphones
    n.addObserver(forName: VS_BACK, object: nil, queue: m) { _ in MainActor.assumeIsolated { self.back() } }
    let w = NSWorkspace.shared.notificationCenter
    w.addObserver(forName: NSWorkspace.didTerminateApplicationNotification, object: nil, queue: m) { x in   // the tuner crashed or was forced to quit: never stay silent
      let id = (x.userInfo?[NSWorkspace.applicationUserInfoKey] as? NSRunningApplication)?.bundleIdentifier; MainActor.assumeIsolated { if id == TUNER { self.back() } } }
    w.addObserver(forName: NSWorkspace.didWakeNotification, object: nil, queue: m) { _ in MainActor.assumeIsolated { self.stopIO(); self.later(1.5) } }
    guard CA.find(LIVE_UID) != nil else { status = "The sound card isn't installed"; return }
    AVCaptureDevice.requestAccess(for: .audio) { ok in DispatchQueue.main.async { ok ? self.reconcile() : (self.status = "macOS is blocking the sound card: Privacy & Security → Microphone → turn VibeSurround on, then quit and open it again") } } }
  private func back() { guard yielded else { return }; yielded = false
    if let o = UserDefaults(suiteName: TUNER)?.string(forKey: "live.out").flatMap(CA.find), CA.alive(o), used(o) { out = o; d.set(CA.uid(o), forKey: "out") }; later(0.05) }   // Settings may have moved to other headphones
  private func later(_ s: Double) { DispatchQueue.main.asyncAfter(deadline: .now() + s) { self.reconcile() } }
  private func watch(_ o: AudioObjectID, _ s: AudioObjectPropertySelector) { let k = "\(o) \(s)"; guard !watched.contains(k) else { return }; watched.insert(k); var a = CA.addr(s)
    AudioObjectAddPropertyListenerBlock(o, &a, DispatchQueue.main) { _, _ in MainActor.assumeIsolated { self.changed(o, s) } } }
  private func changed(_ o: AudioObjectID, _ s: AudioObjectPropertySelector) {
    if s == kAudioHardwarePropertyServiceRestarted { vlog("macOS's sound service restarted"); stopIO(); watched = []; for x in [kAudioHardwarePropertyServiceRestarted, kAudioHardwarePropertyDefaultOutputDevice, kAudioHardwarePropertyDevices] { watch(SYS, x) }; later(2); return }   // a new sound card was installed
    if s == kAudioDevicePropertyDeviceIsRunningSomewhere && o == card { if io == .asleep && running(card) { wake() }; return }
    if s == kAudioDevicePropertyNominalSampleRate { if o == out && io == .playing && CA.rate(o) != rate { stopIO(); later(0.3) }; return }
    if s == kAudioHardwarePropertyDefaultOutputDevice && !on && !yielded && io == .off && card != 0 && CA.defOut == card { vlog("the card was chosen: on"); on = true; return }
    later(0.15) }   // let macOS finish changing its mind
  private func running(_ o: AudioObjectID) -> Bool { (CA.get(o, kAudioDevicePropertyDeviceIsRunningSomewhere, UInt32(0)) ?? 0) != 0 }

  /** headphones? Bluetooth and the headphone socket are, unless he says otherwise; anything else only when he ticks it */
  func used(_ o: AudioObjectID) -> Bool { guard o != 0, CA.uid(o) != LIVE_UID else { return false }
    if let v = (d.dictionary(forKey: "use") as? [String: Bool])?[CA.uid(o)] { return v }
    return CA.isHeadphones(o) }
  func use(_ v: Bool) { let o = current; guard o != 0 else { return }; var m = d.dictionary(forKey: "use") as? [String: Bool] ?? [:]; m[CA.uid(o)] = v; d.set(m, forKey: "use"); reconcile() }
  /** the device his sound really comes out of */
  var current: AudioObjectID { let o = CA.defOut; return CA.uid(o) == LIVE_UID ? out : o }
  /** a call: the headphones' own microphone is in use by something */
  private func call(_ o: AudioObjectID) -> Bool { let u = CA.uid(o); guard u.hasSuffix(":output"), let m = CA.find(String(u.dropLast(7)) + ":input") else { return false }
    watch(m, kAudioDevicePropertyDeviceIsRunningSomewhere); return running(m) }

  func reconcile() { defer { if card != 0 { let v = CA.canTell(card); if v != canTell { canTell = v }; let z = CA.canWhole(card); if z != canWhole { canWhole = z }; let w = CA.name(card) != CARD_NAME; if w != oldName { oldName = w } } }
    let c = CA.find(LIVE_UID); hasCard = c != nil; card = c ?? 0; if card != 0 { watch(card, kAudioDevicePropertyDeviceIsRunningSomewhere) }
    let df = CA.defOut, isCard = card != 0 && df == card
    if isCard || out == 0 { if out == 0 || !CA.all().contains(out) { out = d.string(forKey: "out").flatMap(CA.find) ?? 0 } }
    let hp = CA.all().filter(used), ids = Set(hp.map(CA.uid)), new = hp.first { known != nil && !known!.contains(CA.uid($0)) }; known = ids   // ★ 12-27 the headphones just plugged in or put on win (Live.follow in Steer)
    if live, !yielded, let n = new, n != out || !isCard { if isCard { vlog("\(CA.name(n)) connected: over to them"); stopIO(); out = n; d.set(CA.uid(n), forKey: "out") } else if lost { vlog("\(CA.name(n)) connected"); lost = false; CA.defOut = n; return } }
    let alive = CA.alive(out)
    if isCard || (df != out && direct) { direct = false }
    else if live && !yielded && picked(running: io != .off, defIsOut: df == out && alive, sinceTook: -took.timeIntervalSinceNow, sinceWear: -wore.timeIntervalSinceNow) { vlog("he chose \(CA.name(df)): straight to them"); direct = true }
    defer { vlog("\(CA.name(df)) → \(io) · \(status)") }
    let a = decide(on: live, yielded: yielded, card: card != 0, defIsCard: isCard, defUsed: used(df), defCall: call(df), outAlive: alive, outUsed: used(out), outCall: alive && call(out))
    switch a {
    case .nothing: stopIO(); status = "The sound card isn't installed"
    case .play: lost = false; if !isCard { if out != df { stopIO() }; out = df; d.set(CA.uid(df), forKey: "out") }
      guard file != nil else { return }
      watch(out, kAudioDevicePropertyNominalSampleRate); outName = CA.name(out); if io == .off { guard startIO() else { return } }; if !isCard { took = Date(); CA.defOut = card }; if wear.changed == nil { wear.changed = { [weak self] v in MainActor.assumeIsolated { self?.worn(v) } }; wear.start() }; say()
    case .aside: stopIO(); outName = CA.name(df); status = !on ? "Off" : direct ? "Straight to the headphones, no VibeSurround. Turn the switch on to bring it back" : yielded ? "Settings are open: the sound comes from there" : call(df) ? "On a call: stepping aside" : "Stepping aside for \(CA.name(df))"
    case .handBack: stopIO(); if let s = alive ? out : hp.first ?? speakers() { CA.defOut = s }
    case .lost: stopIO(); if let s = hp.first ?? speakers() { lost = hp.isEmpty; CA.defOut = s; status = "The headphones went away" } } }
  private func speakers() -> AudioObjectID? { CA.speakers() }
  private var known: Set<String>?, lost = false

  // ── the two devices
  private func startIO() -> Bool { let k = core; CA.set(card, kAudioDevicePropertyNominalSampleRate, Double(48000)); rate = CA.rate(out); let rt = rate; guard rt > 0 else { return false }
    for x in [card, out] { CA.set(x, kAudioDevicePropertyBufferFrameSize, UInt32(LB)) }
    let m = d.object(forKey: "lastMode") as? Int ?? 1, l = late(m, k.holds)   // before a player opens the card: the delay it is about to have
    canTell = CA.canTell(card); if canTell, teller.start(card, l) { vlog(String(format: "players told: %.0f ms", l)); Thread.sleep(forTimeInterval: 0.15) }   // macOS makes the change before the sound starts
    Procs.again(); let gi = Gate(), go = Gate(); gIn?.open = false; gOut?.open = false; gIn = gi; gOut = go
    let a = AudioDeviceCreateIOProcIDWithBlock(&pIn, card, nil) { _, i, _, oo, _ in
      for b in UnsafeMutableAudioBufferListPointer(oo) { if let m = b.mData { memset(m, 0, Int(b.mDataByteSize)) } }
      guard gi.open, let b = UnsafeMutableAudioBufferListPointer(UnsafeMutablePointer(mutating: i)).first, let m = b.mData, b.mNumberChannels > 0 else { return }
      let ch = Int(b.mNumberChannels); k.feed(m.assumingMemoryBound(to: Float.self), ch, Int(b.mDataByteSize) / 4 / ch) }
    let mono = UnsafeMutablePointer<Float>.allocate(capacity: 8192)   // kept for the life of the app: a handful of restarts at most
    let b = AudioDeviceCreateIOProcIDWithBlock(&pOut, out, nil) { _, _, _, oo, _ in
      let l = UnsafeMutableAudioBufferListPointer(oo); for b in l { if let m = b.mData { memset(m, 0, Int(b.mDataByteSize)) } }
      guard go.open, let b = l.first, let m = b.mData?.assumingMemoryBound(to: Float.self) else { return }; let ch = Int(b.mNumberChannels), n = Int(b.mDataByteSize) / 4 / max(1, ch)
      if ch >= 2 { k.pull(m, m + 1, ch, n, rt) } else if l.count > 1, let r = l[1].mData?.assumingMemoryBound(to: Float.self) { k.pull(m, r, 1, n, rt) }
      else if n <= 8192 { k.pull(m, mono, 1, n, rt); for i in 0..<n { m[i] = 0.5 * (m[i] + mono[i]) } } }
    guard a == noErr, b == noErr, AudioDeviceStart(card, pIn) == noErr, AudioDeviceStart(out, pOut) == noErr else { vlog("start failed \(a) \(b)"); stopIO(); status = "Could not open \(CA.name(out))"; return false }
    io = .playing; held = false; loud = Date(); clock(); link.start(card, out, k); vlog("volume " + (link.linked ? "linked to the headphones" : "on the card") + (link.isWhole ? ", the card leaves the sound whole" : "")); if resume { resume = false; DispatchQueue.main.asyncAfter(deadline: .now() + 1.2) { guard self.io != .off, self.wear.worn != false, self.core.quiet >= 20 || self.io != .playing else { return }; vlog("back on and connected: playing again"); self.goOn() } }; return true }
  private var gIn: Gate?, gOut: Gate?, resume = false, bad = 0, lastDry = 0, lastFed = 0, lastPulled = 0, checked = Date(), healed = Date.distantPast
  /** ★ 12-29 once a second: gaps that go on are never left to go on — the sound is started afresh, once a minute at most, and the log says what was wrong */
  private func health() { let dt = -checked.timeIntervalSinceNow; guard dt >= 0.95 else { return }; let dn = core.dry - lastDry, fi = Double(core.fed - lastFed) / dt, po = Double(core.pulled - lastPulled) / dt; lastDry = core.dry; lastFed = core.fed; lastPulled = core.pulled; checked = Date(); bad = dn >= 4 && dt < 3 ? bad + 1 : 0
    if bad >= 3, healed.timeIntervalSinceNow < -60 { bad = 0; healed = Date(); vlog(String(format: "BROKEN UP: %d gaps a second, %.0f frames a second in, %.0f out at %.0f: starting the sound afresh", dn, fi, po, rate)); stopIO(); later(0.5) } }
  private let link = VolumeLink()
  private func clock() { tm?.invalidate(); let t = Timer(timeInterval: open ? 0.1 : 1, repeats: true) { _ in MainActor.assumeIsolated { self.tick() } }; t.tolerance = open ? 0.02 : 0.3; RunLoop.main.add(t, forMode: .common); tm = t }
  func panel(_ v: Bool) { open = v; if io == .playing || io == .listening { clock() }; if v { say() } }
  private func stopIO() { link.stop(); tm?.invalidate(); tm = nil
    stopOut(); if let p = pIn { if let e = Procs.end(card, p, gIn) { vlog("the card: " + e) }; pIn = nil }; io = .off; playing = false }
  private func stopOut() { if let p = pOut { if let e = Procs.end(out, p, gOut) { vlog("the headphones: " + e) }; pOut = nil } }
  /** ten quiet seconds: let the headphones (and the Mac) rest. A player holding the card open in silence: keep one ear on the card only */
  private func rest() { AudioDeviceStop(out, pOut); AudioDeviceStop(card, pIn); playing = false; room = room.map { _ in 0 }; ears = [0, 0]
    if running(card) { AudioDeviceStart(card, pIn); io = .listening } else { io = .asleep; tm?.invalidate(); tm = nil }; say() }
  private func wake() { guard io == .asleep || io == .listening else { return }; if io == .asleep { AudioDeviceStart(card, pIn) }
    if AudioDeviceStart(out, pOut) != noErr { stopIO(); later(0.5); return }; io = .playing; loud = Date(); clock(); say() }
  private let wear = Wear(); private var pausedAt: Date?, scripted = [String](), held = false
  private func goOn() { if let p = pausedAt, Date().timeIntervalSince(p) < 3600 { if scripted.isEmpty { _ = Player.command(true) } else { _ = Player.script(true, scripted) } }; pausedAt = nil }
  private func worn(_ v: Bool) { wore = Date(); if v, io == .off, pausedAt != nil { resume = true }   // ★ 12-29 they had gone altogether: on again once we are connected
    guard io != .off, CA.uid(CA.defOut) == LIVE_UID, CA.uid(out).hasSuffix(":output") else { return }
    if !v { guard io == .playing, core.quiet < 100 else { return }; pausedAt = Date(); scripted = []; _ = Player.command(false)
      DispatchQueue.main.asyncAfter(deadline: .now() + 0.8) { guard self.wear.worn == false, self.io == .playing, self.core.quiet < 20 else { vlog("paused"); return }   // still playing: ask the players
        self.scripted = Player.script(false, ["com.apple.Music", "com.apple.TV", "com.spotify.client"])
        DispatchQueue.main.asyncAfter(deadline: .now() + 0.8) { guard self.wear.worn == false, self.io == .playing, self.core.quiet < 20 else { vlog("paused by asking the player"); return }
          vlog("could not pause it: silent until they are back on"); self.held = true; AudioDeviceStop(self.out, self.pOut); self.status = "Headphones off: muted" } } }
    else { if held { held = false; if io == .playing { AudioDeviceStart(out, pOut) }; say() }
      if core.quiet >= 20 || io != .playing { goOn() }; pausedAt = nil } }
  private var idle = 0
  private var dryTold = 0, jumpTold = 0, flipTold = 0
  private func tick() { ticks += 1; let sound = core.quiet < 20; if io == .playing { health(); if io == .off { return } }
    if core.dry != dryTold || core.jumps != jumpTold { if sound || core.jumps != jumpTold { vlog(String(format: "sound ran dry ×%d, jumped ×%d · cushion now +%.0f ms, %.0f ms held", core.dry - dryTold, core.jumps - jumpTold, core.extra / 48, core.fillMs)) }; dryTold = core.dry; jumpTold = core.jumps }
    if core.flips != flipTold { let f = core.flip, n = ["surround", "stereo upmixed", "stereo as it is"]; vlog(String(format: "%@ → %@ ×%d (fronts %.0f dB, the others %.0f dB)", n[f.from], n[f.to], core.flips - flipTold, 20 * log10(max(f.front, 1e-6)), 20 * log10(max(f.others, 1e-6)))); flipTold = core.flips }
    if let b = core.burst { core.burst = nil; vlog(String(format: "LOUDER: the source %.0f → %.0f dB, ours %.0f → %.0f dB · mode %d, volume put back ×%.2f", b.inWas, b.inDB, b.outWas, b.outDB, b.mode, b.gain)) }
    if io == .listening { if sound { wake() } else { idle += 1; if idle > (open ? 300 : 30) { idle = 0; AudioDeviceStop(card, pIn); if running(card) { AudioDeviceStart(card, pIn) } else { io = .asleep; tm?.invalidate(); tm = nil } } }; return }
    if sound { loud = Date(); if !playing { playing = true; say() } } else if Date().timeIntervalSince(loud) > 10 { rest(); return }
    if !open || ticks % 10 == 0 { if !link.check() { vlog("the card had stopped leaving the sound whole: asked again") }; tell(); if open { say() } }
    if open { var r = room; for c in 0..<LCH { r[c] = max(core.roomPk[c], r[c] * 0.8); core.roomPk[c] = 0 }; room = r
      ears = (0..<2).map { let p = core.outPk[$0]; core.outPk[$0] = 0; return max(p, ears[$0] * 0.8) }; core.peakReset(); cut = core.over } }
  /** how late the sound is heard, for players to hold the picture back (Live.tellDelay in Steer) */
  private func late(_ mode: Int, _ held: Double) -> Double { (core.path(mode) + (mode == 0 && solid && core.canSolid ? Double(Solid.late) : 0)) / 48 + held + Double(CA.late(out)) / max(1, rate) * 1000 }
  private func tell() { guard rate > 0, canTell else { return }; if core.quiet < 20, d.object(forKey: "lastMode") as? Int != core.mode { d.set(core.mode, forKey: "lastMode") }
    let was = teller.told, all = late(core.mode, core.holds); if teller.quiet(card, all, core.quiet) { vlog(String(format: "players told, in silence: %.0f ms (was %.0f)", all, was)) } }
  private func say() { guard io != .off, !held else { return }
    status = !playing ? "Ready: nothing playing" : (core.mode == 1 ? "Stereo, upmixed to 7.1.4" : core.mode == 2 ? "Stereo, as it is" : "Surround, in your room") + String(format: " · %.0f ms", late(core.mode, core.holds)) + (cut > 0.1 ? String(format: " · TOO LOUD: Trim down %.0f", cut.rounded(.up)) : "") }
  func quit() { for t in NSRunningApplication.runningApplications(withBundleIdentifier: TUNER) where t.bundleURL?.path.hasPrefix(Bundle.main.bundlePath) == true { t.terminate() }   // its settings window goes too
    stopIO(); if CA.uid(CA.defOut) == LIVE_UID, let a = CA.alive(out) ? out : CA.all().first(where: used) ?? speakers() { CA.leave(to: a) } }
  /** ★ 12-27 the panel's sliders go INTO the settings window as it opens: it had its own, and closing it put them back over the panel's */
  func tune() { guard let u = Bundle.main.url(forResource: "VibeSurround Settings", withExtension: "app") else { return }
    if NSRunningApplication.runningApplications(withBundleIdentifier: TUNER).isEmpty, let t = UserDefaults(suiteName: TUNER) { t.set(game, forKey: "live.game"); t.set(true, forKey: "live.clear1"); t.set(true, forKey: "live.nolim"); t.set(vol, forKey: "live.vol2"); t.set(avol, forKey: "live.avol"); t.set(true, forKey: "live.big"); t.set(bass, forKey: "live.bass"); t.set(highs, forKey: "live.highs"); t.set(sbass, forKey: "live.sbass"); t.set(stereoUp, forKey: "live.stereoUp"); t.set(solid, forKey: "live.solid"); t.set(away, forKey: "live.away"); t.set(shighs, forKey: "live.shighs"); t.set(voices, forKey: "live.voices"); t.set(vroom, forKey: "live.vroom"); t.set(avoices, forKey: "live.avoices"); t.set(avroom, forKey: "live.avroom") }
    let c = NSWorkspace.OpenConfiguration(); c.arguments = ["--tune"]; NSWorkspace.shared.openApplication(at: u, configuration: c) }
  @Published var installing = false
  func installer() { guard !installing else { return }; installing = true; status = "Installing the sound card: enter your Mac password"
    CA.installCard { ok in vlog("sound card install: \(ok)"); if !ok { self.installing = false; self.status = "The sound card was not installed"; return }
      DispatchQueue.main.asyncAfter(deadline: .now() + 4) { self.installing = false; self.reconcile(); if !self.canTell || !self.canWhole || !self.hasCard { self.status = "The new sound card did not load: restart the Mac" } else { vlog("sound card ready") } } } }
}

struct Panel: View { @ObservedObject var s = Surround.shared; @ObservedObject var w = RoomWindow.shared; @State var login = SMAppService.mainApp.status == .enabled
  func bar(_ x: Float, _ c: Color, _ w: CGFloat = 16) -> some View { ZStack(alignment: .bottom) { RoundedRectangle(cornerRadius: 2).fill(.gray.opacity(0.25)); RoundedRectangle(cornerRadius: 2).fill(c).frame(height: 44 * CGFloat(max(0, min(1, (20 * log10(max(x, 1e-6)) + 60) / 60)))) }.frame(width: w, height: 44) }
  func pct(_ t: String, _ v: Binding<Double>, _ tip: String = "How much echo the room puts on speech and lead vocals") -> some View { HStack { Text(t).fixedSize(); Slider(value: v, in: 0...100, step: 10).labelsHidden(); Text(String(format: "%.0f %%", v.wrappedValue)).monospacedDigit().frame(width: 52, alignment: .trailing) }.help(tip) }
  func slide(_ t: String, _ v: Binding<Double>, _ r: ClosedRange<Double>, _ st: Double) -> some View { HStack { Text(t).frame(width: 60, alignment: .leading); Slider(value: v, in: r, step: st).labelsHidden(); Text(String(format: st < 1 ? "%+.1f" : "%+.0f dB", v.wrappedValue)).monospacedDigit().frame(width: 52, alignment: .trailing) } }
  var body: some View { VStack(alignment: .leading, spacing: 10) {
    HStack { Text("VibeSurround").font(.title3).bold(); Spacer(); Toggle("", isOn: Binding(get: { s.live }, set: { s.on = $0 })).toggleStyle(.switch).labelsHidden() }
    VStack(alignment: .leading, spacing: 2) { Text(s.status).fixedSize(horizontal: false, vertical: true); if !s.outName.isEmpty { Text(s.outName).foregroundStyle(.secondary) } }
    if !s.hasCard || !s.canTell || !s.canWhole || s.oldName { Button(s.hasCard ? (!s.canTell ? "Fix video sync (asks for your password)" : !s.canWhole ? "Fix the crackle when the volume moves (asks for your password)" : "Rename the sound card to VibeSurround (asks for your password)") : "Install the sound card (asks for your password)") { s.installer() }.disabled(s.installing) }
    HStack(alignment: .bottom, spacing: 3) { ForEach(0..<LCH, id: \.self) { c in VStack(spacing: 2) { bar(s.room[c], c >= 8 ? .orange : c == 3 ? .purple : .green); Text(["L", "R", "C", "Sub", "Ls", "Rs", "Lb", "Rb", "Tf", "Tf", "Tr", "Tr"][c]).font(.system(size: 11)).fixedSize().foregroundStyle(.secondary) }.frame(width: 20) }
      Spacer(minLength: 4); VStack(spacing: 2) { HStack(spacing: 3) { bar(s.ears[0], s.cut > 0.1 ? .red : .blue); bar(s.ears[1], s.cut > 0.1 ? .red : .blue) }; Text("Ears").font(.system(size: 11)).fixedSize().foregroundStyle(.secondary) } }
    Toggle("Game mode", isOn: Binding(get: { s.game }, set: { s.setGame($0) })).help("The sound arrives sooner. For wired headphones; Bluetooth adds its own delay. Leave it off for music and films")
    Divider()
    if s.loungeFile != nil { Picker("", selection: $s.lounge) { Text("Tuned room").tag(false); Text("My lounge").tag(true) }.pickerStyle(.segmented).labelsHidden() }
    if s.yielded { Text("Settings are open: move the sliders there").font(.callout).foregroundStyle(.orange) }
    Group { Text("Films, Atmos and 5.1").foregroundStyle(.secondary); slide("Trim", $s.avol, TRIMS, 1); slide("Bass", $s.bass, 0...8, 0.5); slide("Highs", $s.highs, 0...8, 0.5)
    Toggle("Natural voices", isOn: $s.avoices).help("Evens out the centre speaker: film dialogue and lead vocals"); pct("Voice room", $s.avroom)
    if !s.lounge { Toggle("Solid positions", isOn: $s.solid).help("A sound mixed over several speakers down one side comes from one spot") }
    if s.solid && !s.lounge { HStack { Text("Distance").frame(width: 60, alignment: .leading); Slider(value: $s.away, in: 0...18, step: 1).labelsHidden(); Text(String(format: "%.0f", s.away)).monospacedDigit().frame(width: 60, alignment: .trailing) }.help("How far away those sounds are") }
    if s.solid && !s.lounge && !s.core.canSolid { Text("Open Settings once to make this work").font(.caption).foregroundStyle(.orange) }
    Divider()
    Text("Stereo").foregroundStyle(.secondary); if s.stereoUp { slide("Trim", Binding(get: { s.vol - TRIM0 }, set: { s.vol = $0 + TRIM0 }), TRIMS, 1) } else { Text("The original, untouched").font(.callout).foregroundStyle(.secondary) }
    Picker("", selection: $s.stereoUp) { Text("7.1.4 upmix").tag(true); Text("As it is").tag(false) }.pickerStyle(.segmented).labelsHidden()
    if s.stereoUp { slide("Bass", $s.sbass, 0...8, 0.5); slide("Highs", $s.shighs, 0...8, 0.5); Toggle("Natural voices", isOn: $s.voices).help("Evens out what comes from the middle: speech and lead vocals"); if s.voices { pct("Voice room", $s.vroom) } } }.disabled(s.yielded)
    Divider()
    if s.current != 0 && CA.uid(s.current) != LIVE_UID { Toggle("Use with \(CA.name(s.current))", isOn: Binding(get: { s.used(s.current) }, set: { s.use($0) })) }
    Toggle("Open at login", isOn: Binding(get: { login }, set: { v in try? v ? SMAppService.mainApp.register() : SMAppService.mainApp.unregister(); login = SMAppService.mainApp.status == .enabled }))
    HStack { Toggle("Room picture", isOn: $w.shown).help("A small live window: where every sound is. Right-click it for its choices"); Spacer(); if w.shown { Toggle("On top", isOn: $w.onTop).help("Off: an ordinary window that others can cover. Opening this menu brings it back") } }
    HStack { Button("Settings…") { s.tune() }; Spacer(); Button("Quit") { NSApp.terminate(nil) } }
    if !s.made.isEmpty { Text("Room from \(s.made)").font(.callout).foregroundStyle(.secondary) }
  }.padding(14).frame(width: 370).onAppear { s.panel(true); w.front(); login = SMAppService.mainApp.status == .enabled }.onDisappear { s.panel(false) } } }

var keepW: NSWindow?
final class Boss: NSObject, NSApplicationDelegate {
  func applicationDidFinishLaunching(_ n: Notification) { let e = ProcessInfo.processInfo.environment
    if let i = e["VS_IN"], let o = e["VS_OUT"], let r = e["VS_ROOM"] { MainActor.assumeIsolated { renderTest(i, o, r) }; exit(0) }
    if e["VS_LOGIC"] != nil { logicTest(); exit(0) }
    if e["VS_PANEL"] != nil { MainActor.assumeIsolated { let w = NSWindow(contentRect: NSRect(x: 80, y: 80, width: 370, height: 600), styleMask: [.titled], backing: .buffered, defer: false); w.isReleasedWhenClosed = false; w.contentView = NSHostingView(rootView: Panel()); w.orderBack(nil); keepW = w; RoomWindow.shared.start() }; return }   // test: the panel in a window, no sound card touched
    if let i = e["VS_ROOMPIC"], let r = e["VS_ROOM"], let o = e["VS_OUT"] { MainActor.assumeIsolated { roomTest(i, r, o) }; exit(0) }
    MainActor.assumeIsolated { Surround.shared.start(); RoomWindow.shared.start() } }
  func applicationWillTerminate(_ n: Notification) { if ProcessInfo.processInfo.environment["VS_PANEL"] == nil { MainActor.assumeIsolated { Surround.shared.quit() } } } }
/** test: a file through the room file and the engine → a WAV; the sliders as given (VS_SET bass,highs,stereo bass,volume,stereo highs) */
@MainActor func renderTest(_ i: String, _ o: String, _ room: String) { if ProcessInfo.processInfo.environment["VS_GAME"] != nil { LB = 128 }; VibeUpmix51.voicesDown = ProcessInfo.processInfo.environment["VS_VOICE"] != nil; let S = LB, R = LB * 15 / 16; guard let f = RoomFile.read(URL(fileURLWithPath: room)), let a = try? AVAudioFile(forReading: URL(fileURLWithPath: i)), let b = AVAudioPCMBuffer(pcmFormat: a.processingFormat, frameCapacity: AVAudioFrameCount(a.length)), (try? a.read(into: b)) != nil, let d = b.floatChannelData else { print("cannot read"); return }
  let v = (ProcessInfo.processInfo.environment["VS_SET"] ?? "0,0,0,0").split(separator: ",").compactMap { Double($0) }, k = LiveCore(), n = Int(b.frameLength), ch = Int(b.format.channelCount); f.statics(); k.foldC = f.foldC; k.stereoUp = ProcessInfo.processInfo.environment["VS_DRY"] == nil; k.level(v[3], surround: v.count > 5 ? v[5] : nil); k.still = true; k.solid = ProcessInfo.processInfo.environment["VS_SOLID"] != nil
  let t0 = Date(); k.set(f.sur.spectra(v[0], v[1], clear: ProcessInfo.processInfo.environment["VS_OLD"] == nil, away: Double(ProcessInfo.processInfo.environment["VS_AWAY"] ?? "") ?? 0, voice: ProcessInfo.processInfo.environment["VS_AVOICE"] != nil, vroom: Double(ProcessInfo.processInfo.environment["VS_AROOM"] ?? "") ?? 1), f.st.spectra(v[2], v.count > 4 ? v[4] : 0, clear: false, up: true, voice: ProcessInfo.processInfo.environment["VS_VOICE"] != nil, vroom: Double(ProcessInfo.processInfo.environment["VS_VOICE"] ?? "") ?? 1), LiveUp(f.up)); print(String(format: "filters %.0f ms", Date().timeIntervalSince(t0) * 1000))
  let ob = AVAudioPCMBuffer(pcmFormat: AVAudioFormat(standardFormatWithSampleRate: 48000, channels: 2)!, frameCapacity: AVAudioFrameCount(n + 48000))!, p = ob.floatChannelData!; var x = [Float](repeating: 0, count: S * ch), w = 0, due = 0, j = 0; let t1 = Date()
  defer { print(String(format: "highest peak %+.1f dB", 20 * log10(max(k.peak, 1e-6)))) }
  while j + S <= n { for q in 0..<S { for c in 0..<ch { x[q * ch + c] = d[c][j + q] } }; k.feed(x, ch, S); j += S; due += S; while due >= R { k.pull(p[0] + w, p[1] + w, 1, R, 48000); w += R; due -= R } }
  ob.frameLength = AVAudioFrameCount(w); print(String(format: "%.2f %% of a core, gaps %d, jumps %d", Date().timeIntervalSince(t1) / (Double(n) / 48000) * 100, k.dry, k.jumps))
  if let g = try? AVAudioFile(forWriting: URL(fileURLWithPath: o), settings: [AVFormatIDKey: kAudioFormatLinearPCM, AVSampleRateKey: 48000, AVNumberOfChannelsKey: 2, AVLinearPCMBitDepthKey: 32, AVLinearPCMIsFloatKey: true]) { try? g.write(from: ob) } }
func logicTest() {
  for (n, v, w) in [("he picks them", picked(running: true, defIsOut: true, sinceTook: 60, sinceWear: 60), true), ("we just took over", picked(running: true, defIsOut: true, sinceTook: 0.2, sinceWear: 60), false), ("just put on", picked(running: true, defIsOut: true, sinceTook: 60, sinceWear: 1), false), ("another output", picked(running: true, defIsOut: false, sinceTook: 60, sinceWear: 60), false), ("they just connected", picked(running: false, defIsOut: true, sinceTook: 60, sinceWear: 60), false)] { print(v == w ? "ok  " : "BAD ", "pick:", n) }
  func t(_ n: String, _ a: Act, _ w: Act) { print(a == w ? "ok  " : "BAD ", n, a) }
  func D(on: Bool = true, y: Bool = false, card: Bool = true, dc: Bool, du: Bool = false, dcall: Bool = false, oa: Bool = true, ou: Bool = true, oc: Bool = false) -> Act { decide(on: on, yielded: y, card: card, defIsCard: dc, defUsed: du, defCall: dcall, outAlive: oa, outUsed: ou, outCall: oc) }
  t("AirPods connect", D(dc: false, du: true), .play); t("running", D(dc: true), .play); t("he picks the speakers", D(dc: false), .aside); t("AirPods taken off / away", D(dc: true, oa: false), .lost)
  t("call starts while playing", D(dc: true, oc: true), .handBack); t("… then the headphones are the output, call on", D(dc: false, du: true, dcall: true), .aside); t("call over", D(dc: false, du: true), .play)
  t("switched off while playing", D(on: false, dc: true), .handBack); t("off, headphones", D(on: false, dc: false, du: true), .aside); t("no card", D(card: false, dc: false, du: true), .nothing)
  t("tuner has the card", D(y: true, dc: true), .aside); t("switched off with settings open", D(on: false, y: true, dc: true), .handBack); t("unticked while playing", D(dc: true, ou: false), .handBack) }

@main struct VibeSurroundApp: App { @NSApplicationDelegateAdaptor(Boss.self) var boss; @ObservedObject var s = Surround.shared
  var body: some Scene { MenuBarExtra { Panel() } label: { Image(systemName: s.live ? "hifispeaker.2.fill" : "hifispeaker.2") }.menuBarExtraStyle(.window) } }
