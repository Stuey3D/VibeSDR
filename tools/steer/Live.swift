import SwiftUI
import AVFoundation
import CoreAudio
import Accelerate


final class Live: ObservableObject { static let shared = Live()
  @Published var on = false
  @Published var note = ""
  @Published var levels = [Float](repeating: 0, count: LCH)
  @Published var room = [Float](repeating: 0, count: LCH)
  @Published var ears: [Float] = [0, 0]
  @Published var cut: Float = 0   // how far over full scale it goes now, dB (clipping)
  @Published var seen = [Bool](repeating: false, count: LCH)      // has carried sound since Start
  @Published var outName = ""
  @Published var volDB: Double = { let d = UserDefaults.standard; if !d.bool(forKey: "live.nolim") { d.set(true, forKey: "live.nolim"); if d.object(forKey: "live.vol2") != nil { d.set(max(-20, (d.object(forKey: "live.vol2") as? Double ?? 0) - 6), forKey: "live.vol2") } }; return trimmed(d.object(forKey: "live.vol2") as? Double ?? TRIM0, TRIM0) }() { didSet { lev(); UserDefaults.standard.set(volDB, forKey: "live.vol2") } }
  @Published var avolDB = UserDefaults.standard.object(forKey: "live.avol") as? Double ?? -3 { didSet { UserDefaults.standard.set(avolDB, forKey: "live.avol"); lev() } }   // films and Atmos; volDB = stereo
  func lev() { core.level(volDB, surround: avolDB) }
  @Published var solid = UserDefaults.standard.bool(forKey: "live.solid") { didSet { core.solid = solid; UserDefaults.standard.set(solid, forKey: "live.solid") } }
  @Published var shighsDB = UserDefaults.standard.object(forKey: "live.shighs") as? Double ?? 3 { didSet { UserDefaults.standard.set(shighsDB, forKey: "live.shighs"); key = "" } }
  @Published var away = UserDefaults.standard.double(forKey: "live.away") { didSet { UserDefaults.standard.set(away, forKey: "live.away"); key = "" } }
  @Published var stereoUp = UserDefaults.standard.object(forKey: "live.stereoUp") as? Bool ?? true { didSet { core.stereoUp = stereoUp; UserDefaults.standard.set(stereoUp, forKey: "live.stereoUp") } }
  @Published var stereoCentre = UserDefaults.standard.bool(forKey: "live.stereoCentre") { didSet { UserDefaults.standard.set(stereoCentre, forKey: "live.stereoCentre"); Engine.shared.liveCentreOff = !stereoCentre; key = "" } }   // he tuned stereo with it off
  @Published var avoices = (UserDefaults.standard.object(forKey: "live.avoices") as? Bool ?? true) { didSet { UserDefaults.standard.set(avoices, forKey: "live.avoices"); key = "" } }   // the same two for Atmos and 5.1 (Stuart 12-28, a film: "the full voice and room effect slider is needed")
  @Published var avroom = UserDefaults.standard.object(forKey: "live.avroom") as? Double ?? 0 { didSet { UserDefaults.standard.set(avroom, forKey: "live.avroom"); key = "" } }
  @Published var vroom = UserDefaults.standard.object(forKey: "live.vroom") as? Double ?? 0 { didSet { UserDefaults.standard.set(vroom, forKey: "live.vroom"); key = "" } }   // % of the room on what comes from the middle
  @Published var voices = UserDefaults.standard.object(forKey: "live.voices") as? Bool ?? true { didSet { VibeUpmix51.voicesDown = voices; UserDefaults.standard.set(voices, forKey: "live.voices"); key = "" } }
  @Published var big = UserDefaults.standard.object(forKey: "live.big") as? Bool ?? true { didSet { UserDefaults.standard.set(big, forKey: "live.big"); key = "" } }
  @Published var bassDB = UserDefaults.standard.object(forKey: "live.bass") as? Double ?? 0 { didSet { UserDefaults.standard.set(bassDB, forKey: "live.bass"); key = "" } }
  @Published var highsDB: Double = { let d = UserDefaults.standard; if !d.bool(forKey: "live.clear1") { d.set(true, forKey: "live.clear1"); d.set(3.0, forKey: "live.highs") }; return d.object(forKey: "live.highs") as? Double ?? 3 }() { didSet { UserDefaults.standard.set(highsDB, forKey: "live.highs"); key = "" } }
  @Published var sbassDB = UserDefaults.standard.object(forKey: "live.sbass") as? Double ?? 3 { didSet { UserDefaults.standard.set(sbassDB, forKey: "live.sbass"); key = "" } }
  private var last = [Int](repeating: -999, count: LCH)
  @Published var installed = CA.find(LIVE_UID) != nil
  private(set) var core = LiveCore(); private var card: AudioObjectID = 0, out: AudioObjectID = 0, pIn: AudioDeviceIOProcID?, pOut: AudioDeviceIOProcID?, tm: Timer?, ticks = 0
  private let link = VolumeLink()
  private var want: () -> String = { "" }, key = "", upKey = "", ypao: [[Float]] = []
  private let q = DispatchQueue(label: "live.bake", qos: .userInitiated)
  private var sent: Sliders?
  /** to VibeSurround when they moved; `now` = whatever they are (the sound starts from here) */
  private func mirror(_ now: Bool = false) { let s = Sliders(vol: volDB, avol: avolDB, bass: big ? bassDB : 0, highs: big ? highsDB : 0, sbass: sbassDB, shighs: shighsDB, away: away, vroom: vroom, avroom: avroom, stereoUp: stereoUp, solid: solid, voices: voices, avoices: avoices)
    if s == sent && !now { return }; let first = sent == nil; sent = s; if first && !now { return }   // opened: they came from VibeSurround
    if let j = try? JSONEncoder().encode(s) { DistributedNotificationCenter.default().postNotificationName(VS_SLIDERS, object: String(decoding: j, as: UTF8.self), userInfo: nil, deliverImmediately: true) } }
  init() { if CommandLine.arguments.contains("--tune") { Timer.scheduledTimer(withTimeInterval: 0.3, repeats: true) { [weak self] _ in self?.mirror() } }
    NotificationCenter.default.addObserver(forName: NSApplication.willTerminateNotification, object: nil, queue: .main) { [weak self] _ in if CommandLine.arguments.contains("--tune") { self?.mirror() }; self?.stop() }
    DistributedNotificationCenter.default().addObserver(forName: VS_GAME, object: nil, queue: .main) { [weak self] x in guard let self else { return }   // ★ 12-28 (Stuart: "makes no difference in upmix mode still 123ms"): Settings plays in the same mode as VibeSurround
      UserDefaults.standard.set(x.object as? String == "1", forKey: "live.game"); guard self.on, let e = self.eng else { return }; let w = self.want, c = self.card; self.moving = true; self.stop(); self.go(e, w, c); self.moving = false; if !self.on { DistributedNotificationCenter.default().postNotificationName(VS_BACK, object: nil, userInfo: nil, deliverImmediately: true) } } }
  /* ★★ 12-29 NO LOUD SECOND (Stuart: "a brief increase in volume as the audio output routes directly to the airpods for a second"): the Mac stays on our card while the
   *  sound passes between the menu bar app and Settings, both ways, and as Game mode changes. A moment of silence, never the raw sound. */
  private var menuApp: Bool { !NSRunningApplication.runningApplications(withBundleIdentifier: "net.vibesdr.vibesurround").isEmpty }
  private var moving = false   // stopping only to start again: VibeSurround must not take the card in between
  private weak var eng: Engine?
  /** outputs that can be headphones: real devices with an output, never our own card */
  static func outputs() -> [AudioObjectID] { CA.all().filter { CA.channels($0, kAudioObjectPropertyScopeOutput) >= 1 && CA.uid($0) != LIVE_UID && !CA.uid($0).hasPrefix("SteerSurround") } }
  func start(_ e: Engine, _ settings: @escaping () -> String) {
    installed = CA.find(LIVE_UID) != nil
    guard NS == 11, LAY.name == "Atmos 7.1.4" else { note = "Live input needs the Atmos 7.1.4 speaker layout"; return }
    guard let c = CA.find(LIVE_UID) else { note = "The sound card is not installed yet"; return }
    AVCaptureDevice.requestAccess(for: .audio) { ok in DispatchQueue.main.async { ok ? self.go(e, settings, c) : (self.note = "macOS is blocking the sound card. System Settings → Privacy & Security → Microphone → turn VibeSurround Settings on, then press Start again") } } }
  private var gOut: Gate?   // Core: ONE LISTENER ONLY
  private func openOut(_ o: AudioObjectID, _ k: LiveCore, _ rate: Double) -> OSStatus { Procs.again(); gOut?.open = false; let go = Gate(); gOut = go; return AudioDeviceCreateIOProcIDWithBlock(&pOut, o, nil) { _, _, _, oo, _ in
      let l = UnsafeMutableAudioBufferListPointer(oo); for b in l { if let m = b.mData { memset(m, 0, Int(b.mDataByteSize)) } }
      guard go.open, let b = l.first, let m = b.mData?.assumingMemoryBound(to: Float.self) else { return }; let ch = Int(b.mNumberChannels), n = Int(b.mDataByteSize) / 4 / max(1, ch)
      if ch >= 2 { k.pull(m, m + 1, ch, n, rate) } else if l.count > 1, let r = l[1].mData?.assumingMemoryBound(to: Float.self) { k.pull(m, r, 1, n, rate) } } }
  /** ★ 12-27 FOLLOW THE HEADPHONES (Stuart: "took the airpods off put my external ones in to test them, does the audio wanna switch over nope"): just plugged in or
   *  put on, or picked in the Sound menu → the sound moves to them; none left → stop, the Mac's speakers */
  private var known: Set<String>?
  private func follow() -> Bool { let hp = Self.outputs().filter(CA.isHeadphones), ids = Set(hp.map(CA.uid)), new = hp.first { known != nil && !known!.contains(CA.uid($0)) }; known = ids; let df = CA.defOut
    if let o = new ?? (CA.alive(out) ? nil : hp.first) ?? (df != card && df != out && CA.isHeadphones(df) ? df : nil), o != out { swap(o); return true }
    if !CA.alive(out) { stop(); note = "The headphones went away, so live input stopped"; return true }; return false }
  private func swap(_ o: AudioObjectID) { link.stop(); if let p = pOut { _ = Procs.end(out, p, gOut) }; pOut = nil; let r = CA.rate(o); CA.set(o, kAudioDevicePropertyBufferFrameSize, UInt32(LB))
    guard r > 0, openOut(o, core, r) == noErr, AudioDeviceStart(o, pOut) == noErr else { stop(); note = "Could not open \(CA.name(o))"; return }
    out = o; outRate = r; outName = CA.name(o); UserDefaults.standard.set(CA.uid(o), forKey: "live.out"); link.start(card, o, core); if CA.defOut != card { CA.defOut = card } }
  func install() { note = "Installing the sound card: enter your Mac password"; CA.installCard { ok in DispatchQueue.main.asyncAfter(deadline: .now() + 3) { self.canTell = CA.find(LIVE_UID).map { CA.canTell($0) } ?? false; self.note = ok && self.canTell ? "Sound card ready. Press Start" : "The sound card was not installed" } } }
  private func go(_ e: Engine, _ settings: @escaping () -> String, _ c: AudioObjectID) {
    guard !on else { return }; callTm?.invalidate(); callTm = nil; onCall = false
    DistributedNotificationCenter.default().postNotificationName(VS_YIELD, object: nil, userInfo: nil, deliverImmediately: true); Thread.sleep(forTimeInterval: 0.3)   // VibeSurround lets go of the card while Steer has it
    let d = CA.defOut, his = moving || !menuApp ? nil : UserDefaults(suiteName: "net.vibesdr.vibesurround")?.string(forKey: "out").flatMap(CA.find), saved = his ?? UserDefaults.standard.string(forKey: "live.out").flatMap(CA.find)
    guard let o = CA.uid(d) != LIVE_UID ? d : saved ?? Self.outputs().first else { note = "No headphones found"; if !moving { DistributedNotificationCenter.default().postNotificationName(VS_BACK, object: nil, userInfo: nil, deliverImmediately: true) }; return }
    e.paused = true; for q in e.players + [e.subPlayer, e.stereoPlayer] { q.stop() }
    canTell = CA.canTell(c); ours = 0; known = nil
    q.sync {}; Thread.sleep(forTimeInterval: 0.03); LB = UserDefaults.standard.bool(forKey: "live.game") ? 128 : 512
    card = c; out = o; want = settings; key = ""; upKey = ""; core = LiveCore(); VibeUpmix51.voicesDown = voices; core.solid = solid; core.stereoUp = stereoUp; lev(); if CommandLine.arguments.contains("--tune") { mirror(true) }; last = .init(repeating: -999, count: LCH); seen = .init(repeating: false, count: LCH); ticks = 0; rebuild(e)
    let k = core, rate = CA.rate(o); eng = e; outRate = rate; CA.set(c, kAudioDevicePropertyNominalSampleRate, Double(48000))
    for x in [c, o] { CA.set(x, kAudioDevicePropertyBufferFrameSize, UInt32(LB)) }
    if canTell { _ = teller.start(c, core.path(stereoUp ? 1 : 0) / 48 + core.holds + Double(CA.late(o)) / max(1, rate) * 1000); Thread.sleep(forTimeInterval: 0.15) }
    let a = AudioDeviceCreateIOProcIDWithBlock(&pIn, c, nil) { _, i, _, oo, _ in
      for b in UnsafeMutableAudioBufferListPointer(oo) { if let m = b.mData { memset(m, 0, Int(b.mDataByteSize)) } }
      let l = UnsafeMutableAudioBufferListPointer(UnsafeMutablePointer(mutating: i)); guard let b = l.first, let m = b.mData, b.mNumberChannels > 0 else { return }
      let ch = Int(b.mNumberChannels); k.feed(m.assumingMemoryBound(to: Float.self), ch, Int(b.mDataByteSize) / 4 / ch) }
    let b = openOut(o, k, rate)
    guard a == noErr, b == noErr, rate > 0, AudioDeviceStart(o, pOut) == noErr, AudioDeviceStart(c, pIn) == noErr else { on = true; stop(); note = "Could not start the sound card (\(a), \(b))"; return }
    link.start(c, o, core); UserDefaults.standard.set(CA.uid(o), forKey: "live.out"); outName = CA.name(o); on = true; note = "Waiting for sound: play something in Apple Music or any player"
    if CA.uid(CA.defOut) != LIVE_UID { CA.defOut = c }
    tm = Timer.scheduledTimer(withTimeInterval: 0.1, repeats: true) { [weak self, weak e] _ in guard let self, let e else { return }; self.tick(e) }; RunLoop.main.add(tm!, forMode: .common) }   // .common: it goes on while a slider is held
  /** the last n samples of a channel, as heard about now (the path is ~70 ms behind) */
  func recent(_ c: Int, _ n: Int) -> [Float] { let k = core, p = k.seenPos - 3300 - n; guard p >= 0 else { return [Float](repeating: 0, count: n) }; return (0..<n).map { k.seenRing[c * 32768 + ((p + $0) & 32767)] } }
  /** test: a 12-channel file into the panel, no devices, no sound */
  func fake(_ path: String, _ e: Engine, _ st: @escaping () -> String) { want = st; guard let f = try? AVAudioFile(forReading: URL(fileURLWithPath: path)), let b = AVAudioPCMBuffer(pcmFormat: f.processingFormat, frameCapacity: AVAudioFrameCount(f.length)), (try? f.read(into: b)) != nil, let d = b.floatChannelData else { return }
    core.level(volDB); if let s = e.liveSpectra() { core.set(s, e.liveSpectra(stereo: true), LiveUp(upFeeds(e.heightDecor))) }; on = true; outName = "test"; let ch = Int(b.format.channelCount), n = Int(b.frameLength); var i = 0, x = [Float](repeating: 0, count: 1600 * ch)
    Timer.scheduledTimer(withTimeInterval: 1 / 30.0, repeats: true) { [self] _ in withExtendedLifetime(b) {}; for j in 0..<1600 { for c in 0..<ch { x[j * ch + c] = d[c][(i + j) % n] } }; core.feed(x, ch, 1600); i += 1600; ticks += 1; var t = [Float](repeating: 0, count: 3200); t.withUnsafeMutableBufferPointer { core.pull($0.baseAddress!, $0.baseAddress! + 1, 2, 1600, 48000) }; if ticks % 3 == 0 { readOut(e) }; if ticks % 15 == 0 { rebuild(e) }
      if ticks % 3 == 0 { for c in 0..<LCH { let p = core.inPk[c]; core.inPk[c] = 0; levels[c] = max(p, levels[c] * 0.8); seen[c] = true } } } }
  /* ★★ 12-27 THE PICTURE IN STEP (Stuart: "if we can report the delay properly for better sync"): the card says how late the sound is really heard —
   *  our own path (measured with clicks: 872 frames for a surround source, 2936 upmixed, 512 as it is) + what is queued + the headphones' own — so a
   *  player holds its picture back as it does for Bluetooth. Told again only when it moves by over 15 ms. */
  static let PATH = [872.0, 2936.0, 512.0]
  private(set) var ours = 0.0; private var teller = Teller(); var told: Double { teller.told }; @Published var canTell = CA.find(LIVE_UID).map { CA.canTell($0) } ?? true
  private func tellDelay() { let rt = CA.rate(out); guard rt > 0 else { return }
    ours = (core.path(core.mode) + core.solidLate + core.fillMs * 48) / 48; let all = (core.path(core.mode) + core.solidLate) / 48 + core.holds + Double(CA.late(out)) / rt * 1000
    if canTell { _ = teller.quiet(card, all, core.quiet) } }
  /* ★★ 12-29 1.34 CALLS WITH SETTINGS OPEN (Stuart: "does the audio and microphone correctly route directly through the airpods?"): the menu bar app steps aside when the headphones' own
   *  microphone is in use; nothing did while Settings had the sound. The Mac goes straight to them, and 2 s after the microphone is let go the room is back. The same start again when
   *  the headphones change their rate (a call takes them to 24 kHz and back). */
  private(set) var onCall = false; private var callTm: Timer?, outRate = 0.0
  private func call(_ o: AudioObjectID) -> Bool { let u = CA.uid(o); guard u.hasSuffix(":output"), let m = CA.find(String(u.dropLast(7)) + ":input") else { return false }
    return (CA.get(m, kAudioDevicePropertyDeviceIsRunningSomewhere, UInt32(0)) ?? 0) != 0 }
  private func again() { guard let e = eng else { return }; let w = want, c = card; moving = true; stop(); go(e, w, c); moving = false; if !on { DistributedNotificationCenter.default().postNotificationName(VS_BACK, object: nil, userInfo: nil, deliverImmediately: true) } }
  private func aside() { guard let e = eng else { return }; let w = want, c = card, o = out; var free = 0; moving = true; stop(); moving = false; onCall = true; CA.defOut = o; note = "On a call: straight to \(outName). The room comes back when it ends"
    callTm = Timer.scheduledTimer(withTimeInterval: 0.5, repeats: true) { [weak self] t in guard let self, self.onCall else { t.invalidate(); return }
      free = CA.alive(o) && self.call(o) ? 0 : free + 1; if free >= 4 { t.invalidate(); self.onCall = false; self.go(e, w, c); if !self.on { DistributedNotificationCenter.default().postNotificationName(VS_BACK, object: nil, userInfo: nil, deliverImmediately: true) } } }
    RunLoop.main.add(callTm!, forMode: .common) }
  private func readOut(_ e: Engine) { core.foldC = e.liveCentreOff ?? e.centreOff; var v = room; for c in 0..<LCH { v[c] = max(core.roomPk[c], v[c] * 0.8); core.roomPk[c] = 0 }; room = v
    ears = (0..<2).map { let p = core.outPk[$0]; core.outPk[$0] = 0; return max(p, ears[$0] * 0.8) }
    core.peakReset(); cut = core.over; over10 = max(over10, cut) }
  private var over10: Float = 0
  private func tick(_ e: Engine) { ticks += 1; readOut(e); var v = levels
    for c in 0..<LCH { let p = core.inPk[c]; core.inPk[c] = 0; v[c] = max(p, v[c] * 0.8); if p > 0.0003 { last[c] = ticks }; let now = ticks - last[c] < 80; if seen[c] != now { seen[c] = now } }; levels = v   // heard in the last 8 s
    if ticks % 5 == 0 { rebuild(e) }
    if ticks % 10 == 0 { tellDelay(); _ = link.check()   // as the menu bar app does (12-29: Settings never did)
      if call(out) { aside(); return }; if CA.alive(out), CA.rate(out) != outRate { again(); return }
      if ProcessInfo.processInfo.environment["STEER_LIVE"] != nil, ticks % 20 == 0 { FileHandle.standardError.write(Data(String(format: "LIVE block %d, card %u out %u, held %.1f ms, engine %.1f ms, told %.0f, dry %d, jumps %d, %@\n", LB, CA.get(card, kAudioDevicePropertyBufferFrameSize, UInt32(0)) ?? 0, CA.get(out, kAudioDevicePropertyBufferFrameSize, UInt32(0)) ?? 0, core.fillMs, core.path(core.mode) / 48, told, core.dry, core.jumps, outName).utf8)) }
      if follow() { return }
      let n = seen.filter { $0 }.count
      if CA.uid(CA.defOut) != LIVE_UID { note = "The Mac is playing to \(CA.name(CA.defOut)), not VibeSurround. Press Stop, then Start" }
      else if n > 0 { note = core.mode == 1 ? "STEREO, upmixed to your 7.1.4 room" : core.mode == 2 ? "STEREO, left as it is" : (seen[8] || seen[9] || seen[10] || seen[11]) ? "REAL HEIGHTS: the top channels are carrying sound" : seen[6] || seen[7] ? "7.1: nothing in the tops" : "5.1: nothing in the rears or tops"
        note += told > 0 ? String(format: " · %.0f ms behind with the headphones, video told", told) : String(format: " · %.0f ms behind, plus the headphones", ours); let g = over10; over10 = 0; if g > 0.1 { note += String(format: " · TOO LOUD: Trim down %.0f", g.rounded(.up)) }; if core.dry + core.jumps > 1 { note += " · \(core.dry + core.jumps - 1) gaps" } } } }
  /** the room follows Steer's settings while it plays */
  private func rebuild(_ e: Engine) { let t0 = Date(); defer { if ProcessInfo.processInfo.environment["STEER_POKE"] != nil, t0.timeIntervalSinceNow < -0.002, let s = core.now { var a: Float = 0; vDSP_svemg(s.r, 1, &a, vDSP_Length(LCH * 2 * LiveSpectra.P * LB)); print(String(format: "rebuild %.0f ms, was playing: filters %.4f tail %.4f fb %.3f ex %d room %@", -t0.timeIntervalSinceNow * 1000, a, s.tail?.g ?? -1, s.tail?.fb[0] ?? 0, s.tail?.ex.count ?? 0, room.map { String(format: "%.0f", 20 * log10(max($0, 1e-4))) }.joined(separator: " "))); fflush(stdout) } }
    if e.ypaoBusy { return }; let t = want() + " \(e.p.version) \(e.centreOff) \(e.lfeOn)"; guard t != key || e.ypaoFIR != ypao else { return }; key = t; ypao = e.ypaoFIR
    guard let s = e.liveSpectra() else { note = "Turn Speaker EQ off for live input"; return }
    let k = "\(shortScramble) \(e.heightDecor)"; core.set(s, e.liveSpectra(stereo: true), k == upKey ? nil : LiveUp(upFeeds(e.heightDecor))); upKey = k }
  func stop() { guard on else { return }; link.stop(); tm?.invalidate(); tm = nil
    teller = Teller()
    if let p = pIn { _ = Procs.end(card, p, nil) }; if let p = pOut { _ = Procs.end(out, p, gOut) }; pIn = nil; pOut = nil
    if !(CA.alive(out) && (moving || menuApp)), CA.uid(CA.defOut) == LIVE_UID, let o = CA.alive(out) ? out : Self.outputs().first(where: CA.isHeadphones) ?? CA.speakers() { CA.defOut = o }   // the Mac's sound back to the headphones
    if !moving { DistributedNotificationCenter.default().postNotificationName(VS_BACK, object: nil, userInfo: nil, deliverImmediately: true) }
    on = false; levels = .init(repeating: 0, count: LCH); room = levels; ears = [0, 0]; cut = 0; note = "Stopped. The Mac's sound is back on \(outName)" }
}

/** what "Bigger" adds now (0, 0 = as tuned); a test can set it */
var liveBig: (bass: Double, highs: Double) { if let q = ProcessInfo.processInfo.environment["STEER_LIVEBIG"] { let v = q.split(separator: ",").compactMap { Double($0) }; return v.count == 2 ? (v[0], v[1]) : (0, 0) }
  let d = UserDefaults.standard; return d.object(forKey: "live.big") as? Bool ?? true ? (d.object(forKey: "live.bass") as? Double ?? 0, d.object(forKey: "live.highs") as? Double ?? 3) : (0, 0) }
/** ★ 12-27 stereo's own bass (Stuart: "Apples has more bass but ours sounds super wide and room filling") */
var liveStereoBass: Double { if let q = ProcessInfo.processInfo.environment["STEER_LIVESBASS"] { return Double(q) ?? 0 }; return UserDefaults.standard.object(forKey: "live.sbass") as? Double ?? 3 }
/** the eleven speakers' feeds, as this layout spreads them */
func upFeeds(_ decor: Bool) -> [UpFeed] { let a = shareSets(), h = heightSets(); var k = -1
  return LAY.spk.enumerated().map { i, d in if d.isH { k += 1 }
    return UpFeed(feed: UPCH[max(0, d.feed)], g: sqrtf(d.share) / 0.447, dev: i < 3 ? i : i + 1, ap: (d.decor > 0 ? a[d.decor] : []) + (d.isH && decor ? h[k % h.count] : [])) } }   // /0.447: the filters' trim is a surround mix's
extension Engine {
  /** the room as it is now, for VibeSurround */
  func roomFile(_ about: String) -> RoomFile? { let L = Live.shared, was = centreOff; defer { LiveSpectra.keep = nil; centreOff = was }
    func side(_ st: Bool) -> RoomFile.Side? { centreOff = st ? was : false; LiveSpectra.keep = []   // a surround source's own centre speaker is always on, as live
      guard let s = liveSpectra(stereo: st, flat: true), let k = LiveSpectra.keep, k.count >= LCH * 2 else { return nil }
      return .init(fir: Array(k.joined()).withUnsafeBufferPointer { Data(buffer: $0) }, tail: s.tail, lv: s.lv) }
    guard let a = side(false), let b = side(true) else { return nil }
    return RoomFile(made: Date(), about: about, sur: a, st: b, up: upFeeds(heightDecor), foldC: liveCentreOff ?? was, steady: VibeUpmix51.steadyHeights, strict: VibeUpmix51.heightStrict,
                    spread: VibeUpmix51.spreadMax, spreadH: VibeUpmix51.spreadMaxH, doubled: VibeUpmix51.doubled, vol: L.volDB, stereoUp: L.stereoUp, big: L.big, bass: L.bassDB, highs: L.highsDB, sbass: L.sbassDB, solid: L.solid, away: L.away, room: LiveSpectra.room, shighs: L.shighsDB, voices: L.voices, vroom: L.vroom, avoices: L.avoices, avroom: L.avroom, avol: L.avolDB) }
  func liveSpectra(stereo: Bool = false, flat: Bool = false) -> LiveSpectra? { guard NS == 11, !toneOn, !eqOn else { return nil }
    let fold = stereo ? liveCentreOff ?? centreOff : centreOff
    liveBake = nil; swapLocked { let c = self.centreOff; self.centreOff = fold; self.bake2(to: "", NF: 2048); self.centreOff = c }; guard let b = liveBake else { return nil }
    let bass = flat ? 0 : stereo ? liveStereoBass : liveBig.bass, highs = flat ? 0 : stereo ? UserDefaults.standard.object(forKey: "live.shighs") as? Double ?? 3 : liveBig.highs, cl = !flat && !stereo && (UserDefaults.standard.object(forKey: "live.big") as? Bool ?? true), P = p
    let make = { (b: (fir: [Float], subW: [Float], subDelay: Int, ex: [Float])) in LiveSpectra.paths(fir: b.fir, nf: 2048, subW: b.subW, subDelay: b.subDelay, ex: b.ex, managed: self.managed, xover: self.xoverHz, lfe: self.lfeOn, bass: bass, highs: highs, clear: cl) }
    var all = make(b); if !stereo, let m = betweenBake() { let q = make(m); for c in [0, 1, 4, 5, 8, 9] { all += [q[c * 2], q[c * 2 + 1]] } }
    LiveSpectra.room = [P.W, P.D, P.H, P.seatBack, P.seatLeft, P.earY]; if LiveSpectra.keep != nil { LiveSpectra.keep = all }; if stereo && !flat { all = all.map { LiveSpectra.clearUp($0) }; if UserDefaults.standard.object(forKey: "live.voices") as? Bool ?? true { let q = LiveSpectra.paths(fir: b.fir, nf: 2048, subW: b.subW, subDelay: b.subDelay, ex: b.ex, managed: managed, xover: xoverHz, lfe: lfeOn); all = LiveSpectra.voice(all, [LiveSpectra.clearUp(q[4]), LiveSpectra.clearUp(q[5])], room: (UserDefaults.standard.object(forKey: "live.vroom") as? Double ?? 0) / 100) } }; all = LiveSpectra.away(flat ? (all, []) : LiveSpectra.phantoms(all) { x in LiveSpectra.shelf(LiveSpectra.shelf(cl ? LiveSpectra.clear(x) : x, 100, bass, high: false), 2400, highs, high: true) }, flat ? 0 : UserDefaults.standard.double(forKey: "live.away"))
    if !stereo && !flat { let ev = (UserDefaults.standard.object(forKey: "live.avoices") as? Bool ?? true), vr = (UserDefaults.standard.object(forKey: "live.avroom") as? Double ?? 0) / 100
      if ev || vr < 1 { var pl = [all[4], all[5]]; if ev { let q = LiveSpectra.paths(fir: b.fir, nf: 2048, subW: b.subW, subDelay: b.subDelay, ex: b.ex, managed: managed, xover: xoverHz, lfe: lfeOn, clear: cl); pl = [q[4], q[5]] }; all = LiveSpectra.voice(all, pl, room: vr, even: ev) } }
    let s = LiveSpectra(all)
    let g = P.tailOn && P.roomOn ? tailScale * powf(10, P.tailDB / 20) * P.gOurs : 0, sp = { (c: Int) in P.gain[c < 3 ? c : c - 1] }
    s.lv = (0..<LCH).map { $0 == 3 ? P.subGain : sp($0) }
    var ex = Array(b.ex.prefix(LiveTail.XN)); ex = LiveSpectra.shelf(LiveSpectra.shelf(ex + [Float](repeating: 0, count: max(0, min(512, LiveTail.XN - ex.count))), 100, bass, high: false), 2400, highs, high: true)
    if cl { ex = LiveSpectra.clear(ex) }
    let top = ex.map(abs).max() ?? 0; while ex.count > 1, abs(ex.last!) < top * 1e-4 { ex.removeLast() }
    let w = 2 * Double.pi * xoverHz / 48000, al = sin(w) / (2 * 0.70710678), co = cos(w), a0 = 1 + al
    s.tail = TailSet(ex: ex, hp: managed ? [(1 + co) / 2 / a0, -(1 + co) / a0, -2 * co / a0, (1 - al) / a0] : [], len: fdnLen, fb: fdnG, pre: preLen, g: g, gain: (0..<LCH).map { $0 == 3 ? 0 : 0.447 * ($0 == 2 && fold ? 0.7071 * (P.gain[0] + P.gain[1]) : sp($0)) } + (s.n == TCH ? SOLID_PAIRS.map { 0.447 * 0.5 * (sp($0.a) + sp($0.b)) } : [])); return s }
  /** ★ 12-27 the six speakers BETWEEN (Solid.swift): the same bake with the fronts, sides and front tops moved half way to their neighbours behind */
  private func betweenBake() -> (fir: [Float], subW: [Float], subDelay: Int, ex: [Float])? { liveBake = nil; var lev: Float = 1
    swapLocked { let was = (pos: p.pos, gain: p.gain, delay: p.delay), md = p.meanD(); for (a, b) in [(0, 3), (1, 4), (3, 5), (4, 6), (7, 9), (8, 10)] { let x = was.pos[a], y = was.pos[b], dx = max(0.3, sqrt(x.x * x.x + x.y * x.y + x.z * x.z)), dy = max(0.3, sqrt(y.x * y.x + y.y * y.y + y.z * y.z))
        let v = P3(x: x.x / dx + y.x / dy, y: x.y / dx + y.y / dy, z: x.z / dx + y.z / dy), l = max(1e-3, sqrt(v.x * v.x + v.y * v.y + v.z * v.z)), d = 0.5 * (dx + dy)
        p.pos[a] = P3(x: v.x / l * d, y: v.y / l * d, z: v.z / l * d); p.gain[a] = sqrt(was.gain[a] * was.gain[b]); p.delay[a] = (was.delay[a] + was.delay[b]) / 2 }
      lev = p.calibrated ? p.meanD() / md : 1; self.bake2(to: "", NF: 2048); p.pos = was.pos; p.gain = was.gain; p.delay = was.delay; makeTaps() }
    guard var b = liveBake else { return nil }; for i in 0..<b.fir.count { b.fir[i] *= lev }; for i in 0..<b.subW.count { b.subW[i] *= lev }; return b }

  /** ★ 12-27 THE ROOM FOR WINDOWS GAMES (Stuart: "replace dolby access with it"): each 7.1 speaker's whole path as one filter per ear (HeSuVi / Equalizer APO),
   *  raw floats, 14 × n: L R C Ls Rs Lb Rb, each left ear then right. The room tail inside, the centre kept out of it (voices dry). */
  func roomOut(_ path: String) { let env = ProcessInfo.processInfo.environment; centreOff = false; liveCentreOff = nil; let v = env["STEER_ROOMTAIL"]?.split(separator: ",").compactMap { Float($0) } ?? []
    p.tailOn = v.count == 2; if v.count == 2 { p.tailDB = v[0]; p.rt60 = v[1]; p.autoRT = false }
    LiveSpectra.keep = []; guard let s = liveSpectra(), let h = LiveSpectra.keep, h.count == 24 else { print("no room"); return }
    let n = v.count == 2 ? 24576 : 4096, dev = [0, 1, 2, 4, 5, 6, 7]; var out = [Float]()
    for c in dev { var e = [h[c * 2] + [Float](repeating: 0, count: n - 4096), h[c * 2 + 1] + [Float](repeating: 0, count: n - 4096)]
      if var t = s.tail, t.g != 0 { t.gain[2] = 0; let q = LiveTail(), z = buf(LCH * LB); _ = q.block(z, LB, t)
        for b in 0..<n / LB { z[c * LB] = b == 0 ? 1 : 0; _ = q.block(z, LB, t); for k in 0..<LB { e[0][b * LB + k] += q.out[k]; e[1][b * LB + k] += q.out[LB + k] } }; z.deallocate() }
      out += e[0]; out += e[1]
      // the same speaker through the live engine itself
      let k = LiveCore(), a: Float = 0.01; k.set(s); k.level(-10.4); var x = [Float](repeating: 0, count: LCH * LB), l = [Float](repeating: 0, count: LB), r = l, E = [0.0, 0.0]; let bs = n / LB + 30
      for b in 0..<bs { for i in 0..<x.count { x[i] = 0 }; x[c] = b == 8 ? a : 0; x[LCH * 300 + 11] = 2e-5; k.feed(x, LCH, LB); k.pull(&l, &r, 1, LB, 48000); for i in 0..<LB { E[0] += Double(l[i] * l[i]); E[1] += Double(r[i] * r[i]) } }
      let f = e.map { $0.reduce(0.0) { $0 + Double($1 * $1) } }; print(String(format: "%@  file L %.1f R %.1f dB · live L %.1f R %.1f dB · first peak %.1f ms", LIVE_NAMES[c], 10 * log10(f[0]), 10 * log10(f[1]), 10 * log10(E[0] / Double(a * a)), 10 * log10(E[1] / Double(a * a)), Double(e[0].enumerated().max { abs($0.1) < abs($1.1) }!.0) / 48)) }
    try? out.withUnsafeBufferPointer { Data(buffer: $0) }.write(to: URL(fileURLWithPath: path)); print("tail", s.tail?.g ?? 0, "sub", p.subGain, "bigger", liveBig, "ypao", ypaoEQ, "ok"); fflush(stdout) }
  /** test: a 12-channel file (device order) through the live path → a stereo WAV; then the two-clock resampler against a sine */
  func liveTest(_ inp: String, _ out: String) { if let o = ProcessInfo.processInfo.environment["STEER_ALSOROOM"], let f = roomFile("test") { try? f.write(URL(fileURLWithPath: o)) }
    guard let s = liveSpectra(), let f = try? AVAudioFile(forReading: URL(fileURLWithPath: inp)), let b = AVAudioPCMBuffer(pcmFormat: f.processingFormat, frameCapacity: AVAudioFrameCount(f.length)), (try? f.read(into: b)) != nil, let d = b.floatChannelData else { print("live test: no filters or file"); return }
    let n = Int(b.frameLength), ch = Int(b.format.channelCount), k = LiveCore(), rate = Double(ProcessInfo.processInfo.environment["STEER_LIVERATE"] ?? "") ?? 48000; k.set(s, liveSpectra(stereo: true), LiveUp(upFeeds(heightDecor))); k.stereoUp = ProcessInfo.processInfo.environment["STEER_LIVEDRY"] == nil; if let q = ProcessInfo.processInfo.environment["STEER_LIVEVOL"], let d = Double(q) { k.level(d) }; k.still = ProcessInfo.processInfo.environment["STEER_LIVESTILL"] != nil
    let ob = AVAudioPCMBuffer(pcmFormat: AVAudioFormat(standardFormatWithSampleRate: 48000, channels: 2)!, frameCapacity: AVAudioFrameCount(Double(n) * 1.1))!, o = ob.floatChannelData!
    var x = [Float](repeating: 0, count: 512 * ch), i = 0, w = 0, due = 0.0, tm = 0.0; let t0 = Date()
    while i + 512 <= n { for j in 0..<512 { for c in 0..<ch { x[j * ch + c] = d[c][i + j] } }; k.feed(x, ch, 512); i += 512; due += 512 * rate / 48000
      while due >= 480 { k.pull(o[0] + w, o[1] + w, 1, 480, 48000); w += 480; due -= 480 } }   // the headphones' clock runs `rate`/48000 fast, but says 48000
    tm = Date().timeIntervalSince(t0); ob.frameLength = AVAudioFrameCount(w)
    if let g = try? AVAudioFile(forWriting: URL(fileURLWithPath: out), settings: [AVFormatIDKey: kAudioFormatLinearPCM, AVSampleRateKey: 48000, AVNumberOfChannelsKey: 2, AVLinearPCMBitDepthKey: 32, AVLinearPCMIsFloatKey: true]) { try? g.write(from: ob) }
    print(String(format: "live test: %.1f s took %.3f s (%.2f %% of a core), gaps %d, jumps %d, buffer %.1f ms", Double(n) / 48000, tm, tm / (Double(n) / 48000) * 100, k.dry, k.jumps, k.fillMs)) }
}

struct LiveView: View { @ObservedObject var v = Live.shared; let e: Engine; let settings: () -> String; let pos: [P3]
  func side(_ a: String, _ b: String) -> some View { VStack(alignment: .leading, spacing: 2) { Text(a).bold(); Text(b).font(.callout).foregroundStyle(.secondary) }.frame(width: 100, alignment: .leading) }
  func bar(_ x: Float, _ col: Color, _ name: String, _ lit: Bool, _ w: CGFloat = 26) -> some View { VStack(spacing: 3) {
    ZStack(alignment: .bottom) { RoundedRectangle(cornerRadius: 3).fill(.gray.opacity(0.25)); RoundedRectangle(cornerRadius: 3).fill(col).frame(height: 60 * CGFloat(max(0, min(1, (20 * log10(max(x, 1e-6)) + 60) / 60)))) }.frame(width: w, height: 60)
    Text(name).font(.callout).lineLimit(1).fixedSize().foregroundStyle(lit ? .primary : .secondary) }.frame(width: w) }
  var body: some View { HStack(alignment: .top, spacing: 24) { VStack(alignment: .leading, spacing: 10) {
    HStack { Text("Live input").font(.title3).bold()
      if v.installed { Button(v.on ? "Stop" : "Start") { v.on ? v.stop() : v.start(e, settings) }.controlSize(.large)
        Button("Send to VibeSurround") { if e.ypaoBusy { v.note = "Wait for YPAO to finish, then send"; return }
          guard let f = e.roomFile(settings()) else { v.note = "Turn Speaker EQ off, then send"; return }
          do { try f.write(RoomFile.url); DistributedNotificationCenter.default().postNotificationName(VS_ROOM, object: nil, userInfo: nil, deliverImmediately: true); v.note = "Sent: VibeSurround now has this room and these sliders" } catch { v.note = "Could not send it: \(error.localizedDescription)" } }
        if v.on { Text("Mac → VibeSurround → your room → \(v.outName)") }
        else if !v.canTell { Button("Update the sound card (video in step)…") { v.install() } } }
      else { Button("Install the sound card…") { v.install() }
        Button("I've installed it") { v.installed = CA.find(LIVE_UID) != nil; v.note = v.installed ? "Found it. Press Start" : "Not there yet. If the installer has finished, restart the Mac" } } }
    HStack(alignment: .bottom, spacing: 8) { side("In", "from the Mac"); ForEach(0..<(v.core.mode == 0 ? LCH : 2), id: \.self) { c in bar(v.levels[c], c >= 8 ? .orange : .green, LIVE_NAMES[c], v.seen[c]) } }
    HStack(alignment: .bottom, spacing: 8) { side("Room", "your speakers"); ForEach(0..<LCH, id: \.self) { c in bar(v.room[c], c >= 8 ? .orange : c == 3 ? .purple : .green, c == 3 ? "Sub" : LIVE_NAMES[c], v.room[c] > 0.0003) }
      Divider().frame(height: 60); ForEach(0..<2, id: \.self) { c in bar(v.ears[c], v.cut > 0.1 ? .red : .blue, c == 0 ? "L ear" : "R ear", v.ears[c] > 0.0003, 34) }
      Text(v.cut > 0.1 ? String(format: "too loud:\ntrim %.0f dB", v.cut.rounded(.up)) : "clean").font(.callout).foregroundStyle(v.cut > 0.1 ? Color.red : .secondary).frame(width: 60, alignment: .leading) }
    HStack { if v.stereoUp { Text("Trim, stereo"); Slider(value: Binding(get: { v.volDB - TRIM0 }, set: { v.volDB = $0 + TRIM0 }), in: TRIMS, step: 1).labelsHidden().frame(width: 220); Text(String(format: "%+.0f dB", v.volDB - TRIM0)).monospacedDigit().frame(width: 52, alignment: .trailing) }
      Text("Trim, films and Atmos"); Slider(value: $v.avolDB, in: TRIMS, step: 1).labelsHidden().frame(width: 220); Text(String(format: "%+.0f dB", v.avolDB)).monospacedDigit().frame(width: 52, alignment: .trailing) }
    HStack { Text("Atmos, 5.1:"); Text("Bass"); Slider(value: $v.bassDB, in: 0...8, step: 0.5).labelsHidden().frame(width: 130); Text(String(format: "%+.1f", v.bassDB)).monospacedDigit(); Text("Highs"); Slider(value: $v.highsDB, in: 0...8, step: 0.5).labelsHidden().frame(width: 130); Text(String(format: "%+.1f", v.highsDB)).monospacedDigit() }
    HStack { Toggle("Natural voices", isOn: $v.avoices); Text("Room on voices"); Slider(value: $v.avroom, in: 0...100, step: 10).labelsHidden().frame(width: 200); Text(String(format: "%.0f %%", v.avroom)).monospacedDigit(); Text("the centre speaker: film dialogue").font(.callout).foregroundStyle(.secondary) }
    HStack { Text("Stereo"); Picker("", selection: $v.stereoUp) { Text("7.1.4 upmix").tag(true); Text("As it is").tag(false) }.pickerStyle(.segmented).labelsHidden().frame(width: 260); if v.stereoUp { Toggle("Centre speaker", isOn: $v.stereoCentre); Toggle("Natural voices", isOn: $v.voices) } else { Text("the original, untouched").font(.callout).foregroundStyle(.secondary) } }
    HStack { Toggle("Solid positions", isOn: $v.solid); Text("Atmos and 5.1: a sound mixed over several speakers down one side comes from one spot").font(.callout).foregroundStyle(.secondary) }
    if v.solid { HStack { Text("Distance"); Slider(value: $v.away, in: 0...18, step: 1).labelsHidden().frame(width: 200); Text(String(format: "%.0f", v.away)).monospacedDigit(); Text("how far away those sounds are").font(.callout).foregroundStyle(.secondary) } }
    if v.stereoUp { HStack { Text("Stereo bass"); Slider(value: $v.sbassDB, in: 0...8, step: 0.5).labelsHidden().frame(width: 260); Text(String(format: "%+.1f", v.sbassDB)).monospacedDigit(); Text("Highs"); Slider(value: $v.shighsDB, in: 0...8, step: 0.5).labelsHidden().frame(width: 130); Text(String(format: "%+.1f", v.shighsDB)).monospacedDigit() } }
    if v.stereoUp && v.voices { HStack { Text("Room on voices"); Slider(value: $v.vroom, in: 0...100, step: 10).labelsHidden().frame(width: 200); Text(String(format: "%.0f %%", v.vroom)).monospacedDigit(); Text("the echo round speech and lead vocals").font(.callout).foregroundStyle(.secondary) } }
    if v.on && v.note.hasPrefix("STEREO") { Text("An Atmos album showing as stereo? Music → Settings → Playback → Dolby Atmos → Automatic").foregroundStyle(.secondary) }
    if !v.note.isEmpty { Text(v.note).frame(maxWidth: 560, alignment: .leading).fixedSize(horizontal: false, vertical: true) } }
    if v.on { RoomView(pos: pos).frame(width: 640, height: 330) } }
    .padding(12).background(RoundedRectangle(cornerRadius: 8).fill(.gray.opacity(0.12)))
    .onAppear { if let f = ProcessInfo.processInfo.environment["STEER_LIVEFAKE"] { DispatchQueue.main.asyncAfter(deadline: .now() + 1.5) { v.fake(f, e, settings) } } }
    .onReceive(e.$loads.dropFirst()) { _ in if v.on { v.stop(); v.note = "Live input stopped: a file was opened" } } } }
/* ★★★ 12-27 HIS OWN LOUNGE (Stuart: "to make up for the lack of sides my sound system is using the heights and everything"; "front left about 6 meters apart… 4.5m away,
 * centre… on the chimny about 4m, height speakers on the side walls angled down approx 60deg about a meter forward of the seating position, rears approx 1m above my head on the
 * rear wall, left opposite the front left, rear right only about 50cm right of the listening position… all BMR"). A 5.1.2 receiver has no side speakers: what the 7.1.4 puts there
 * is shared between his fronts and rears, the four tops go to his two. Folded into the filters, so the player needs nothing new. GUESSED: 0.7 m to the rear wall, room 6.4 m wide,
 * heights 1.3 m above the ear. */
extension Engine {
  func loungeRoom(_ done: @escaping (RoomFile?, RoomFile?) -> Void) { let ear: Float = 1.0
    swapLocked { p.W = 6.4; p.D = 5.2; p.H = 2.5; p.seatBack = 0.7; p.seatLeft = 3.2; p.earY = ear
      p.pos = [P3(x: -3, y: 0, z: 4.35), P3(x: 3, y: 0, z: 4.35), P3(x: 0, y: 0, z: 4), P3(x: -2, y: 0, z: 0), P3(x: 2, y: 0, z: 0), P3(x: -3, y: 1, z: -0.6), P3(x: 0.5, y: 1, z: -0.6),
               P3(x: -3.1, y: 1.3, z: 1), P3(x: 3.1, y: 1.3, z: 1), P3(x: -3.1, y: 1.3, z: 1), P3(x: 3.1, y: 1.3, z: 1)]
      for s in 7..<11 { p.aimAuto[s] = false; p.aimAcross[s] = true; p.aimDown[s] = 60 }
      p.gain = [Float](repeating: 1, count: NS); let r = p.pos.map { sqrt($0.x * $0.x + $0.y * $0.y + $0.z * $0.z) }, far = r.max()!; p.delay = r.map { Int(((far - $0) / 343 * 48000).rounded()) }; p.version += 1; makeTaps() }
    virtualYPAO { lv, _, cv in print("lounge levels", zip(SPK, lv).map { "\($0) \($1)" }.joined(separator: " "))
      self.p.gain = lv.map { powf(10, $0 / 20) }; self.p.version += 1; if cv.count == NS { self.setYPAOCurves(cv); self.ypaoEQ = true }
      guard var f = self.roomFile("Stuart's lounge, 5.1.2") else { done(nil, nil); return }
      self.swapLocked { self.p.roomOn = false; self.p.version += 1; self.makeTaps() }; var dry = self.roomFile("the same without its walls")
      func fold(_ d: RoomFile.Side) -> RoomFile.Side { var o = d; let n = LNF, x = d.fir.withUnsafeBytes { Array($0.bindMemory(to: Float.self)) }; var y = [Float](repeating: 0, count: LCH * 2 * n), q = 0.7071 as Float
        let m: [[(Int, Float)]] = [[(0, 1)], [(1, 1)], [(2, 1)], [(3, 1)], [(0, q), (6, q)], [(1, q), (7, q)], [(6, 1)], [(7, 1)], [(8, 0.8)], [(9, 0.8)], [(8, 0.8)], [(9, 0.8)]]
        for c in 0..<LCH { for (s, g) in m[c] { for i in 0..<2 * n { y[c * 2 * n + i] += g * x[s * 2 * n + i] } } }; q = 0
        o.fir = y.withUnsafeBufferPointer { Data(buffer: $0) }; o.tail = nil; return o }
      f.sur = fold(f.sur); f.st = fold(f.st); if let d = dry { dry!.sur = fold(d.sur); dry!.st = fold(d.st) }; done(f, dry) } }
}
