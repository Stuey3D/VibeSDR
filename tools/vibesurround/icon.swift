// VibeSurround's icon (Stuart 12-29): seven speakers round a head with headphones on. swift icon.swift <out folder>.iconset, then iconutil -c icns
import AppKit
let out = CommandLine.arguments[1]; try? FileManager.default.createDirectory(atPath: out, withIntermediateDirectories: true)
func rgb(_ r: CGFloat, _ g: CGFloat, _ b: CGFloat, _ a: CGFloat = 1) -> NSColor { NSColor(srgbRed: r, green: g, blue: b, alpha: a) }
func round(_ x: CGFloat, _ y: CGFloat, _ w: CGFloat, _ h: CGFloat, _ q: CGFloat) -> NSBezierPath { NSBezierPath(roundedRect: NSRect(x: x, y: y, width: w, height: h), xRadius: q, yRadius: q) }
func oval(_ x: CGFloat, _ y: CGFloat, _ q: CGFloat, _ qy: CGFloat? = nil) -> NSBezierPath { let v = qy ?? q; return NSBezierPath(ovalIn: NSRect(x: x - q, y: y - v, width: 2 * q, height: 2 * v)) }
func draw(_ px: Int) -> Data { let r = NSBitmapImageRep(bitmapDataPlanes: nil, pixelsWide: px, pixelsHigh: px, bitsPerSample: 8, samplesPerPixel: 4, hasAlpha: true, isPlanar: false, colorSpaceName: .deviceRGB, bytesPerRow: 0, bitsPerPixel: 0)!
  let small = px <= 64
  NSGraphicsContext.saveGraphicsState(); NSGraphicsContext.current = NSGraphicsContext(bitmapImageRep: r); let t = NSAffineTransform(); t.scale(by: CGFloat(px) / 1024); t.concat()
  let box = round(100, 100, 824, 824, 185); NSGradient(starting: rgb(0.16, 0.19, 0.26), ending: rgb(0.04, 0.05, 0.08))!.draw(in: box, angle: -90); box.addClip()
  let c = NSPoint(x: 512, y: 500), R: CGFloat = 306
  NSGradient(colors: [rgb(1, 0.42, 0.2, 0.7), rgb(1, 0.35, 0.2, 0)])!.draw(in: oval(c.x, c.y, 290), relativeCenterPosition: .zero)
  let hue: [(CGFloat, CGFloat)] = [(0, 0.06), (-48, 0.12), (48, 0.17), (-98, 0.33), (98, 0.43), (-149, 0.53), (149, 0.61)]   // C L R Ls Rs Lb Rb, the pitch key's colours
  for (d, h) in hue { let a = d * .pi / 180, k = NSColor(hue: h, saturation: 0.78, brightness: 1, alpha: 1)
    NSGraphicsContext.saveGraphicsState(); let m = NSAffineTransform(); m.translateX(by: c.x + R * sin(a), yBy: c.y + R * cos(a)); m.rotate(byRadians: -a); m.concat()   // its front looks at the head
    if !small { k.withAlphaComponent(0.55).setStroke(); for (i, q) in [92, 122].enumerated() { let w = NSBezierPath(); w.appendArc(withCenter: NSPoint(x: 0, y: 12), radius: CGFloat(q), startAngle: 242, endAngle: 298); w.lineWidth = i == 0 ? 11 : 8; w.lineCapStyle = .round; w.stroke() } }
    let b = small ? round(-68, -58, 136, 116, 26) : round(-62, -52, 124, 112, 22); k.setFill(); b.fill()
    if !small { rgb(0, 0, 0, 0.22).setFill(); round(-62, 26, 124, 34, 16).fill() }
    rgb(0.06, 0.07, 0.1).setFill(); oval(0, -10, small ? 34 : 32).fill(); if !small { k.setFill(); oval(0, -10, 12).fill() }
    NSGraphicsContext.restoreGraphicsState() }
  // the head, from the front, with the headphones on
  let skin = rgb(0.94, 0.95, 0.97), pad = rgb(0.23, 0.55, 1)
  skin.setFill(); round(c.x - 34, c.y - 132, 68, 80, 24).fill(); oval(c.x, c.y - 4, 82, 100).fill()
  let sh = NSBezierPath(); sh.appendArc(withCenter: NSPoint(x: c.x, y: c.y - 200), radius: 98, startAngle: 22, endAngle: 158); sh.close(); sh.fill()
  pad.setStroke(); let band = NSBezierPath(); band.appendArc(withCenter: NSPoint(x: c.x, y: c.y + 6), radius: 108, startAngle: 4, endAngle: 176); band.lineWidth = small ? 34 : 26; band.lineCapStyle = .round; band.stroke()
  pad.setFill(); for s in [-1, 1] as [CGFloat] { round(c.x + s * 98 - 27, c.y - 58, 54, 108, 25).fill() }
  if !small { rgb(1, 1, 1, 0.28).setFill(); for s in [-1, 1] as [CGFloat] { round(c.x + s * 108 - 6, c.y - 36, 12, 64, 6).fill() } }
  NSGraphicsContext.restoreGraphicsState(); return r.representation(using: .png, properties: [:])! }
for s in [16, 32, 128, 256, 512] { try! draw(s).write(to: URL(fileURLWithPath: "\(out)/icon_\(s)x\(s).png")); try! draw(2 * s).write(to: URL(fileURLWithPath: "\(out)/icon_\(s)x\(s)@2x.png")) }
