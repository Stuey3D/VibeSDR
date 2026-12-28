// VibeSurround's icon: the room from above, his picture's colours. swift icon.swift <out folder>.iconset, then iconutil -c icns
import AppKit
let out = CommandLine.arguments[1]; try? FileManager.default.createDirectory(atPath: out, withIntermediateDirectories: true)
func draw(_ px: Int) -> Data { let r = NSBitmapImageRep(bitmapDataPlanes: nil, pixelsWide: px, pixelsHigh: px, bitsPerSample: 8, samplesPerPixel: 4, hasAlpha: true, isPlanar: false, colorSpaceName: .deviceRGB, bytesPerRow: 0, bitsPerPixel: 0)!
  NSGraphicsContext.saveGraphicsState(); NSGraphicsContext.current = NSGraphicsContext(bitmapImageRep: r); let t = NSAffineTransform(); t.scale(by: CGFloat(px) / 1024); t.concat()
  let box = NSBezierPath(roundedRect: NSRect(x: 100, y: 100, width: 824, height: 824), xRadius: 185, yRadius: 185); NSGradient(starting: NSColor(red: 0.17, green: 0.19, blue: 0.25, alpha: 1), ending: NSColor(red: 0.05, green: 0.06, blue: 0.09, alpha: 1))!.draw(in: box, angle: -90); box.addClip()
  let c = NSPoint(x: 512, y: 490); func oval(_ p: NSPoint, _ q: CGFloat) -> NSBezierPath { NSBezierPath(ovalIn: NSRect(x: p.x - q, y: p.y - q, width: 2 * q, height: 2 * q)) }
  NSGradient(colors: [NSColor(red: 1, green: 0.35, blue: 0.2, alpha: 0.75), NSColor(red: 1, green: 0.35, blue: 0.2, alpha: 0)])!.draw(in: oval(c, 250), relativeCenterPosition: .zero)
  NSColor(white: 1, alpha: 0.16).setStroke(); for q in [190, 300] as [CGFloat] { let o = oval(c, q); o.lineWidth = 7; o.stroke() }
  let hue: [(Double, CGFloat)] = [(0, 0.09), (-45, 0.15), (45, 0.24), (-95, 0.36), (95, 0.46), (-145, 0.54), (145, 0.61)]   // C L R Ls Rs Lb Rb, the pitch key's colours
  for (d, h) in hue { let a = d * .pi / 180, p = NSPoint(x: c.x + 300 * sin(a), y: c.y + 300 * cos(a)), k = NSColor(hue: h, saturation: 0.8, brightness: 1, alpha: 1); k.withAlphaComponent(0.25).setFill(); oval(p, 76).fill(); k.setFill(); oval(p, 46).fill() }
  NSColor(white: 0.93, alpha: 1).setFill(); let nose = NSBezierPath(); nose.move(to: NSPoint(x: c.x - 34, y: c.y + 70)); nose.line(to: NSPoint(x: c.x, y: c.y + 122)); nose.line(to: NSPoint(x: c.x + 34, y: c.y + 70)); nose.close(); nose.fill(); oval(c, 84).fill()
  for s in [-1, 1] as [CGFloat] { NSColor(red: 0.25, green: 0.56, blue: 1, alpha: 1).setFill(); NSBezierPath(roundedRect: NSRect(x: c.x + s * 88 - 20, y: c.y - 52, width: 40, height: 104), xRadius: 20, yRadius: 20).fill() }   // the headphones
  NSGraphicsContext.restoreGraphicsState(); return r.representation(using: .png, properties: [:])! }
for s in [16, 32, 128, 256, 512] { try! draw(s).write(to: URL(fileURLWithPath: "\(out)/icon_\(s)x\(s).png")); try! draw(2 * s).write(to: URL(fileURLWithPath: "\(out)/icon_\(s)x\(s)@2x.png")) }
