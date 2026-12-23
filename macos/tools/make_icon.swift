
import Foundation
import CoreGraphics
import CoreImage
import AppKit

let size = 1024
let cs = CGColorSpaceCreateDeviceRGB()

func ctx(_ w: Int, _ h: Int) -> CGContext {
    let c = CGContext(data: nil, width: w, height: h, bitsPerComponent: 8, bytesPerRow: 0,
                      space: cs, bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue)!
    c.interpolationQuality = .high
    c.setShouldAntialias(true)
    return c
}

func color(_ r: CGFloat, _ g: CGFloat, _ b: CGFloat, _ a: CGFloat = 1) -> CGColor {
    CGColor(colorSpace: cs, components: [r, g, b, a])!
}

func savePNG(_ cg: CGImage, to path: String) {
    let rep = NSBitmapImageRep(cgImage: cg)
    let data = rep.representation(using: .png, properties: [:])!
    try! data.write(to: URL(fileURLWithPath: path))
}

// squircle-ish rounded rect
func roundedPath(_ rect: CGRect, _ r: CGFloat) -> CGPath {
    CGPath(roundedRect: rect, cornerWidth: r, cornerHeight: r, transform: nil)
}

let W = CGFloat(size)

// ---------- trail geometry ----------
// cubic bezier
struct P { var x: CGFloat; var y: CGFloat }
func cubic(_ p0: P, _ p1: P, _ p2: P, _ p3: P, _ t: CGFloat) -> P {
    let u = 1 - t
    let x = u*u*u*p0.x + 3*u*u*t*p1.x + 3*u*t*t*p2.x + t*t*t*p3.x
    let y = u*u*u*p0.y + 3*u*u*t*p1.y + 3*u*t*t*p2.y + t*t*t*p3.y
    return P(x: x, y: y)
}
let b0 = P(x: 232, y: 236), b1 = P(x: 470, y: 300), b2 = P(x: 400, y: 610), b3 = P(x: 668, y: 700)

// ---------- background ----------
func drawBackground(_ c: CGContext) {
    let full = CGRect(x: 0, y: 0, width: W, height: W)
    let inset: CGFloat = 92
    let rect = CGRect(x: inset, y: inset, width: W - inset*2, height: W - inset*2)
    let rad: CGFloat = 186
    let sq = roundedPath(rect, rad)

    // outer glow under tile
    c.saveGState()
    c.setShadow(offset: CGSize(width: 0, height: -18), blur: 44, color: color(0, 0, 0, 0.55))
    c.addPath(sq)
    c.setFillColor(color(0.05, 0.06, 0.14, 1))
    c.fillPath()
    c.restoreGState()

    c.saveGState()
    c.addPath(sq)
    c.clip()

    // base vertical gradient
    let g = CGGradient(colorsSpace: cs, colors: [color(0.075, 0.085, 0.20), color(0.13, 0.055, 0.24), color(0.04, 0.03, 0.10)] as CFArray, locations: [0.0, 0.55, 1.0])!
    c.drawLinearGradient(g, start: CGPoint(x: 0, y: W), end: CGPoint(x: 0, y: 0), options: [])

    // big radial glow behind the comet head (top-right)
    let rg = CGGradient(colorsSpace: cs, colors: [color(0.55, 0.35, 1.0, 0.55), color(0.25, 0.3, 0.9, 0.18), color(0, 0, 0, 0)] as CFArray, locations: [0, 0.45, 1])!
    c.drawRadialGradient(rg, startCenter: CGPoint(x: 640, y: 660), startRadius: 0,
                         endCenter: CGPoint(x: 640, y: 660), endRadius: 540, options: [])

    // cyan glow at tail
    let cg2 = CGGradient(colorsSpace: cs, colors: [color(0.1, 0.75, 0.95, 0.30), color(0, 0, 0, 0)] as CFArray, locations: [0, 1])!
    c.drawRadialGradient(cg2, startCenter: CGPoint(x: 200, y: 200), startRadius: 0,
                         endCenter: CGPoint(x: 200, y: 200), endRadius: 360, options: [])

    // fine grid dots for tech texture
    c.setFillColor(color(1, 1, 1, 0.055))
    var gy = rect.minY + 24
    while gy < rect.maxY {
        var gx = rect.minX + 24
        while gx < rect.maxX {
            c.fillEllipse(in: CGRect(x: gx, y: gy, width: 2.4, height: 2.4))
            gx += 44
        }
        gy += 44
    }

    // top-left sheen
    let sheen = CGGradient(colorsSpace: cs, colors: [color(1, 1, 1, 0.16), color(1, 1, 1, 0.0)] as CFArray, locations: [0, 1])!
    c.drawLinearGradient(sheen, start: CGPoint(x: rect.minX, y: rect.maxY), end: CGPoint(x: rect.minX + 420, y: rect.maxY - 460), options: [.drawsBeforeStartLocation])

    c.restoreGState()

    // inner rim highlight
    c.saveGState()
    c.addPath(sq)
    c.setStrokeColor(color(1, 1, 1, 0.22))
    c.setLineWidth(3)
    c.strokePath()
    c.restoreGState()
}

// ---------- trail ----------
func makeTrailLayer(scale: CGFloat, blur: CGFloat, offset: CGSize = .zero, colorFn: (CGFloat) -> CGColor) -> CGImage {
    let c = ctx(size, size)
    let steps = 120
    for i in 0...steps {
        let t = CGFloat(i) / CGFloat(steps)
        let p = cubic(b0, b1, b2, b3, t)
        let r = (3 + 66 * pow(t, 2.0)) * scale
        c.setFillColor(colorFn(t))
        c.fillEllipse(in: CGRect(x: p.x + offset.width - r, y: p.y + offset.height - r, width: r*2, height: r*2))
    }
    var img = c.makeImage()!
    if blur > 0 {
        let ci = CIImage(cgImage: img)
        let f = CIFilter(name: "CIGaussianBlur")!
        f.setValue(ci, forKey: kCIInputImageKey)
        f.setValue(blur, forKey: kCIInputRadiusKey)
        let out = f.outputImage!
        let context = CIContext(options: nil)
        let cg = context.createCGImage(out, from: CGRect(x: 0, y: 0, width: W, height: W))!
        img = cg
    }
    return img
}

func drawTrail(_ c: CGContext) {
    // wide outer glow — cyan to violet
    let glow = makeTrailLayer(scale: 2.4, blur: 34) { t in
        let r = 0.15 + 0.6 * t, g = 0.75 - 0.45 * t, b = 1.0
        return color(r, g, b, 0.55 * (0.25 + 0.75 * t))
    }
    c.draw(glow, in: CGRect(x: 0, y: 0, width: W, height: W))

    // extrusion shadow (depth)
    let shadow = makeTrailLayer(scale: 1.02, blur: 6, offset: CGSize(width: 14, height: -16)) { t in
        color(0.16, 0.10, 0.42, 0.85)
    }
    c.draw(shadow, in: CGRect(x: 0, y: 0, width: W, height: W))

    // main ribbon body
    let body = makeTrailLayer(scale: 1.0, blur: 3) { t in
        if t < 0.55 {
            let k = t / 0.55
            return color(0.05 + 0.35*k, 0.86 - 0.28*k, 1.0, 0.96)
        } else {
            let k = (t - 0.55) / 0.45
            return color(0.40 + 0.58*k, 0.58 - 0.36*k, 1.0, 0.96)
        }
    }
    c.draw(body, in: CGRect(x: 0, y: 0, width: W, height: W))

    // bright core
    let core = makeTrailLayer(scale: 0.2, blur: 1.5) { t in
        color(0.86, 0.97, 1.0, 0.35 + 0.4 * t)
    }
    c.draw(core, in: CGRect(x: 0, y: 0, width: W, height: W))

    // specular highlight offset up-left
    let spec = makeTrailLayer(scale: 0.09, blur: 1.0, offset: CGSize(width: -5, height: 7)) { t in
        color(1, 1, 1, 0.25 + 0.35 * t)
    }
    c.draw(spec, in: CGRect(x: 0, y: 0, width: W, height: W))
}

// ---------- arrow ----------
func arrowPath() -> CGPath {
    // classic pointer, tip at top-left in local coords, scaled and rotated pointing up-right
    let pts: [(CGFloat, CGFloat)] = [
        (0.00, 1.00),   // tip
        (0.00, 0.00),   // bottom of left edge
        (0.275, 0.215),
        (0.470, -0.155),
        (0.610, -0.080),
        (0.415, 0.285),
        (0.760, 0.300),
    ]
    let p = CGMutablePath()
    p.move(to: CGPoint(x: pts[0].0, y: pts[0].1))
    for i in 1..<pts.count { p.addLine(to: CGPoint(x: pts[i].0, y: pts[i].1)) }
    p.closeSubpath()
    return p
}

func drawArrow(_ c: CGContext) {
    let scale: CGFloat = 300
    let ang: CGFloat = -48 * .pi / 180   // rotate clockwise a bit
    let origin = CGPoint(x: 690, y: 700)

    func transform(_ path: CGPath) -> CGPath {
        var t = CGAffineTransform(translationX: origin.x, y: origin.y)
        t = t.rotated(by: ang)
        t = t.scaledBy(x: scale, y: -scale)  // flip y so tip points up
        return path.copy(using: &t)!
    }
    let base = arrowPath()
    let main = transform(base)

    // glow under the arrow
    c.saveGState()
    c.setShadow(offset: CGSize(width: 0, height: 0), blur: 44, color: color(0.65, 0.45, 1.0, 0.95))
    c.addPath(main)
    c.setFillColor(color(0.9, 0.85, 1.0, 1.0))
    c.fillPath()
    c.restoreGState()

    // extruded body: dark stacked copies
    for k in stride(from: 22, through: 1, by: -1) {
        c.saveGState()
        var t = CGAffineTransform(translationX: origin.x + CGFloat(k) * 1.9, y: origin.y - CGFloat(k) * 1.9)
        t = t.rotated(by: ang)
        t = t.scaledBy(x: scale, y: -scale)
        let p = base.copy(using: &t)!
        c.addPath(p)
        let depth = CGFloat(k) / 22.0
        c.setFillColor(color(0.16 + 0.10 * depth, 0.10 + 0.08 * depth, 0.36 + 0.2 * depth, 1.0))
        c.fillPath()
        c.restoreGState()
    }

    // front face gradient fill
    c.saveGState()
    c.addPath(main)
    c.clip()
    let g = CGGradient(colorsSpace: cs, colors: [color(1.0, 1.0, 1.0), color(0.80, 0.86, 1.0), color(0.62, 0.52, 1.0)] as CFArray, locations: [0, 0.45, 1])!
    c.drawLinearGradient(g, start: CGPoint(x: 560, y: 940), end: CGPoint(x: 900, y: 560), options: [.drawsBeforeStartLocation, .drawsAfterEndLocation])
    c.restoreGState()

    // rim light
    c.saveGState()
    c.addPath(main)
    c.setStrokeColor(color(1, 1, 1, 0.95))
    c.setLineWidth(7)
    c.setLineJoin(.round)
    c.strokePath()
    c.restoreGState()

    // inner dark outline for definition
    c.saveGState()
    c.addPath(main)
    c.setStrokeColor(color(0.22, 0.16, 0.55, 0.55))
    c.setLineWidth(2.5)
    c.setLineJoin(.round)
    c.strokePath()
    c.restoreGState()
}

// ---------- sparks ----------
func drawSparks(_ c: CGContext) {
    let sparks: [(CGFloat, CGFloat, CGFloat, CGFloat)] = [
        (250, 360, 9, 0.9), (300, 265, 6, 0.7), (190, 300, 5, 0.6),
        (560, 520, 7, 0.8), (472, 620, 5, 0.6), (610, 470, 4, 0.5),
        (420, 420, 4, 0.55), (330, 520, 3.5, 0.45),
    ]
    for (x, y, r, a) in sparks {
        c.saveGState()
        c.setShadow(offset: .zero, blur: r * 3.2, color: color(0.6, 0.85, 1.0, 0.9 * a))
        c.setFillColor(color(1, 1, 1, a))
        c.fillEllipse(in: CGRect(x: x - r, y: y - r, width: r*2, height: r*2))
        c.restoreGState()
    }
}

let c = ctx(size, size)
c.clear(CGRect(x: 0, y: 0, width: W, height: W))
drawBackground(c)
drawTrail(c)
drawSparks(c)
drawArrow(c)

let img = c.makeImage()!
let outPath = CommandLine.arguments.count > 1 ? CommandLine.arguments[1] : "/tmp/icon-1024.png"
savePNG(img, to: outPath)
print("wrote", outPath)
