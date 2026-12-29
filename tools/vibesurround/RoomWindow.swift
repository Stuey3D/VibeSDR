/* ★★ 12-29 THE ROOM PICTURE ON ITS OWN (Stuart: "can we make this bit a MacOS widget so I dont have to have the full settings open to see it"): a real widget is redrawn a few times an
 * hour, so this is a small window that looks like one. The figures are Steer's viz() (20 bands, whole room + a ring each for the surrounds and heights); drawn with layers the graphics
 * chip moves, nothing repainted, asleep when nothing plays or it is covered. The dots wait for the headphones' delay: they show what is HEARD now. */
import SwiftUI
import AppKit
import Accelerate
import Combine
import AVFoundation

/** where the speakers of a room file are, from its own description */
struct RoomPlace { struct S { var name: String, x: CGFloat, y: CGFloat, z: CGFloat, g2: Float; var top: Bool { name.count == 3 } }
  var s: [S], sub2: Float
  static let std: [(String, Double, Double, Double, Double)] = [("L", -2.13, 0, 2.15, 0), ("R", 2.13, 0, 2.15, 0), ("C", 0, 0, 3, 0.5), ("Ls", -2, 0, 0, 0), ("Rs", 2, 0, 0, 0), ("Lb", -1.34, 0, -1.34, 1), ("Rb", 1.34, 0, -1.34, 1), ("Ltf", -0.95, 1.34, 0.95, 1), ("Rtf", 0.95, 1.34, 0.95, 1), ("Ltr", -0.95, 1.34, -0.95, 2.5), ("Rtr", 0.95, 1.34, -0.95, 2.5)]
  init(_ about: String) { var m = [String: [Double]](), sb = 7.5
    for l in about.split(separator: "\n") { let w = l.split(whereSeparator: { $0 == " " }).map(String.init)
      if w.count > 7, w[1] == "x", w[3] == "y", w[5] == "z", let x = Double(w[2]), let y = Double(w[4]), let z = Double(w[6]), let i = w.firstIndex(of: "level"), i + 1 < w.count, let g = Double(w[i + 1]) { m[w[0]] = [x, y, z, g] }
      if w.count > 2, w[0] == "sub", let v = Double(w[2]) { sb = v } }
    s = Self.std.map { n in let v = m[n.0] ?? [n.1, n.2, n.3, n.4]; return S(name: n.0, x: v[0], y: v[1], z: v[2], g2: Float(pow(10, v[3] / 10))) }; sub2 = Float(pow(10, sb / 10)) } }

/** what the room is carrying now: Steer's viz(), on buffers made once */
final class RoomSense { static let VB = 20, VN = 2048
  struct Dot { var x: CGFloat = 0, y: CGFloat = 0, z: CGFloat = 0, db: Float = -120 }
  var place: RoomPlace; private(set) var dots = [Dot](repeating: Dot(), count: 60), spk = [Float](repeating: -120, count: 11), sub: Float = -120
  private let fs = vDSP_create_fftsetup(11, FFTRadix(kFFTRadix2))!, win = buf(2048), x = buf(2048), re = buf(1024), im = buf(1024), pw = buf(1024); private var edges = [Int](), E = [Float](repeating: 0, count: 220), layers: [[Int]]
  init(_ p: RoomPlace) { place = p; layers = [Array(0..<11), (3..<11).filter { !p.s[$0].top }, (0..<11).filter { p.s[$0].top }]
    vDSP_hann_window(win, 2048, Int32(vDSP_HANN_NORM)); for b in 0...Self.VB { edges.append(min(1023, max(1, Int(80 * powf(200, Float(b) / 20) * 2048 / 48000)))) } }
  deinit { vDSP_destroy_fftsetup(fs); for b in [win, x, re, im, pw] { b.deallocate() } }
  func clear() { dots = .init(repeating: Dot(), count: 60); spk = .init(repeating: -120, count: 11); sub = -120 }
  private func power(_ k: LiveCore, _ c: Int, _ p: Int) { for i in 0..<2048 { x[i] = k.seenRing[c * 32768 + ((p + i) & 32767)] * win[i] }
    var z = DSPSplitComplex(realp: re, imagp: im); x.withMemoryRebound(to: DSPComplex.self, capacity: 1024) { vDSP_ctoz($0, 2, &z, 1, 1024) }; vDSP_fft_zrip(fs, &z, 1, 11, FFTDirection(kFFTDirection_Forward)); vDSP_zvmags(&z, 1, pw, 1, 1024); pw[0] = 0 }
  /** one picture; lag: how long ago (frames) what is heard now came past */
  func step(_ k: LiveCore, _ lag: Int) { let p = k.seenPos - max(0, min(30000, lag)) - 1024; guard p >= 0 else { return }; let VB = Self.VB, db = { (e: Float) -> Float in 10 * log10f(max(e, 1e-12)) }; var low: Float = 0
    for s in 0..<11 { power(k, s < 3 ? s : s + 1, p); let g = place.s[s].g2; for b in 0..<VB { var t: Float = 0; for i in edges[b]..<max(edges[b] + 1, edges[b + 1]) { t += pw[i] }; E[s * VB + b] = t * g }
      var a: Float = 0; vDSP_sve(pw + 4, 1, &a, 1020); spk[s] = max(db(a * g), spk[s] - 1.5); low += (pw[1] + pw[2] + pw[3]) * g }
    power(k, 3, p); sub = max(db((low + 5 * (pw[1] + pw[2] + pw[3] + pw[4] + pw[5])) * place.sub2), sub - 1.5)
    for (g, grp) in layers.enumerated() { for b in 0..<VB { var t: Float = 0, ax: CGFloat = 0, ay: CGFloat = 0, az: CGFloat = 0
      for s in grp { let e = E[s * VB + b], q = place.s[s], c = CGFloat(e); t += e; ax += c * q.x; ay += c * q.y; az += c * q.z }
      var o = dots[g * VB + b]; if t > 1e-9 { let c = CGFloat(t), f: CGFloat = o.db <= -119 ? 1 : 0.4; o.x += (ax / c - o.x) * f; o.y += (ay / c - o.y) * f; o.z += (az / c - o.z) * f }
      o.db = max(db(t), o.db - 1.5); dots[g * VB + b] = o } } }
  /** the loudest thing now, but never lower than about −60 dBFS: silence stays dark */
  var top: Float { max(6, max(spk.max()!, sub)) }
  var words: String { let P = { (d: Float) in powf(10, d / 10) }, f = P(spk[0]) + P(spk[1]), c = P(spk[2]), su = (3..<11).filter { !place.s[$0].top }.reduce(Float(0)) { $0 + P(spk[$1]) }, h = (3..<11).filter { place.s[$0].top }.reduce(Float(0)) { $0 + P(spk[$1]) }
    guard top > 6 else { return "" }; guard f > 1 else { return "nothing in the fronts" }; let r = { (e: Float) in e < 1 ? "off" : String(format: "%+.0f", 10 * log10f(e / f)) }; return "dB against the fronts:  centre \(r(c)) · surrounds \(r(su)) · heights \(r(h)) · sub \(r(P(sub)))" } }

final class RoomPic: NSView { let sense: RoomSense; var both = true { didSet { needsLayout = true } }
  private let base = CALayer(), over = CALayer(), glow = [CAGradientLayer(), CAGradientLayer()]; private var sq = [[CALayer]](), halo = [[CALayer]](), dot = [[CALayer]](); private let words = CATextLayer()
  private var C = [CGPoint](), S: CGFloat = 1, rad: CGFloat = 1, n = 0; var note = "" { didSet { if note != oldValue { n = 0; say() } } }
  static func col(_ b: Int) -> CGColor { NSColor(calibratedHue: 0.02 + 0.6 * CGFloat(b) / 19, saturation: 0.85, brightness: 1, alpha: 1).cgColor }
  static let gold = NSColor(calibratedRed: 0.95, green: 0.75, blue: 0.3, alpha: 1).cgColor
  init(_ s: RoomSense) { sense = s; super.init(frame: .zero); wantsLayer = true; let l = layer!
    l.addSublayer(base); for g in glow { g.type = .radial; g.startPoint = CGPoint(x: 0.5, y: 0.5); g.endPoint = CGPoint(x: 1, y: 1); g.isHidden = true; l.addSublayer(g) }; l.addSublayer(over)
    for v in 0..<2 { var a = [CALayer](), h = [CALayer](), d = [CALayer]()
      for q in s.place.s { let y = CALayer(); y.backgroundColor = Self.gold; y.opacity = 0; h.append(y); l.addSublayer(y); let z = CALayer(); if v == 0 && q.top { z.borderColor = Self.gold; z.borderWidth = 2 } else { z.backgroundColor = Self.gold }; z.opacity = 0.3; a.append(z); l.addSublayer(z) }
      for i in 0..<60 { let z = CALayer(); if i < 20 { z.backgroundColor = Self.col(i) } else { z.borderColor = Self.col(i % 20); z.borderWidth = 1.5 }; z.opacity = 0; d.append(z) }
      sq.append(a); halo.append(h); dot.append(d) }
    for v in dot { for z in v { l.addSublayer(z) } }; words.alignmentMode = .center; words.foregroundColor = NSColor(white: 0.72, alpha: 1).cgColor; words.truncationMode = .end; l.addSublayer(words) }
  required init?(coder: NSCoder) { nil }
  override var mouseDownCanMoveWindow: Bool { true }
  private func at(_ v: Int, _ x: CGFloat, _ y: CGFloat, _ z: CGFloat) -> CGPoint { v == 0 ? CGPoint(x: C[0].x + x * S, y: C[0].y + z * S) : CGPoint(x: C[1].x + z * S, y: C[1].y + y * S) }
  private func put(_ z: CALayer, _ c: CGPoint, _ r: CGFloat, round: Bool = true) { z.frame = CGRect(x: c.x - r, y: c.y - r, width: 2 * r, height: 2 * r); if round { z.cornerRadius = r } }
  override func layout() { super.layout(); let W = bounds.width, H = bounds.height, px = window?.backingScaleFactor ?? 2; guard W > 80, H > 80 else { return }
    rad = min((H - 78) / 2, both ? (W - 42) / 4 : (W - 28) / 2); let cy = 50 + (H - 78) / 2; C = both ? [CGPoint(x: W / 4 + 3, y: cy), CGPoint(x: W * 3 / 4 - 3, y: cy)] : [CGPoint(x: W / 2, y: cy), CGPoint(x: -999, y: cy)]
    var R: CGFloat = 1; for q in sense.place.s { R = max(R, (q.x * q.x + q.z * q.z).squareRoot(), abs(q.y) * 1.3) }; S = rad / (R * 1.15)
    CATransaction.begin(); CATransaction.setDisableActions(true)
    let pic = { (z: CALayer, f: @escaping () -> Void) in z.frame = self.bounds; z.contentsScale = px; z.contents = NSImage(size: self.bounds.size, flipped: false) { _ in f(); return true }.layerContents(forContentsScale: px) }, big: CGFloat = min(13, max(10, rad / 13))
    let txt = { (t: String, c: CGPoint, s: CGFloat, b: Bool) in let a = NSAttributedString(string: t, attributes: [.font: NSFont.systemFont(ofSize: s, weight: b ? .semibold : .regular), .foregroundColor: NSColor(white: 0.72, alpha: 1)]), z = a.size(); a.draw(at: CGPoint(x: c.x - z.width / 2, y: c.y - z.height / 2)) }
    pic(base) { for v in 0..<(self.both ? 2 : 1) { let c = self.C[v]; NSColor(white: 0.6, alpha: 0.35).setStroke(); NSBezierPath(ovalIn: CGRect(x: c.x - self.rad, y: c.y - self.rad, width: 2 * self.rad, height: 2 * self.rad)).stroke()
        if v == 1 { let p = NSBezierPath(); p.move(to: CGPoint(x: c.x - self.rad, y: c.y)); p.line(to: CGPoint(x: c.x + self.rad, y: c.y)); p.setLineDash([3, 4], count: 2, phase: 0); p.stroke() }
        txt(v == 0 ? "FROM ABOVE · front ↑" : "FROM THE SIDE · front →", CGPoint(x: c.x, y: c.y + self.rad + 11), 11, true) }
      let kw = min(W - 60, 2 * self.rad), x0 = self.C[0].x - kw / 2; for b in 0..<20 { NSColor(cgColor: Self.col(b))!.setFill(); CGRect(x: x0 + CGFloat(b) * kw / 20, y: 26, width: kw / 20 + 0.5, height: 4).fill() }
      for (t, a) in [("80", 0.0), ("250", 0.215), ("1k", 0.477), ("4k", 0.738), ("16k", 1.0)] { txt(t, CGPoint(x: x0 + kw * a, y: 38), 10, false) } }
    pic(over) { NSColor(white: 0.75, alpha: 1).setFill(); let h = self.rad * 0.075
      for v in 0..<(self.both ? 2 : 1) { let c = self.C[v], n = NSBezierPath()
        if v == 0 { NSBezierPath(ovalIn: CGRect(x: c.x - h, y: c.y - h * 1.1, width: 2 * h, height: 2.2 * h)).fill(); n.move(to: CGPoint(x: c.x - h * 0.35, y: c.y + h)); n.line(to: CGPoint(x: c.x, y: c.y + h * 1.5)); n.line(to: CGPoint(x: c.x + h * 0.35, y: c.y + h)) }
        else { NSBezierPath(ovalIn: CGRect(x: c.x - h * 1.1, y: c.y - h, width: 2.2 * h, height: 2 * h)).fill(); n.move(to: CGPoint(x: c.x + h, y: c.y + h * 0.35)); n.line(to: CGPoint(x: c.x + h * 1.5, y: c.y)); n.line(to: CGPoint(x: c.x + h, y: c.y - h * 0.35)) }; n.fill()
        for q in self.sense.place.s where v == 0 || !q.name.hasPrefix("L") { let p = self.at(v, q.x, q.y, q.z), t = v == 0 || q.name == "C" ? q.name : ["R": "L R", "Rs": "sides", "Rb": "backs", "Rtf": "top front", "Rtr": "top rear"][q.name] ?? q.name; txt(t, CGPoint(x: p.x, y: p.y - 14), big, false) } } }
    for v in 0..<2 { for (i, q) in sense.place.s.enumerated() { let c = at(v, q.x, q.y, q.z); put(sq[v][i], c, 5, round: false); sq[v][i].isHidden = v == 1 && !both; halo[v][i].isHidden = v == 1 && !both } }
    words.frame = CGRect(x: 8, y: 5, width: W - 16, height: 16); words.fontSize = 11; words.font = NSFont.monospacedDigitSystemFont(ofSize: 11, weight: .regular); words.contentsScale = px; CATransaction.commit(); show(true) }
  private func say() { CATransaction.begin(); CATransaction.setDisableActions(true); let t = note.isEmpty ? (both ? sense.words : "") : note; if words.string as? String != t { words.string = t }; CATransaction.commit() }
  func show(_ all: Bool = false) { guard !C.isEmpty else { return }; CATransaction.begin(); CATransaction.setDisableActions(true); let top = sense.top, F = { (d: Float) in CGFloat(min(1, max(0, (d - (top - 30)) / 30))) }, sf = F(sense.sub)
    for v in 0..<(both ? 2 : 1) { let g = glow[v]; g.isHidden = sf <= 0.02
      if sf > 0.02 { let t = sf < 0.5 ? NSColor(calibratedRed: 0.2 + 1.4 * sf, green: 0.85, blue: 0.25, alpha: 1) : sf < 0.8 ? NSColor(calibratedRed: 0.95, green: 0.85 - 1.2 * (sf - 0.5), blue: 0.15, alpha: 1) : NSColor(calibratedRed: 1, green: 0.49 - 1.6 * (sf - 0.8), blue: 0.12, alpha: 1)
        put(g, C[v], rad * (0.16 + 0.22 * sf)); g.colors = [t.withAlphaComponent(0.35 + 0.4 * sf).cgColor, t.withAlphaComponent(0).cgColor]; g.endPoint = CGPoint(x: 1, y: 1) }
      for i in 0..<11 { let f = F(sense.spk[i]), q = sense.place.s[i]; sq[v][i].opacity = Float(0.3 + 0.7 * f); let h = halo[v][i]; h.opacity = f > 0.05 ? Float(0.25 * f) : 0; if f > 0.05 { put(h, at(v, q.x, q.y, q.z), 5 + 7 * f) } }
      for i in 0..<60 { let d = sense.dots[i], f = F(d.db), z = dot[v][i]; if f < 0.02 { if z.opacity != 0 { z.opacity = 0 }; continue }; z.opacity = Float(0.35 + 0.65 * f); put(z, at(v, d.x, d.y, d.z), (3 + 4 * f) * max(0.75, min(1.3, rad / 140))) } }
    if !both { glow[1].isHidden = true; for z in dot[1] where z.opacity != 0 { z.opacity = 0 } }
    CATransaction.commit(); n += 1; if all || n % 12 == 1 { say() } } }

/** the window: glass, no title bar, dragged anywhere, any size; right-click for its choices */
@MainActor final class RoomWindow: NSObject, NSWindowDelegate, ObservableObject { static let shared = RoomWindow(); private let d = UserDefaults.standard; private var win: NSPanel?, pic: RoomPic?, link: CADisplayLink?, subs = [AnyCancellable](), still = 0
  @Published var shown = UserDefaults.standard.bool(forKey: "roomWin") { didSet { guard shown != oldValue else { return }; d.set(shown, forKey: "roomWin"); shown ? open() : close() } }
  @Published var onTop = UserDefaults.standard.object(forKey: "roomTop") as? Bool ?? true { didSet { d.set(onTop, forKey: "roomTop"); level() } }
  var both: Bool { get { d.object(forKey: "roomBoth") as? Bool ?? true } set { d.set(newValue, forKey: "roomBoth"); pic?.both = newValue; if let w = win { shape(w); var f = w.frame; f.size = newValue ? NSSize(width: f.height * 1.62, height: f.height) : NSSize(width: f.height * 0.87, height: f.height); w.setFrame(f, display: true) } } }
  private func shape(_ w: NSPanel) { w.contentAspectRatio = both ? NSSize(width: 1.62, height: 1) : NSSize(width: 0.87, height: 1); w.contentMinSize = both ? NSSize(width: 420, height: 259) : NSSize(width: 226, height: 260) }
  private func level() { win?.isFloatingPanel = onTop; win?.level = onTop ? .floating : .normal
    win?.collectionBehavior = onTop ? [.canJoinAllSpaces, .fullScreenAuxiliary, .ignoresCycle] : [.managed, .participatesInCycle, .fullScreenAuxiliary]; front() }   // .managed: Exposé shows it   // ★ 12-29 not on the desktop itself (Stuart: "disappears fully"): his windows fill the screen and hid it for good
  /** as the menu opens: an ordinary window that went under others comes back */
  func front() { win?.orderFrontRegardless() }
  func start() { if shown { open() } }
  static func body(_ p: RoomPic) -> NSView { let g = NSVisualEffectView(); g.material = .hudWindow; g.blendingMode = .behindWindow; g.state = .active; g.appearance = NSAppearance(named: .darkAqua); g.wantsLayer = true; g.layer?.cornerRadius = 20; g.layer?.cornerCurve = .continuous; g.layer?.masksToBounds = true
    let t = NSView(frame: g.bounds); t.wantsLayer = true; t.layer?.backgroundColor = NSColor(white: 0.1, alpha: 0.72).cgColor; t.autoresizingMask = [.width, .height]; g.addSubview(t)   // dark over any wallpaper: the colours are made for it
    p.autoresizingMask = [.width, .height]; g.addSubview(p); return g }
  private func open() { guard win == nil else { return }; let s = Surround.shared, p = RoomPic(RoomSense(s.place)); p.both = both; let sz = both ? NSSize(width: 520, height: 321) : NSSize(width: 279, height: 321)
    let w = Pane(contentRect: NSRect(origin: .zero, size: sz), styleMask: [.borderless, .nonactivatingPanel, .resizable], backing: .buffered, defer: false); w.isReleasedWhenClosed = false; w.isOpaque = false; w.backgroundColor = .clear; w.hasShadow = true; w.isMovableByWindowBackground = true; w.hidesOnDeactivate = false; w.collectionBehavior = [.canJoinAllSpaces, .fullScreenAuxiliary, .ignoresCycle]; w.title = "VibeSurround room"
    let g = Self.body(p); w.contentView = g; p.frame = g.bounds; shape(w); w.delegate = self; win = w; pic = p; level()
    if !w.setFrameUsingName("room") || !NSScreen.screens.contains(where: { $0.visibleFrame.intersects(w.frame) }), let v = NSScreen.main?.visibleFrame { w.setFrame(NSRect(x: v.maxX - sz.width - 20, y: v.minY + 20, width: sz.width, height: sz.height), display: true) }; w.setFrameAutosaveName("room")
    w.menus = { [weak self] in self?.menu() ?? NSMenu() }; w.orderFrontRegardless()
    let l = p.displayLink(target: self, selector: #selector(beat)); l.preferredFrameRateRange = CAFrameRateRange(minimum: 20, maximum: 30, preferred: 30); l.add(to: .main, forMode: .common); link = l
    subs = [s.$playing.sink { [weak self] v in if v { self?.wake() } }, s.$yielded.sink { [weak self] _ in DispatchQueue.main.async { self?.wake() } }, s.$made.sink { [weak self] _ in DispatchQueue.main.async { self?.again() } }, s.$lounge.dropFirst().sink { [weak self] _ in DispatchQueue.main.async { self?.again() } }]; wake() }
  private func close() { link?.invalidate(); link = nil; subs = []; win?.orderOut(nil); win = nil; pic = nil }
  /** another room: the speakers may stand elsewhere */
  private func again() { guard let p = pic, let w = win, let g = w.contentView else { return }; let q = RoomPic(RoomSense(Surround.shared.place)); q.both = both; q.frame = p.frame; q.autoresizingMask = p.autoresizingMask; g.replaceSubview(p, with: q); pic = q; link?.invalidate(); let l = q.displayLink(target: self, selector: #selector(beat)); l.preferredFrameRateRange = CAFrameRateRange(minimum: 20, maximum: 30, preferred: 30); l.add(to: .main, forMode: .common); link = l; wake() }
  private func wake() { still = 0; if win?.occlusionState.contains(.visible) ?? false || still == 0 { link?.isPaused = false } }
  func windowDidChangeOcclusionState(_ n: Notification) { if win?.occlusionState.contains(.visible) == true { wake() } else { link?.isPaused = true } }
  @objc private func beat() { guard let p = pic else { return }; let s = Surround.shared
    if s.yielded || !s.playing { if still == 0 { p.note = s.yielded ? "Settings are open: the picture is there" : "" }; still += 1; if s.yielded || still > 60 { p.sense.clear(); p.note = s.yielded ? "Settings are open: the picture is there" : "Nothing playing"; p.show(true); link?.isPaused = true; return } } else { still = 0; p.note = "" }
    p.sense.step(s.core, s.heardLag); p.show() }
  private func menu() -> NSMenu { let m = NSMenu(); func add(_ t: String, _ on: Bool?, _ f: Selector) { let i = NSMenuItem(title: t, action: f, keyEquivalent: ""); i.target = self; if let on { i.state = on ? .on : .off }; m.addItem(i) }
    add("Keep on top of other windows", onTop, #selector(mTop)); add("Show the side view too", both, #selector(mBoth)); m.addItem(.separator()); add("Close", nil, #selector(mClose)); return m }
  @objc private func mTop() { onTop.toggle() }; @objc private func mBoth() { both.toggle() }; @objc private func mClose() { shown = false }
  final class Pane: NSPanel { var menus: (() -> NSMenu)?; override var canBecomeKey: Bool { false }
    override func rightMouseDown(with e: NSEvent) { if let m = menus?(), let v = contentView { NSMenu.popUpContextMenu(m, with: e, for: v) } } } }

/** test: a file through the engine in virtual time, pictures of the window at the seconds asked, and what a picture costs. No sound card, no sound */
@MainActor func roomTest(_ i: String, _ room: String, _ out: String) { guard let f = RoomFile.read(URL(fileURLWithPath: room)), let a = try? AVAudioFile(forReading: URL(fileURLWithPath: i)), let b = AVAudioPCMBuffer(pcmFormat: a.processingFormat, frameCapacity: AVAudioFrameCount(a.length)), (try? a.read(into: b)) != nil, let d = b.floatChannelData else { print("cannot read"); return }
  let k = LiveCore(), n = Int(b.frameLength), ch = Int(b.format.channelCount); f.statics(); k.foldC = f.foldC; k.set(f.sur.spectra(0, 5, clear: true, away: 10), f.st.spectra(0, 5, clear: false, up: true), LiveUp(f.up)); let pl = RoomPlace(f.about); print("speakers", pl.s.map { String(format: "%@(%.2f %.2f %.2f %.1f)", $0.name, $0.x, $0.y, $0.z, 10 * log10($0.g2)) }.joined(separator: " "), "sub", 10 * log10(pl.sub2))
  for (nm, both, sz) in [("both", true, NSSize(width: 520, height: 321)), ("above", false, NSSize(width: 279, height: 321)), ("small", true, NSSize(width: 420, height: 259))] { let s = RoomSense(pl), p = RoomPic(s); p.both = both; p.frame = NSRect(origin: .zero, size: sz); p.layout(); var x = [Float](repeating: 0, count: 1600 * ch), j = 0, m = 0, cost = 0.0; var l = [Float](repeating: 0, count: 1600), r = l
    while j + 1600 <= n { for q in 0..<1600 { for c in 0..<ch { x[q * ch + c] = d[c][j + q] } }; k.feed(x, ch, 1600); k.pull(&l, &r, 1, 1600, 48000); j += 1600; let t = CFAbsoluteTimeGetCurrent(); s.step(k, 4000); p.show(); cost += CFAbsoluteTimeGetCurrent() - t; m += 1
      if m % 90 == 0, m <= 270, let g = NSBitmapImageRep(bitmapDataPlanes: nil, pixelsWide: Int(sz.width) * 2, pixelsHigh: Int(sz.height) * 2, bitsPerSample: 8, samplesPerPixel: 4, hasAlpha: true, isPlanar: false, colorSpaceName: .deviceRGB, bytesPerRow: 0, bitsPerPixel: 0) { let c = NSGraphicsContext(bitmapImageRep: g)!.cgContext; c.setFillColor(CGColor(gray: 0.17, alpha: 1)); c.fill(CGRect(x: 0, y: 0, width: 4000, height: 4000)); c.scaleBy(x: 2, y: 2); p.layer!.render(in: c); try? g.representation(using: .png, properties: [:])!.write(to: URL(fileURLWithPath: "\(out)/room-\(nm)-\(m / 30)s.png")) } }
    print(nm, String(format: "%.3f ms a picture = %.1f %% of a core at 30 a second · mode %d · ", cost / Double(m) * 1000, cost / Double(m) * 3000, k.mode), s.words) } }
