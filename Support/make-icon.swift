// Draws the StageCam app icon: you, cut out, standing in front of a shared screen.
// Usage: swift Support/make-icon.swift <output.png> [mac|full]
//   mac  — macOS icon grid: 824 pt rounded body inside a 1024 canvas, with a drop shadow (default)
//   full — the rounded body fills the canvas (used for the Windows .ico)
import AppKit
import CoreGraphics

let args = CommandLine.arguments
guard args.count >= 2 else { fatalError("usage: make-icon.swift <output.png> [mac|full]") }
let output = URL(fileURLWithPath: args[1])
let fullBleed = args.count >= 3 && args[2] == "full"

let size: CGFloat = 1024
let cs = CGColorSpace(name: CGColorSpace.sRGB)!
let ctx = CGContext(data: nil, width: Int(size), height: Int(size), bitsPerComponent: 8, bytesPerRow: 0,
                    space: cs, bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue)!

func rgb(_ hex: UInt32, _ a: CGFloat = 1) -> CGColor {
    CGColor(srgbRed: CGFloat((hex >> 16) & 0xff) / 255, green: CGFloat((hex >> 8) & 0xff) / 255,
            blue: CGFloat(hex & 0xff) / 255, alpha: a)
}

// Body (CoreGraphics origin is bottom-left).
let inset: CGFloat = fullBleed ? 0 : 100
let body = CGRect(x: inset, y: inset, width: size - inset * 2, height: size - inset * 2)
let s = body.width / 824  // design units are on the 824 grid
let corner = 185 * s
let bodyPath = CGPath(roundedRect: body, cornerWidth: corner, cornerHeight: corner, transform: nil)

if !fullBleed {
    ctx.saveGState()
    ctx.setShadow(offset: CGSize(width: 0, height: -10), blur: 28, color: rgb(0x000000, 0.35))
    ctx.addPath(bodyPath); ctx.setFillColor(rgb(0x2B2F8F)); ctx.fillPath()
    ctx.restoreGState()
}

ctx.saveGState()
ctx.addPath(bodyPath); ctx.clip()
let bg = CGGradient(colorsSpace: cs, colors: [rgb(0x7B5CFF), rgb(0x2F6BFF), rgb(0x123A9E)] as CFArray,
                    locations: [0, 0.55, 1])!
ctx.drawLinearGradient(bg, start: CGPoint(x: body.minX, y: body.maxY),
                       end: CGPoint(x: body.maxX, y: body.minY), options: [])

// Soft stage light from the top.
let glow = CGGradient(colorsSpace: cs, colors: [rgb(0xFFFFFF, 0.28), rgb(0xFFFFFF, 0)] as CFArray,
                      locations: [0, 1])!
ctx.drawRadialGradient(glow, startCenter: CGPoint(x: body.midX, y: body.maxY + 40 * s), startRadius: 0,
                       endCenter: CGPoint(x: body.midX, y: body.maxY + 40 * s), endRadius: 620 * s, options: [])

func p(_ x: CGFloat, _ y: CGFloat) -> CGPoint {  // design coords: top-left origin on the 824 grid
    CGPoint(x: body.minX + x * s, y: body.maxY - y * s)
}
func rect(_ x: CGFloat, _ y: CGFloat, _ w: CGFloat, _ h: CGFloat) -> CGRect {
    CGRect(x: body.minX + x * s, y: body.maxY - (y + h) * s, width: w * s, height: h * s)
}

// The shared screen: a frosted panel with a few content bars.
let screen = rect(250, 150, 470, 330)
let screenPath = CGPath(roundedRect: screen, cornerWidth: 42 * s, cornerHeight: 42 * s, transform: nil)
ctx.saveGState()
ctx.setShadow(offset: CGSize(width: 0, height: -14 * s), blur: 40 * s, color: rgb(0x0A1A5C, 0.45))
ctx.addPath(screenPath); ctx.setFillColor(rgb(0xFFFFFF, 0.22)); ctx.fillPath()
ctx.restoreGState()
ctx.addPath(screenPath); ctx.setStrokeColor(rgb(0xFFFFFF, 0.55)); ctx.setLineWidth(6 * s); ctx.strokePath()

ctx.setFillColor(rgb(0xFFFFFF, 0.75))
ctx.addPath(CGPath(roundedRect: rect(420, 205, 240, 34), cornerWidth: 17 * s, cornerHeight: 17 * s, transform: nil))
ctx.fillPath()
ctx.setFillColor(rgb(0xFFFFFF, 0.45))
for (i, w) in [200.0, 160.0, 120.0].enumerated() {
    ctx.addPath(CGPath(roundedRect: rect(420, 270 + CGFloat(i) * 52, CGFloat(w), 24),
                       cornerWidth: 12 * s, cornerHeight: 12 * s, transform: nil))
    ctx.fillPath()
}
// A small chart in the panel's corner.
ctx.setFillColor(rgb(0xFFD166, 0.95))
for (i, h) in [60.0, 100.0, 80.0].enumerated() {
    let x = 560 + CGFloat(i) * 40
    ctx.addPath(CGPath(roundedRect: rect(x, 440 - CGFloat(h), 26, CGFloat(h)),
                       cornerWidth: 8 * s, cornerHeight: 8 * s, transform: nil))
    ctx.fillPath()
}

// The person: head and shoulders, cut out in front, bottom-left like the "corner" preset.
let person = CGMutablePath()
person.addEllipse(in: rect(150, 330, 190, 190))
let shoulders = CGMutablePath()
shoulders.move(to: p(70, 824))
shoulders.addLine(to: p(70, 720))
shoulders.addCurve(to: p(245, 545), control1: p(70, 620), control2: p(150, 545))
shoulders.addCurve(to: p(420, 720), control1: p(340, 545), control2: p(420, 620))
shoulders.addLine(to: p(420, 824))
shoulders.closeSubpath()
person.addPath(shoulders)

ctx.saveGState()
ctx.setShadow(offset: CGSize(width: 0, height: -12 * s), blur: 36 * s, color: rgb(0x081650, 0.55))
ctx.addPath(person); ctx.setFillColor(rgb(0xFFFFFF)); ctx.fillPath()
ctx.restoreGState()

// "Live" dot.
ctx.setFillColor(rgb(0xFF4D6D))
ctx.fillEllipse(in: rect(655, 95, 70, 70))
ctx.setStrokeColor(rgb(0xFFFFFF)); ctx.setLineWidth(10 * s)
ctx.strokeEllipse(in: rect(655, 95, 70, 70))

ctx.restoreGState()

let image = ctx.makeImage()!
let rep = NSBitmapImageRep(cgImage: image)
try! rep.representation(using: .png, properties: [:])!.write(to: output)
print("wrote \(output.path)")
