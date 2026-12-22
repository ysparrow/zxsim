// Renders the television and monitor frames ("skins") of the Mac app.
//
//   xcrun swiftc -O scripts/make-skins.swift -o /tmp/make-skins && /tmp/make-skins [output folder] [id ...]
//
// Writes <id>.png (all, or only the given ids) and skins.json into the output folder (default
// Sources/ZXSim/Resources/Skins). The frames are original artwork computed here: shapes are signed
// distance fields, every edge gets a normal from its bevel, and one light and a simple environment
// shade them. The sets that portray a real model have its name in plain
// lettering, except the PVM, which has the Sony wordmark (a trademark of Sony Group Corporation).
//
// The PNGs have straight alpha. The tube opening is transparent apart from the shadow of the
// bezel. (No reflection on the glass: blended in linear light, 8-bit alpha that small shows as bands.)

import AppKit
import ImageIO
import UniformTypeIdentifiers

typealias V2 = SIMD2<Float>
typealias V3 = SIMD3<Float>

// MARK: Maths and noise

func clamp01(_ x: Float) -> Float { min(max(x, 0), 1) }
func mix(_ a: Float, _ b: Float, _ t: Float) -> Float { a + (b - a) * t }
func mix(_ a: V3, _ b: V3, _ t: Float) -> V3 { a + (b - a) * t }
func smooth(_ a: Float, _ b: Float, _ x: Float) -> Float { let t = clamp01((x - a) / (b - a)); return t * t * (3 - 2 * t) }
func len(_ v: V2) -> Float { (v.x * v.x + v.y * v.y).squareRoot() }
func dot(_ a: V3, _ b: V3) -> Float { a.x * b.x + a.y * b.y + a.z * b.z }
func unit(_ v: V3) -> V3 { v / dot(v, v).squareRoot() }

func hash(_ x: Int32, _ y: Int32) -> Float {
    var h = UInt32(bitPattern: x) &* 374_761_393 &+ UInt32(bitPattern: y) &* 668_265_263
    h = (h ^ (h >> 13)) &* 1_274_126_177
    return Float((h ^ (h >> 16)) & 0xFFFF) / 65535
}
func noise(_ p: V2) -> Float {
    let fx = p.x.rounded(.down), fy = p.y.rounded(.down)
    let x = Int32(fx), y = Int32(fy)
    var t = V2(p.x - fx, p.y - fy)
    t = t * t * (V2(3, 3) - 2 * t)
    return mix(mix(hash(x, y), hash(x &+ 1, y), t.x), mix(hash(x, y &+ 1), hash(x &+ 1, y &+ 1), t.x), t.y)
}
func fbm(_ p: V2, _ octaves: Int = 4) -> Float {
    var s: Float = 0, a: Float = 0.5, q = p
    for _ in 0..<octaves { s += a * noise(q); q = q * 2.03 + V2(17.1, 9.2); a *= 0.5 }
    return s
}

/// sRGB hex to linear light.
func rgb(_ hex: UInt32) -> V3 {
    func f(_ s: UInt32) -> Float { let c = Float((hex >> s) & 255) / 255; return c <= 0.04045 ? c / 12.92 : powf((c + 0.055) / 1.055, 2.4) }
    return V3(f(16), f(8), f(0))
}
func encode(_ c: Float) -> Float { let x = clamp01(c); return x <= 0.0031308 ? x * 12.92 : 1.055 * powf(x, 1 / 2.4) - 0.055 }

// MARK: Shapes (pixels, y down; negative inside)

struct Rect {
    var x: Float, y: Float, w: Float, h: Float
    init(_ x: Float, _ y: Float, _ w: Float, _ h: Float) { self.x = x; self.y = y; self.w = w; self.h = h }
    func inset(_ d: Float) -> Rect { Rect(x + d, y + d, w - 2 * d, h - 2 * d) }
    var centre: V2 { V2(x + w / 2, y + h / 2) }
    func contains(_ p: V2, _ pad: Float) -> Bool { p.x > x - pad && p.x < x + w + pad && p.y > y - pad && p.y < y + h + pad }
}

struct Shape {
    var bounds: Rect
    var sdf: (V2) -> Float

    /// `bulge` bows the sides outwards like the face of a picture tube; the bounds stay the same.
    static func box(_ r: Rect, _ radius: Float, bulge: Float = 0) -> Shape {
        let c = r.centre, h = V2(r.w / 2, r.h / 2), k = min(radius, min(h.x, h.y))
        return Shape(bounds: r) { p in
            var q = p - c
            if bulge > 0 {
                let u = q / h
                q = V2(q.x * (1 + bulge * u.y * u.y), q.y * (1 + bulge * u.x * u.x))
            }
            let ax = abs(q.x) - h.x + k, ay = abs(q.y) - h.y + k
            return len(V2(max(ax, 0), max(ay, 0))) + min(max(ax, ay), 0) - k
        }
    }
    /// A disc of radius `r` drawn out to a rounded tip (radius `tip`) at `reach` from its centre;
    /// `angle` is that of the side opposite the tip, clockwise from the top.
    static func teardrop(_ x: Float, _ y: Float, _ r: Float, tip: Float, reach: Float, angle: Float) -> Shape {
        let d = V2(-sinf(angle), cosf(angle)), h = reach - tip, b = (r - tip) / h, a = (1 - b * b).squareRoot()
        return Shape(bounds: Rect(x - reach, y - reach, 2 * reach, 2 * reach)) { p in
            let v = p - V2(x, y), q = V2(abs(v.x * d.y - v.y * d.x), v.x * d.x + v.y * d.y)
            let k = -b * q.x + a * q.y
            return k < 0 ? len(q) - r : k > a * h ? len(q - V2(0, h)) - tip : a * q.x + b * q.y - r
        }
    }
    /// A sharp-cornered hood whose side walls are `1 / k` times as wide as those above and below.
    static func hood(_ r: Rect, _ k: Float) -> Shape {
        let c = r.centre
        return Shape(bounds: r) { p in max((abs(p.x - c.x) - r.w / 2) * k, abs(p.y - c.y) - r.h / 2) }
    }
    static func circle(_ x: Float, _ y: Float, _ r: Float) -> Shape {
        Shape(bounds: Rect(x - r, y - r, 2 * r, 2 * r)) { len($0 - V2(x, y)) - r }
    }
    /// A bar from the centre of a knob, `angle` clockwise from the top.
    static func pointer(_ x: Float, _ y: Float, from a: Float, to b: Float, width: Float, angle: Float) -> Shape {
        let d = V2(sinf(angle), -cosf(angle)), m = max(a, b) + width
        return Shape(bounds: Rect(x - m, y - m, 2 * m, 2 * m)) { p in
            let q = p - V2(x, y), t = min(max(q.x * d.x + q.y * d.y, a), b)
            return len(q - d * t) - width / 2
        }
    }
    /// A ring open at the bottom: from `-reach` to `reach`, clockwise from the top.
    static func arc(_ x: Float, _ y: Float, _ r: Float, width: Float, reach: Float) -> Shape {
        let m = r + width, end = V2(sinf(reach), -cosf(reach)) * r
        return Shape(bounds: Rect(x - m, y - m, 2 * m, 2 * m)) { p in
            let q = V2(abs(p.x - x), p.y - y)
            return (atan2f(q.x, -q.y) <= reach ? abs(len(q) - r) : len(q - end)) - width / 2
        }
    }
    /// Slots of height `slot` every `pitch`, in `r`.
    static func slots(_ r: Rect, pitch: Float, slot: Float, vertical: Bool = false) -> Shape {
        Shape(bounds: r) { p in
            let q = vertical ? V2(p.y - r.y, p.x - r.x) : V2(p.x - r.x, p.y - r.y)
            let lengthwise = vertical ? r.h : r.w, across = vertical ? r.w : r.h
            let n = (across / pitch).rounded(.down)
            let i = min(max((q.y / pitch).rounded(.down), 0), n - 1)
            let c = V2(lengthwise / 2, (i + 0.5) * pitch), k = slot / 2
            let ax = abs(q.x - c.x) - lengthwise / 2 + k
            return len(V2(max(ax, 0), abs(q.y - c.y))) - k
        }
    }
    /// Staggered round holes, only whole ones, in `r`.
    static func holes(_ r: Rect, pitch: Float, radius: Float) -> Shape {
        let rowH = pitch * 0.866
        return Shape(bounds: r) { p in
            var best: Float = 1e6
            let row0 = ((p.y - r.y) / rowH).rounded(.down)
            for dr in -1...1 {
                let row = row0 + Float(dr)
                let shift: Float = Int(row) & 1 == 0 ? 0.5 : 1.0
                let cy = r.y + (row + 0.5) * rowH
                let col = ((p.x - r.x) / pitch - shift).rounded()
                let cx = r.x + (col + shift) * pitch
                if cx - radius < r.x || cx + radius > r.x + r.w || cy - radius < r.y || cy + radius > r.y + r.h { continue }
                best = min(best, len(p - V2(cx, cy)) - radius)
            }
            return best
        }
    }
}

// MARK: Materials and layers

struct Material {
    var colour: (V2) -> V3
    var spec: Float = 0.25          // reflectance of the gloss layer
    var gloss: Float = 24           // highlight exponent
    var metal: Float = 0
    var tilt: ((V2) -> V2)?         // extra surface slope
    var glow: Float = 0             // self-lit

    static func plastic(_ hex: UInt32, spec: Float = 0.10, gloss: Float = 18, grain: Float = 0.02) -> Material {
        let c = rgb(hex)
        return Material(colour: { p in c * (1 + grain * (noise(p * 0.55) - 0.5) * 2) }, spec: spec, gloss: gloss)
    }
    static func brushed(_ hex: UInt32, vertical: Bool = false) -> Material {
        let c = rgb(hex)
        return Material(colour: { p in
            let q = vertical ? V2(p.y, p.x) : p
            return c * (0.94 + 0.12 * noise(V2(q.x * 0.012, q.y * 0.9)))
        }, spec: 0.5, gloss: 14, metal: 0.8)
    }
    static func chrome(_ hex: UInt32 = 0xD8D8DA) -> Material { let c = rgb(hex); return Material(colour: { _ in c }, spec: 0.9, gloss: 60, metal: 1) }
    static func lamp(_ hex: UInt32, _ glow: Float = 1) -> Material { let c = rgb(hex); return Material(colour: { _ in c }, spec: 0.3, gloss: 50, glow: glow) }

    static let walnut = Material(colour: { p in
        // Long growth rings, bent slowly, with fine pores along the grain.
        let bend = fbm(V2(p.x * 0.0011, p.y * 0.0035)) * 9 + fbm(V2(p.x * 0.004, p.y * 0.02), 3) * 1.2
        let v = p.y * 0.012 + bend
        let ring = 0.5 + 0.5 * sinf(v * 6.2831853)
        let streak = fbm(V2(p.x * 0.006, p.y * 0.22), 4)
        let pore = smooth(0.70, 0.86, noise(V2(p.x * 0.03, p.y * 0.75)))
        var c = mix(rgb(0x5A331A), rgb(0x8C5630), clamp01(0.55 * ring + 0.75 * streak - 0.12))
        c = mix(c, rgb(0x2E170A), 0.45 * pore)
        return c
    }, spec: 0.10, gloss: 26)
}

struct Layer {
    var shape: Shape
    var material: Material
    var bevel: Float = 0            // width of the rounded edge
    var slope: Float = 0            // > 0 raised, < 0 sunk
    var power: Float = 1            // 0: a flat chamfer over the bevel; 1: a rounded one
    var shadow: Float = 0           // strength of the shadow cast on what is below
    var shadowSize: Float = 14
    var inner: Float = 0            // shadow of the rim, for sunk shapes
    var innerSize: Float = 24
}

struct Label { var text: String, x: Float, y: Float, size: Float, colour: UInt32, bold = true, tracking: CGFloat = 1.5 }

/// A raised metal wordmark: SVG path data in a `viewWidth` x `viewHeight` box, centred on (x, y).
struct Badge { var path: String, viewWidth: Float, viewHeight: Float, x: Float, y: Float, width: Float }

struct Skin {
    var id: String, title: String
    var width: Int, height: Int
    var opening: Rect
    var radius: Float               // corners of the tube
    var bulge: Float
    var layers: [Layer]
    var labels: [Label] = []
    var badge: Badge?
}

// MARK: Renderer

let light = unit(V3(-0.38, -0.80, 0.95))
let halfway = unit(light + V3(0, 0, 1))

func environment(_ r: V3) -> Float {
    // Bright ceiling, a soft window high up, dark floor.
    let sky = mix(0.05, 0.85, smooth(-0.75, 0.95, -r.y))
    let window = smooth(0.80, 0.97, dot(r, unit(V3(-0.30, -0.72, 0.62)))) * 0.9
    return sky + window
}

func shade(_ m: Material, _ p: V2, _ tilt: V2) -> V3 {
    var t = tilt
    if let f = m.tilt { t += f(p) }
    let n = unit(V3(t.x, t.y, 1))
    let c = m.colour(p)
    let diffuse = max(dot(n, light), 0)
    let hemi = 0.5 - 0.5 * n.y
    let r = V3(2 * n.z * n.x, 2 * n.z * n.y, 2 * n.z * n.z - 1)
    let env = environment(r)
    let fresnel = m.spec + (1 - m.spec) * 0.35 * powf(1 - n.z, 3)
    let high = powf(max(dot(n, halfway), 0), m.gloss) * m.spec
    let matte = c * (0.30 * hemi + 0.12 + 0.72 * diffuse) * (1 - m.metal)
    let shiny = mix(V3(repeating: 1), c, m.metal) * (env * fresnel * mix(0.20, 1.45, m.metal) + high * 0.35)
    return matte + shiny + c * m.glow
}

func render(_ s: Skin) -> CGImage {
    let W = s.width, H = s.height, SS = 2
    let labels = drawLabels(s, scale: SS)
    let tube = Shape.box(s.opening, s.radius, bulge: s.bulge)
    var out = [UInt8](repeating: 0, count: W * H * 4)
    let centre = V2(Float(W) / 2, Float(H) / 2), size = V2(Float(W), Float(H))

    func gradient(_ f: (V2) -> Float, _ p: V2, _ d: Float) -> V2 {
        let g = V2(f(p + V2(0.75, 0)) - d, f(p + V2(0, 0.75)) - d), l = len(g)
        return l > 1e-5 ? g / l : V2(0, 0)
    }

    /// Premultiplied linear colour.
    func sample(_ p: V2, _ sx: Int, _ sy: Int) -> SIMD4<Float> {
        var c = V3(repeating: 0), a: Float = 0
        let d = tube.sdf(p)
        if d < -80 { return .zero }             // clear glass
        // The whole set is very slightly domed, which gives large areas a gradient.
        let dome = (p - centre) / size * V2(0.10, 0.26)
        for l in s.layers {
            let reach = l.shadow > 0 ? l.shadowSize * 2 : 1
            guard l.shape.bounds.contains(p, reach) else { continue }
            if l.shadow > 0 && a > 0 {
                let ds = l.shape.sdf(p - V2(l.shadowSize * 0.30, l.shadowSize * 0.65))
                c *= 1 - l.shadow * smooth(l.shadowSize, -l.shadowSize * 0.6, ds)
            }
            let d = l.shape.sdf(p)
            let cover = clamp01(0.5 - d * Float(SS))
            guard cover > 0 else { continue }
            var tilt = dome
            if l.bevel > 0 && -d < l.bevel {
                let t = clamp01(-d / l.bevel)
                let k = l.power == 0 ? smooth(1, 0.94, t) : powf(1 - t, l.power)
                tilt += gradient(l.shape.sdf, p, d) * (l.slope * k)
            }
            var col = shade(l.material, p, tilt)
            if l.inner > 0 {
                let di = -l.shape.sdf(p - V2(l.innerSize * 0.25, l.innerSize * 0.6))
                col *= 1 - l.inner * smooth(l.innerSize, -l.innerSize * 0.4, di)
            }
            c = mix(c, col, cover)
            a = mix(a, 1, cover)
        }
        // Printing.
        let li = (sy * W * SS + sx) * 4
        let la = Float(labels[li + 3]) / 255
        if la > 0 {
            let ink = V3(Float(labels[li]), Float(labels[li + 1]), Float(labels[li + 2])) / 255 / la
            c = mix(c, V3(powf(ink.x, 2.2), powf(ink.y, 2.2), powf(ink.z, 2.2)) * 0.9, la)
        }
        // The glass: see-through, with the rim's shadow.
        let hole = clamp01(0.5 - d * Float(SS))
        if hole > 0 {
            let rim = 0.85 * smooth(14, -2, -tube.sdf(p - V2(2, 6))) + 0.30 * smooth(60, 0, -tube.sdf(p - V2(5, 18)))
            c *= 1 - hole
            a = a * (1 - hole) + clamp01(rim) * hole
        }
        return SIMD4(c.x, c.y, c.z, a)
    }

    out.withUnsafeMutableBufferPointer { buf in
        nonisolated(unsafe) let b = buf
        DispatchQueue.concurrentPerform(iterations: H) { y in
            for x in 0..<W {
                var acc = SIMD4<Float>(repeating: 0)
                for j in 0..<SS { for i in 0..<SS {
                    let sx = x * SS + i, sy = y * SS + j
                    let v = sample(V2((Float(sx) + 0.5) / Float(SS), (Float(sy) + 0.5) / Float(SS)), sx, sy)
                    acc += SIMD4(min(v.x, 1), min(v.y, 1), min(v.z, 1), v.w)
                } }
                acc /= Float(SS * SS)
                let o = (y * W + x) * 4
                guard acc.w > 0.002 else { continue }
                // Less than one step of dither hides the banding of the large gradients.
                let dither = (hash(Int32(x), Int32(y)) - 0.5) * 0.8
                for k in 0..<3 { b[o + k] = UInt8(min(max(encode(acc[k] / acc.w) * 255 + dither, 0), 255).rounded()) }
                b[o + 3] = UInt8((clamp01(acc.w) * 255).rounded())
            }
        }
    }
    let provider = CGDataProvider(data: Data(out) as CFData)!
    return CGImage(width: W, height: H, bitsPerComponent: 8, bitsPerPixel: 32, bytesPerRow: W * 4,
                   space: CGColorSpace(name: CGColorSpace.sRGB)!, bitmapInfo: CGBitmapInfo(rawValue: CGImageAlphaInfo.last.rawValue),
                   provider: provider, decode: nil, shouldInterpolate: true, intent: .defaultIntent)!
}

/// Centred labels as premultiplied RGBA at `scale` times the size.
func drawLabels(_ s: Skin, scale: Int) -> [UInt8] {
    let w = s.width * scale, h = s.height * scale
    var px = [UInt8](repeating: 0, count: w * h * 4)
    px.withUnsafeMutableBytes { raw in
        let ctx = CGContext(data: raw.baseAddress, width: w, height: h, bitsPerComponent: 8, bytesPerRow: w * 4,
                            space: CGColorSpace(name: CGColorSpace.sRGB)!, bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue)!
        NSGraphicsContext.saveGraphicsState()
        NSGraphicsContext.current = NSGraphicsContext(cgContext: ctx, flipped: false)
        ctx.scaleBy(x: CGFloat(scale), y: CGFloat(scale))
        for l in s.labels {
            let font = NSFont(name: l.bold ? "HelveticaNeue-Medium" : "HelveticaNeue", size: CGFloat(l.size)) ?? .systemFont(ofSize: CGFloat(l.size))
            let c = NSColor(srgbRed: CGFloat((l.colour >> 16) & 255) / 255, green: CGFloat((l.colour >> 8) & 255) / 255,
                            blue: CGFloat(l.colour & 255) / 255, alpha: 1)
            let str = NSAttributedString(string: l.text, attributes: [.font: font, .foregroundColor: c, .kern: l.tracking])
            let b = str.size()
            str.draw(at: NSPoint(x: CGFloat(l.x) - (b.width - l.tracking) / 2, y: CGFloat(s.height) - CGFloat(l.y) - b.height / 2))
        }
        if let b = s.badge {
            let k = b.width / b.viewWidth, h = b.viewHeight * k
            func draw(_ colour: String, _ dx: Float, _ dy: Float) {
                let svg = "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"\(b.viewWidth)\" height=\"\(b.viewHeight)\"><path fill=\"\(colour)\" d=\"\(b.path)\"/></svg>"
                guard let image = NSImage(data: Data(svg.utf8)) else { fatalError("cannot read the badge of \(s.id)") }
                image.draw(in: NSRect(x: CGFloat(b.x - b.width / 2 + dx), y: CGFloat(Float(s.height) - b.y - h / 2 - dy), width: CGFloat(b.width), height: CGFloat(h)))
            }
            for i in 1...4 { draw("#17181A", Float(i) * 0.5, Float(i) * 0.9) }     // its thickness, in shadow
            draw("#FFFFFF", -0.5, -0.7)                                           // lit edge
            draw("#D6D8DB", 0, 0)
        }
        NSGraphicsContext.restoreGraphicsState()
    }
    return px
}

// MARK: Building blocks

let black = Material.plastic(0x121214, spec: 0.12, gloss: 30)
let void = Material(colour: { _ in V3(repeating: 0.0015) }, spec: 0.01)

/// The funnel that leads from the front to the glass, and the dark gap around the tube.
func funnel(_ o: Rect, _ width: Float, _ m: Material, radius: Float, bulge: Float, slope: Float = 0.75) -> [Layer] {
    [Layer(shape: .box(o.inset(-width), radius + width * 0.6, bulge: bulge * 0.6), material: m, bevel: width, slope: -slope, power: 0.35, inner: 0.35, innerSize: width * 0.8),
     Layer(shape: .box(o.inset(-5), radius + 4, bulge: bulge), material: void)]
}

func knob(_ x: Float, _ y: Float, _ r: Float, body: Material, cap: Material, angle: Float, mark: UInt32 = 0xF0F0F0, ribs: Float = 0) -> [Layer] {
    var side = body
    if ribs > 0 {
        side.tilt = { p in
            let q = p - V2(x, y), a = atan2f(q.y, q.x), k = cosf(a * ribs) * 0.55
            return V2(-sinf(a), cosf(a)) * k
        }
    }
    return [Layer(shape: .circle(x, y, r), material: side, bevel: r * 0.22, slope: 1.1, power: 0.8, shadow: 0.65, shadowSize: r * 0.42),
            Layer(shape: .circle(x, y, r * 0.76), material: cap, bevel: r * 0.10, slope: 0.7, shadow: 0.25, shadowSize: r * 0.08),
            Layer(shape: .pointer(x, y, from: r * 0.34, to: r * 0.66, width: max(r * 0.07, 4), angle: angle), material: .plastic(mark))]
}

func button(_ r: Rect, _ m: Material, radius: Float = 6, well: Bool = true) -> [Layer] {
    (well ? [Layer(shape: .box(r.inset(-5), radius + 4), material: void)] : [])
        + [Layer(shape: .box(r, radius), material: m, bevel: 7, slope: 0.8, shadow: well ? 0 : 0.45, shadowSize: 10)]
}

func lamp(_ x: Float, _ y: Float, _ r: Float, _ hex: UInt32) -> [Layer] {
    [Layer(shape: .circle(x, y, r + 3), material: void), Layer(shape: .circle(x, y, r), material: .lamp(hex), bevel: r, slope: 0.7)]
}

func screw(_ x: Float, _ y: Float, _ r: Float, _ angle: Float) -> [Layer] {
    [Layer(shape: .circle(x, y, r), material: .chrome(0xA8A9AC), bevel: r * 0.5, slope: 0.6, shadow: 0.5, shadowSize: 8),
     Layer(shape: .pointer(x, y, from: -r * 0.55, to: r * 0.55, width: r * 0.24, angle: angle), material: void),
     Layer(shape: .pointer(x, y, from: -r * 0.55, to: r * 0.55, width: r * 0.24, angle: angle + .pi / 2), material: void)]
}

/// Openings are 1.28:1, between the Spectrum's picture (1.25) and the NES's (1.31).
func opening(_ x: Float, _ y: Float, _ w: Float) -> Rect { Rect(x, y, w, (w / 1.28).rounded()) }

// MARK: The skins

func walnutConsole() -> Skin {
    let o = opening(150, 170, 1330), H = 1390
    let W: Float = 2048
    let silver = Material.brushed(0xC9C4B8)
    var l: [Layer] = [
        Layer(shape: .box(Rect(0, 0, W, Float(H)), 34), material: .walnut, bevel: 26, slope: 0.9),
        Layer(shape: .box(Rect(58, 58, W - 116, Float(H) - 116), 26), material: .chrome(0xD9CFB4), bevel: 7, slope: 0.9, shadow: 0.5, shadowSize: 16),
        Layer(shape: .box(Rect(70, 70, W - 140, Float(H) - 140), 18), material: .plastic(0x241B15, spec: 0.12), inner: 0.5, innerSize: 18),
    ]
    l += [Layer(shape: .box(o.inset(-58), 120, bulge: 0.05), material: .chrome(0xCFCBC0), bevel: 9, slope: 1, shadow: 0.6, shadowSize: 18)]
    l += funnel(o, 48, .plastic(0x1B1714, spec: 0.15, gloss: 34), radius: 85, bulge: 0.075)
    // Control panel.
    let p = Rect(1572, 122, 370, Float(H) - 244)
    l += [Layer(shape: .box(p, 14), material: silver, bevel: 6, slope: 0.8, shadow: 0.5, shadowSize: 14)]
    let cx = p.centre.x
    var labels: [Label] = []
    for (i, cy) in [Float(300), 590].enumerated() {
        l += [Layer(shape: .circle(cx, cy, 138), material: .plastic(0x1A1512, spec: 0.2, gloss: 40), bevel: 8, slope: -0.8, inner: 0.4, innerSize: 12)]
        l += knob(cx, cy, 84, body: .chrome(0xC9C5BB), cap: .brushed(0xD8D3C6), angle: i == 0 ? 1.05 : -0.7, mark: 0x2A2018, ribs: 36)
        let names = i == 0 ? (2...13).map(String.init) : ["14", "20", "26", "32", "38", "44", "50", "56", "62", "68", "74", "80"]
        for (n, t) in names.enumerated() {
            let a = Float(n) / 12 * 2 * .pi
            labels.append(Label(text: t, x: cx + sinf(a) * 112, y: cy - cosf(a) * 112, size: 21, colour: 0xEDE3C8, tracking: 0))
        }
        labels.append(Label(text: i == 0 ? "VHF" : "UHF", x: p.x + 46, y: cy - 128, size: 22, colour: 0x3A2E22))
    }
    for (i, t) in ["VOLUME", "COLOUR", "TINT"].enumerated() {
        let x = cx + Float(i - 1) * 108
        l += knob(x, 812, 36, body: .chrome(0xB9B4A8), cap: .plastic(0x2A211A, spec: 0.2), angle: Float(i) * 0.5 - 0.6, mark: 0xEDE3C8)
        labels.append(Label(text: t, x: x, y: 870, size: 17, colour: 0x3A2E22, tracking: 0.8))
    }
    let g = Rect(p.x + 34, 910, p.w - 68, 310)
    l += [Layer(shape: .slots(g, pitch: 22, slot: 11), material: void)]
    labels.append(Label(text: "SOLID STATE COLOUR", x: o.centre.x, y: Float(H) - 87, size: 20, colour: 0xCDBB92, tracking: 7))
    return Skin(id: "walnut-console", title: "Walnut Console TV (1970s)", width: 2048, height: H, opening: o, radius: 85, bulge: 0.075, layers: l, labels: labels)
}

func portable() -> Skin {
    let o = opening(150, 160, 1340), H = 1370, W: Float = 2048
    let shell = Material.plastic(0xD9481C, spec: 0.16, gloss: 40, grain: 0.012)
    var l: [Layer] = [
        Layer(shape: .box(Rect(0, 0, W, Float(H)), 150), material: shell, bevel: 74, slope: 1.0, power: 1.4),
        Layer(shape: .box(Rect(64, 64, W - 128, Float(H) - 128), 104), material: .plastic(0x19191B, spec: 0.14, gloss: 34), bevel: 12, slope: -0.9, inner: 0.45, innerSize: 22),
    ]
    l += funnel(o, 44, .plastic(0x101012, spec: 0.16, gloss: 40), radius: 105, bulge: 0.09)
    let cx: Float = 1762
    l += [Layer(shape: .holes(Rect(1610, 150, 304, 420), pitch: 26, radius: 8), material: void, bevel: 3, slope: -0.9)]
    // Tuning scale.
    let s = Rect(1622, 620, 280, 84)
    l += [Layer(shape: .box(s, 10), material: .plastic(0xEFE7D2, spec: 0.2), bevel: 6, slope: -0.8, inner: 0.4, innerSize: 12),
          Layer(shape: .box(Rect(1777, 626, 5, 72), 2), material: .plastic(0xD9281C))]
    var labels = [Label(text: "21  28  35  42  50  58  68", x: cx, y: 648, size: 18, colour: 0x2A2A2A, tracking: 0),
                  Label(text: "2    3    4    5   ·   8   10   12", x: cx, y: 680, size: 18, colour: 0xB03A18, tracking: 0)]
    l += knob(cx, 860, 104, body: .plastic(0x2A2A2D, spec: 0.2, gloss: 36), cap: .brushed(0xCFCFD2), angle: 0.6, mark: 0xD9481C, ribs: 40)
    labels.append(Label(text: "TUNING", x: cx, y: 990, size: 20, colour: 0xE6E1D6, tracking: 3))
    for (i, t) in ["VOLUME", "BRIGHT"].enumerated() {
        let x = cx + (i == 0 ? -78 : 78)
        l += knob(x, 1082, 48, body: .plastic(0x2A2A2D, spec: 0.2), cap: .brushed(0xCFCFD2), angle: i == 0 ? -0.5 : 0.3, mark: 0x222222, ribs: 26)
        labels.append(Label(text: t, x: x, y: 1154, size: 17, colour: 0xE6E1D6))
    }
    l += lamp(cx, 1212, 9, 0xFF3A20)
    return Skin(id: "orange-portable", title: "Orange Portable TV (1970s)", width: 2048, height: H, opening: o, radius: 105, bulge: 0.09, layers: l, labels: labels)
}

func blackLivingRoom() -> Skin {
    let o = opening(214, 128, 1620), H = 1670, W: Float = 2048
    let shell = Material.plastic(0x2B2C30, spec: 0.10, gloss: 16, grain: 0.05)
    var l: [Layer] = [
        Layer(shape: .box(Rect(0, 0, W, Float(H)), 40), material: shell, bevel: 30, slope: 1),
        Layer(shape: .box(Rect(112, 44, W - 224, 1430), 34), material: .plastic(0x17181A, spec: 0.12, gloss: 26, grain: 0.03), bevel: 14, slope: -0.9, inner: 0.3, innerSize: 18),
    ]
    l += funnel(o, 56, .plastic(0x0E0E10, spec: 0.18, gloss: 40), radius: 42, bulge: 0.02)
    for x in [Float(34), W - 34 - 48] { l += [Layer(shape: .slots(Rect(x, 150, 48, 1200), pitch: 20, slot: 9), material: void)] }
    // Lower strip with the door of the front controls.
    l += [Layer(shape: .box(Rect(112, 1500, 1824, 118), 12), material: .plastic(0x232428, spec: 0.13, gloss: 26, grain: 0.03), bevel: 7, slope: 0.8, shadow: 0.5, shadowSize: 10),
          Layer(shape: .box(Rect(720, 1514, 608, 90), 8), material: .plastic(0x2A2B30, spec: 0.14, gloss: 26, grain: 0.03), bevel: 5, slope: 0.7, shadow: 0.7, shadowSize: 5),
          Layer(shape: .box(Rect(984, 1592, 80, 5), 2), material: void)]
    l += button(Rect(160, 1530, 104, 58), .plastic(0x3A3B40, spec: 0.16), radius: 8)
    l += lamp(310, 1559, 9, 0xFF2A18)
    for i in 0..<4 { l += button(Rect(1480 + Float(i) * 104, 1540, 78, 38), .plastic(0x3A3B40, spec: 0.16), radius: 8) }
    let ink: UInt32 = 0xB9BCC4
    var labels = [Label(text: "POWER", x: 212, y: 1514, size: 14, colour: ink), Label(text: "STANDBY", x: 372, y: 1560, size: 14, colour: ink),
                  Label(text: "APERTURE GRILLE  COLOUR", x: 1024, y: 1553, size: 19, colour: 0xA4A7B0, bold: false, tracking: 5)]
    for (i, t) in ["– VOL", "VOL +", "– PROG", "PROG +"].enumerated() { labels.append(Label(text: t, x: 1519 + Float(i) * 104, y: 1524, size: 14, colour: ink, tracking: 0.5)) }
    return Skin(id: "black-aperture-grille", title: "Black Trinitron-Style TV (1990s)", width: 2048, height: H, opening: o, radius: 42, bulge: 0.02, layers: l, labels: labels)
}

func silverFlat() -> Skin {
    let o = opening(324, 112, 1400), H = 1440, W: Float = 2048
    let silver = Material.plastic(0xB4B8BE, spec: 0.22, gloss: 22, grain: 0.03)
    var l: [Layer] = [
        Layer(shape: .box(Rect(0, 0, W, Float(H)), 58), material: silver, bevel: 40, slope: 0.9, power: 1.3),
    ]
    for x in [Float(48), W - 48 - 176] {
        l += [Layer(shape: .box(Rect(x, 84, 176, 1130), 26), material: .plastic(0x8E9299, spec: 0.18), bevel: 9, slope: -0.8, inner: 0.35, innerSize: 14),
              Layer(shape: .holes(Rect(x + 12, 100, 152, 1098), pitch: 17, radius: 5.2), material: void)]
    }
    l += [Layer(shape: .box(o.inset(-52), 30), material: .plastic(0x1C1D20, spec: 0.2, gloss: 44), bevel: 8, slope: 0.8, shadow: 0.55, shadowSize: 16)]
    l += funnel(o, 26, .plastic(0x0C0C0E, spec: 0.2, gloss: 44), radius: 14, bulge: 0)
    // A shallow crease above the control strip.
    l += [Layer(shape: .box(Rect(48, 1288, W - 96, 5), 2), material: .plastic(0x55585E)),
          Layer(shape: .box(Rect(48, 1293, W - 96, 3), 1), material: .plastic(0xE9ECF0))]
    l += [Layer(shape: .circle(1024, 1362, 36), material: .chrome(0xC9CDD4), bevel: 9, slope: 0.9, shadow: 0.5, shadowSize: 12),
          Layer(shape: .circle(1024, 1362, 25), material: .plastic(0xA9AEB6, spec: 0.3, gloss: 40), bevel: 8, slope: -0.5)]
    for i in 0..<6 {
        let x = (i < 3 ? 640 : 1160) + Float(i % 3) * 92
        l += button(Rect(x, 1348, 66, 26), .plastic(0xC6CAD0, spec: 0.3, gloss: 40), radius: 13, well: false)
    }
    l += lamp(1100, 1362, 6, 0x38E05A)
    let ink: UInt32 = 0x3C4047
    var labels = [Label(text: "FLAT TUBE", x: 236, y: 1362, size: 26, colour: ink, tracking: 6),
                  Label(text: "100 Hz  DIGITAL", x: 1800, y: 1362, size: 20, colour: ink, bold: false, tracking: 3)]
    for (i, t) in ["MENU", "– VOL", "VOL +", "– CH", "CH +", "INPUT"].enumerated() {
        labels.append(Label(text: t, x: (i < 3 ? 673 : 1193) + Float(i % 3) * 92, y: 1326, size: 15, colour: ink, tracking: 0.5))
    }
    return Skin(id: "silver-flat", title: "Silver Flat-Screen TV (2000s)", width: 2048, height: H, opening: o, radius: 14, bulge: 0, layers: l, labels: labels)
}

func broadcast() -> Skin {
    let o = opening(234, 104, 1580), H = 1640, W: Float = 2048
    let steel = Material.plastic(0x5B6068, spec: 0.16, gloss: 14, grain: 0.07)
    var l: [Layer] = [
        // Rack ears behind the front.
        Layer(shape: .box(Rect(0, 30, W, Float(H) - 60), 8), material: .plastic(0x474B52, spec: 0.2, gloss: 14, grain: 0.06), bevel: 5, slope: 0.8),
        Layer(shape: .box(Rect(104, 0, W - 208, Float(H)), 14), material: steel, bevel: 11, slope: 0.9, shadow: 0.6, shadowSize: 14),
    ]
    for x in [Float(52), W - 52] { for y in [Float(130), 560, 1080, 1510] {
        l += [Layer(shape: .box(Rect(x - 30, y - 15, 60, 30), 15), material: void, bevel: 3, slope: -0.8)] + screw(x, y, 20, y * 0.7 + x)
    } }
    l += [Layer(shape: .box(o.inset(-66), 40), material: .plastic(0x1A1B1E, spec: 0.14, gloss: 26, grain: 0.03), bevel: 9, slope: -0.9, inner: 0.3, innerSize: 14)]
    l += funnel(o, 44, .plastic(0x0D0D0F, spec: 0.16, gloss: 34), radius: 46, bulge: 0.025)
    // Control strip.
    l += [Layer(shape: .box(Rect(150, 1420, W - 300, 190), 8), material: .plastic(0x26282C, spec: 0.14, gloss: 24, grain: 0.03), bevel: 6, slope: -0.8, inner: 0.35, innerSize: 12)]
    let ink: UInt32 = 0xD5D8DE
    var labels: [Label] = []
    for (i, t) in ["VOLUME", "PHASE", "CHROMA", "BRIGHT", "CONTRAST", "APERTURE"].enumerated() {
        let x = 236 + Float(i) * 124
        l += knob(x, 1526, 37, body: .plastic(0x3C3E44, spec: 0.2, gloss: 30), cap: .plastic(0x4A4D54, spec: 0.22, gloss: 34), angle: [-0.8, 0, 0, 0.2, 0.5, -1.4][i], ribs: 24)
        labels.append(Label(text: t, x: x, y: 1452, size: 15.5, colour: ink, tracking: 0.6))
    }
    let lit: [Int: UInt32] = [2: 0x7CFF6A, 5: 0xFFC24A]
    for (i, t) in ["LINE A", "LINE B", "RGB", "EXT SYNC", "BLUE ONLY", "16:9", "UNDER", "DEGAUSS"].enumerated() {
        let x = 1000 + Float(i % 8) * 92
        var m = Material.plastic(0x8D9199, spec: 0.2, gloss: 30)
        if i == 2 { m = .lamp(lit[2]!, 0.25) }
        l += button(Rect(x - 32, 1500, 64, 52), m, radius: 5)
        labels.append(Label(text: t, x: x, y: 1476, size: 13.5, colour: ink, tracking: 0))
    }
    l += button(Rect(1766, 1496, 92, 60), .plastic(0x55585F, spec: 0.2), radius: 5)
    l += lamp(1812, 1580, 7, 0x44F060)
    labels += [Label(text: "POWER", x: 1812, y: 1452, size: 15.5, colour: ink, tracking: 0.6),
               Label(text: "INPUT SELECT", x: 1322, y: 1444, size: 14, colour: 0x9EA3AD, tracking: 3)]
    // Tally light over the screen.
    l += [Layer(shape: .box(Rect(964, 14, 120, 16), 5), material: .lamp(0x8A1410, 0.15), bevel: 4, slope: 0.6, shadow: 0.4, shadowSize: 6)]
    return Skin(id: "broadcast-monitor", title: "Broadcast Studio Monitor", width: 2048, height: H, opening: o, radius: 46, bulge: 0.025, layers: l, labels: labels)
}

func rgbMonitor() -> Skin {
    let o = opening(234, 206, 1580), H = 1650, W: Float = 2048
    let steel = Material.plastic(0xC9BFA6, spec: 0.12, gloss: 16, grain: 0.05)
    var l: [Layer] = [
        Layer(shape: .box(Rect(0, 0, W, Float(H)), 22), material: steel, bevel: 16, slope: 1),
        Layer(shape: .box(Rect(56, 56, W - 112, Float(H) - 112), 30), material: .plastic(0x232325, spec: 0.12, gloss: 20, grain: 0.06), bevel: 12, slope: 0.9, shadow: 0.55, shadowSize: 14),
    ]
    l += funnel(o, 100, .plastic(0x1A1A1C, spec: 0.13, gloss: 26, grain: 0.04), radius: 80, bulge: 0.06, slope: 0.6)
    l += [Layer(shape: .box(Rect(128, 1548, 300, 34), 4), material: .brushed(0xC8C8CA), bevel: 3, slope: 0.7, shadow: 0.4, shadowSize: 5)]
    l += lamp(1880, 1565, 11, 0xFF2C18)
    for (x, y) in [(Float(28), Float(28)), (W - 28, 28), (28, Float(H) - 28), (W - 28, Float(H) - 28)] { l += screw(x, y, 13, x + y) }
    let stripes: [UInt32] = [0xD8261C, 0xE8C81E, 0x2FA53A, 0x2A7FD0]
    for (i, c) in stripes.enumerated() { l += [Layer(shape: .box(Rect(452 + Float(i) * 22, 1548, 14, 34), 2), material: .plastic(c, spec: 0.15))] }
    return Skin(id: "rgb-monitor", title: "8-Bit RGB Monitor (1980s)", width: 2048, height: H, opening: o, radius: 80, bulge: 0.06, layers: l,
                labels: [Label(text: "RGB COLOUR MONITOR", x: 278, y: 1565, size: 20, colour: 0x1E1E20, tracking: 1.5),
                         Label(text: "ON", x: 1836, y: 1565, size: 18, colour: 0xC9C9CC)])
}

func homeComputer() -> Skin {
    let o = opening(224, 164, 1600), H = 1730, W: Float = 2048
    let shell = Material.plastic(0xCDBFA2, spec: 0.10, gloss: 18, grain: 0.035)
    var l: [Layer] = [
        Layer(shape: .box(Rect(0, 0, W, Float(H)), 46), material: shell, bevel: 34, slope: 1),
        Layer(shape: .box(Rect(74, 62, W - 148, 1452), 44), material: .plastic(0xC2B394, spec: 0.10, gloss: 18, grain: 0.035), bevel: 12, slope: -0.8, inner: 0.25, innerSize: 14),
    ]
    l += funnel(o, 88, .plastic(0x4A4338, spec: 0.12, gloss: 24, grain: 0.03), radius: 72, bulge: 0.05, slope: 0.65)
    l += [Layer(shape: .box(o.inset(-24), 84, bulge: 0.045), material: .plastic(0x151412, spec: 0.14, gloss: 30), bevel: 22, slope: -0.8, power: 0.4),
          Layer(shape: .box(o.inset(-5), 76, bulge: 0.05), material: void)]
    // Flap over the picture controls, with finger dip.
    l += [Layer(shape: .box(Rect(560, 1554, 1090, 128), 10), material: .plastic(0xC9BA9C, spec: 0.11, gloss: 20, grain: 0.035), bevel: 8, slope: 0.8, shadow: 0.55, shadowSize: 8),
          Layer(shape: .box(Rect(1020, 1650, 170, 24), 12), material: .plastic(0xB4A587, spec: 0.1), bevel: 10, slope: -0.9, inner: 0.35, innerSize: 10)]
    l += [Layer(shape: .slots(Rect(96, 1566, 400, 104), pitch: 26, slot: 9), material: .plastic(0x3E372B, spec: 0.05), bevel: 4, slope: -0.8)]
    l += button(Rect(1806, 1572, 124, 92), .plastic(0xB9AA8B, spec: 0.14, gloss: 26), radius: 10)
    l += lamp(1740, 1618, 10, 0x46F05A)
    return Skin(id: "home-computer-monitor", title: "Home Computer Monitor (1980s)", width: 2048, height: H, opening: o, radius: 72, bulge: 0.05, layers: l,
                labels: [Label(text: "COLOUR  MONITOR", x: 1105, y: 1606, size: 24, colour: 0x5B4F3A, tracking: 8),
                         Label(text: "POWER", x: 1740, y: 1578, size: 15, colour: 0x5B4F3A)])
}

func vgaMonitor() -> Skin {
    let o = opening(204, 176, 1640), H = 1740, W: Float = 2048
    let shell = Material.plastic(0xD8D4C6, spec: 0.12, gloss: 20, grain: 0.03)
    var l: [Layer] = [
        Layer(shape: .box(Rect(0, 0, W, Float(H)), 92, bulge: 0.012), material: shell, bevel: 60, slope: 0.95, power: 1.3),
    ]
    l += funnel(o, 108, .plastic(0xCFCABB, spec: 0.12, gloss: 22, grain: 0.03), radius: 52, bulge: 0.03, slope: 0.6)
    l += [Layer(shape: .box(o.inset(-20), 60, bulge: 0.028), material: .plastic(0x1B1B1C, spec: 0.14, gloss: 30), bevel: 18, slope: -0.8, power: 0.4),
          Layer(shape: .box(o.inset(-5), 56, bulge: 0.03), material: void)]
    // On-screen menu buttons, power button and light.
    l += [Layer(shape: .box(Rect(724, 1602, 600, 66), 33), material: .plastic(0xCBC6B7, spec: 0.12), bevel: 9, slope: -0.8, inner: 0.25, innerSize: 10)]
    for i in 0..<5 { l += button(Rect(760 + Float(i) * 110, 1618, 88, 34), .plastic(0xDEDACE, spec: 0.16, gloss: 26), radius: 17, well: false) }
    l += [Layer(shape: .circle(1800, 1634, 45), material: .plastic(0xB7B2A4, spec: 0.12), bevel: 8, slope: -0.9),
          Layer(shape: .circle(1800, 1634, 36), material: .plastic(0xDEDACE, spec: 0.16, gloss: 26), bevel: 12, slope: 0.7, shadow: 0.3, shadowSize: 6)]
    l += lamp(1710, 1634, 9, 0x46F05A)
    let ink: UInt32 = 0x6C685C
    var labels = [Label(text: "15 INCH COLOUR", x: 340, y: 1634, size: 26, colour: ink, tracking: 3)]
    for (i, t) in ["MENU", "–", "+", "SELECT", "DEGAUSS"].enumerated() { labels.append(Label(text: t, x: 804 + Float(i) * 110, y: 1635, size: i == 1 || i == 2 ? 26 : 14, colour: ink, tracking: 0.3)) }
    return Skin(id: "vga-monitor", title: "Beige PC Monitor (1990s)", width: 2048, height: H, opening: o, radius: 52, bulge: 0.03, layers: l, labels: labels)
}

/// Львів, 1984–1991. After the factory's picture: brown front, dark control column.
func elektron() -> Skin {
    let o = opening(164, 166, 1316), H = 1392, W: Float = 2048
    let front = Material.plastic(0x8A7565, spec: 0.10, gloss: 18, grain: 0.10)
    let dark = Material.plastic(0x3B3533, spec: 0.10, gloss: 18, grain: 0.08)
    var l: [Layer] = [
        Layer(shape: .box(Rect(0, 0, W, Float(H)), 36), material: front, bevel: 40, slope: 0.8, power: 0),
        Layer(shape: .box(Rect(62, 78, 1504, 1196), 26), material: void),
        Layer(shape: .box(Rect(72, 88, 1484, 1176), 20), material: .plastic(0x4A4544, spec: 0.12, gloss: 22, grain: 0.06), bevel: 8, slope: 0.7),
    ]
    l += funnel(o, 46, .plastic(0x1C1B1C, spec: 0.22, gloss: 44), radius: 66, bulge: 0.05)
    // The column on the right runs to the edge of the front.
    let x0: Float = 1572, x1: Float = 2010, cw = x1 - x0
    l += [Layer(shape: .box(Rect(x0, 162, cw, 1016), 4), material: void),
          Layer(shape: .box(Rect(x0, 168, 326, 64), 3), material: dark, bevel: 4, slope: 0.6),
          Layer(shape: .box(Rect(1906, 168, 98, 64), 4), material: .plastic(0x2E2A29, spec: 0.14, gloss: 26), bevel: 6, slope: 0.9),
          Layer(shape: .box(Rect(x0, 238, cw, 220), 3), material: dark, bevel: 4, slope: 0.6),
          Layer(shape: .box(Rect(x0, 464, cw, 100), 3), material: dark, bevel: 4, slope: 0.6)]
    let white: UInt32 = 0xE9E6E0
    var labels: [Label] = [Label(text: "I", x: 1955, y: 200, size: 17, colour: white, tracking: 0)]
    l += [Layer(shape: .arc(1955, 200, 12, width: 3, reach: .pi), material: .plastic(white))]
    // Ruby push buttons: a dark glossy rim around a cylindrical recess with a flat, lighter
    // bottom, whose turned surface gives a sheen across it. The chosen programme glows.
    for i in 0..<8 {
        let x = 1619 + Float(i) * 49.5, y: Float = 299, lit = i == 0
        let floor = rgb(lit ? 0xFF3A28 : 0x7E1020), sheen = rgb(lit ? 0xFF8A70 : 0xC03444)
        let bottom = Material(colour: { p in
            let q = p - V2(x, y), along = abs(q.x * 0.707 - q.y * 0.707) / max(len(q), 0.5)
            return mix(floor, sheen, 0.55 * powf(along, 10))
        }, spec: 0.05, gloss: 30, glow: lit ? 0.75 : 0.12)
        let rim = Material(colour: { _ in rgb(lit ? 0x9A1410 : 0x3C0610) }, spec: 0.16, gloss: 60, glow: lit ? 0.25 : 0)
        let glint = Material.lamp(lit ? 0xFFE0D8 : 0xE6CDD4, 0.2)
        l += [Layer(shape: .circle(x, y, 20.5), material: dark, bevel: 2.5, slope: -0.8),
              Layer(shape: .circle(x, y, 17.8), material: void),
              Layer(shape: .circle(x, y, 17), material: rim, bevel: 6, slope: 1),
              Layer(shape: .circle(x, y, 11.4), material: .plastic(lit ? 0x6A0C0A : 0x1C0207, spec: 0.12, gloss: 50, grain: 0), bevel: 2, slope: -1.2),
              Layer(shape: .circle(x, y, 10), material: bottom, inner: lit ? 0.35 : 0.65, innerSize: 6),
              Layer(shape: .pointer(x + 8.8, y - 11, from: -2, to: 2, width: 2.3, angle: 2.25), material: glint),
              Layer(shape: .pointer(x - 7.8, y + 8, from: -2, to: 2, width: 2, angle: 2.25), material: glint)]
        labels.append(Label(text: String(i + 1), x: x, y: 264, size: 19, colour: white, tracking: 0))
    }
    // The volume is almost at its minimum.
    // Knobs: a disc with a beak, a grip from the beak across the disc, and a white line at its end.
    let ebony = Material.plastic(0x161415, spec: 0.20, gloss: 38, grain: 0.03)
    for (i, angle) in [Float(1.08), 1.24, 0.46, -2.2].enumerated() {
        let x = 1640 + Float(i) * 101, y: Float = 396
        l += [Layer(shape: .arc(x, y, 41, width: 2.6, reach: 2.42), material: .plastic(white))]
        for side in [Float(-1), 1] {            // the ends of the scale turn outwards
            let e = V2(x + side * sinf(2.42) * 41, y - cosf(2.42) * 41)
            l += [Layer(shape: .pointer(e.x, e.y, from: 0, to: 6, width: 2.6, angle: side * 2.0), material: .plastic(white))]
        }
        l += [Layer(shape: .teardrop(x, y, 31, tip: 5, reach: 39, angle: angle), material: ebony, bevel: 7, slope: 1, shadow: 0.6, shadowSize: 10),
              Layer(shape: .circle(x, y, 25), material: ebony, bevel: 6, slope: -0.45),
              Layer(shape: .pointer(x, y, from: -26, to: 18, width: 21, angle: angle), material: .plastic(0x1F1B1C, spec: 0.22, gloss: 34), bevel: 10.5, slope: 0.75, power: 1, shadow: 0.35, shadowSize: 6),
              Layer(shape: .pointer(x, y, from: 9, to: 28, width: 3.6, angle: angle), material: .lamp(0xF4F2EE, 0.1))]
    }
    // Their symbols: colour, contrast, brightness, volume; and the mains switch on the first.
    l += [Layer(shape: .circle(1640, 339, 9), material: .plastic(white))]
    for k in 0..<3 { let a = Float(k) * 2 * .pi / 3; l += [Layer(shape: .circle(1640 + sinf(a) * 4.3, 339 - cosf(a) * 4.3, 2.7), material: dark)] }
    labels += [Label(text: "◑", x: 1741, y: 339, size: 20, colour: white, tracking: 0), Label(text: "♪", x: 1943, y: 338, size: 22, colour: white, tracking: 0)]
    l += [Layer(shape: .arc(1842, 339, 5, width: 2, reach: .pi), material: .plastic(white))]
    for k in 0..<8 { l += [Layer(shape: .pointer(1842, 339, from: 8, to: 11, width: 1.8, angle: Float(k) * .pi / 4), material: .plastic(white))] }
    l += [Layer(shape: .pointer(1617, 445, from: -4.5, to: 4.5, width: 2, angle: 0), material: .plastic(white)),
          Layer(shape: .arc(1638, 446, 4.5, width: 2, reach: .pi), material: .plastic(white)),
          Layer(shape: .pointer(1638, 440, from: -11, to: 8, width: 2, angle: 1.85), material: .plastic(white))]
    for (i, c) in [UInt32(0xE0402C), 0x9CC04A, 0x6CB8E0].enumerated() {
        l += [Layer(shape: .box(Rect(1602 + Float(i) * 31, 525, 25, 9), 3), material: .plastic(c, spec: 0.15))]
    }
    labels += [Label(text: "Електрон", x: 1868, y: 502, size: 37, colour: 0xF2EFEA, tracking: 1), Label(text: "Ц-380 Д", x: 1909, y: 537, size: 19, colour: 0xF2EFEA, tracking: 1.5)]
    // Louvres over the loudspeaker.
    let pitch: Float = 608 / 32
    for i in 0..<32 { l += [Layer(shape: .box(Rect(x0, 570 + Float(i) * pitch, cw, pitch - 5), 2), material: dark, bevel: 5, slope: 0.9)] }
    // Two 5-pin DIN sockets at the bottom of a bore: a nickel shell, a dark gap and a black insert
    // with a notch for the key. A contact is a round hole with a slit through it, in line with the
    // centre, and the tips of its two springs shine at the ends of the slit. The contacts are on a
    // half circle on the left socket, and like the five of a die on the right.
    for x in [Float(1842), 1938] {
        let y: Float = 1232, cy = y + 2
        l += [Layer(shape: .circle(x, y, 32), material: front, bevel: 4, slope: -1.5),
              Layer(shape: .circle(x, y, 30), material: .plastic(0x4A3E36, spec: 0.06), bevel: 8, slope: -1.8, power: 0.3, inner: 1, innerSize: 20),
              Layer(shape: .circle(x, cy, 24), material: void),
              Layer(shape: .circle(x, cy, 23.4), material: .chrome(0xBDB9B2), bevel: 2, slope: 0.6, inner: 0.75, innerSize: 18),
              Layer(shape: .circle(x, cy, 21.4), material: void),
              Layer(shape: .circle(x, cy, 18.9), material: .plastic(0x2E2C30, spec: 0.08, gloss: 20, grain: 0.05), bevel: 1.2, slope: 0.6, inner: 0.8, innerSize: 18),
              Layer(shape: .box(Rect(x - 3.6, cy + 13.6, 7.2, 7), 0.8), material: void)]
        let halfCircle = (0..<5).map { k in let a = Float(k) * .pi / 4; return V2(-cosf(a) * 11.4, -sinf(a) * 11.4) }
        let die = [V2(-8, -8), V2(8, -8), V2(0, 0), V2(-8, 8), V2(8, 8)]
        for offset in x < 1900 ? halfCircle : die {
            let c = V2(x, cy) + offset, angle = len(offset) > 0 ? atan2f(offset.x, -offset.y) : 0
            l += [Layer(shape: .circle(c.x, c.y, 2.8), material: void),
                  Layer(shape: .pointer(c.x, c.y, from: -4.9, to: 4.9, width: 2, angle: angle), material: void)]
            for turn in [Float(0), .pi] {
                l += [Layer(shape: .pointer(c.x, c.y, from: 3.3, to: 4.4, width: 1.1, angle: angle + turn), material: .lamp(0x857F74, 0.03))]
            }
        }
    }
    return Skin(id: "elektron-c380d", title: "Електрон Ц-380Д (1980s)", width: 2048, height: H, opening: o, radius: 66, bulge: 0.05, layers: l, labels: labels)
}

/// Москва, from 1978. The red one, with its handle folded back.
func yunist() -> Skin {
    let o = opening(196, 168, 1408), H = 1770, W: Float = 1800
    let red = Material.plastic(0xD81E1A, spec: 0.14, gloss: 34, grain: 0.012)
    let redPart = Material.plastic(0xE02A22, spec: 0.18, gloss: 40, grain: 0.01)
    var l: [Layer] = [
        // The lower part stands back a little behind the frame of the screen.
        Layer(shape: .box(Rect(34, 1300, W - 68, Float(H) - 1300), 60), material: red, bevel: 34, slope: 0.9, power: 1.2),
        Layer(shape: .box(Rect(0, 0, W, 1408), 54), material: red, bevel: 38, slope: 1, power: 1.2, shadow: 0.55, shadowSize: 22),
        Layer(shape: .box(Rect(54, 62, W - 108, 1290), 20), material: .plastic(0x1B1C1F, spec: 0.12, gloss: 20, grain: 0.05), bevel: 8, slope: -0.8, inner: 0.35, innerSize: 12),
        Layer(shape: .box(o.inset(-62), 84, bulge: 0.02), material: .plastic(0x0B0B0D, spec: 0.25, gloss: 50), bevel: 10, slope: -0.9),
    ]
    l += funnel(o, 34, .plastic(0x0D0D10, spec: 0.25, gloss: 50), radius: 62, bulge: 0.05)
    // Loudspeaker grille: five rows of slots; the badge takes the place of three rows.
    let badge = Rect(202, 1522, 96, 112)
    for row in 0..<5 {
        let y = 1446 + Float(row) * 55, behind = y + 47 > badge.y - 8 && y < badge.y + badge.h + 8
        let x: Float = behind ? 312 : 162
        l += [Layer(shape: .slots(Rect(x, y, 774 - x, 49), pitch: 30, slot: 17, vertical: true), material: void, bevel: 3, slope: -0.8)]
    }
    l += [Layer(shape: .box(badge, 8), material: .plastic(0xE6E6E2, spec: 0.2, gloss: 34), bevel: 5, slope: 0.8, shadow: 0.5, shadowSize: 6)]
    for (i, c) in [UInt32(0xD23A30), 0x2F7FC4, 0x2F9A58].enumerated() {
        l += [Layer(shape: .box(Rect(212 + Float(i) * 26, 1534, 23, 42), 5), material: .plastic(c, spec: 0.15))]
    }
    var labels = [Label(text: "ЮНОСТЬ", x: badge.centre.x, y: 1594, size: 18, colour: 0x222222, tracking: 0.3),
                  Label(text: "Ц-401", x: badge.centre.x, y: 1616, size: 16, colour: 0x222222, tracking: 0.3)]
    // Aluminium control panel.
    l += [Layer(shape: .box(Rect(796, 1436, 866, 292), 8), material: .brushed(0xF0F1F0), bevel: 5, slope: -0.7, shadow: 0.3, shadowSize: 6)]
    let ink: UInt32 = 0x2A2A2C
    for (i, t) in ["♪", "⊗", "☼", "◐"].enumerated() {
        let x = 878 + Float(i % 2) * 158, y: Float = i < 2 ? 1532 : 1664
        l += [Layer(shape: .circle(x, y, 43), material: redPart, bevel: 10, slope: 0.9, shadow: 0.6, shadowSize: 16)]
            + knob(x, y, 34, body: redPart, cap: .plastic(0x19191B, spec: 0.2, gloss: 36), angle: [0.7, 0, -0.4, 0.3][i], ribs: 14)
        labels.append(Label(text: t, x: x, y: i < 2 ? 1466 : 1598, size: 24, colour: ink, tracking: 0))
    }
    func dial(_ x: Float, _ y: Float, _ names: [String], turn: Float) {
        l += [Layer(shape: .circle(x, y, 111), material: .chrome(0xC4C5C6), bevel: 9, slope: 0.9, shadow: 0.45, shadowSize: 10),
              Layer(shape: .circle(x, y, 100), material: .plastic(0xDCDDD9, spec: 0.2, gloss: 30), bevel: 5, slope: -0.8, inner: 0.25, innerSize: 8)]
        for (n, t) in names.enumerated() {
            let a = Float(n) / Float(names.count) * 2 * .pi + turn
            labels.append(Label(text: t, x: x + sinf(a) * 78, y: y - cosf(a) * 78, size: 23, colour: ink, tracking: 0))
        }
    }
    dial(1246, 1608, ["21", "30", "40", "50", "60"], turn: 0.5)
    l += [Layer(shape: .circle(1246, 1608, 56), material: redPart, bevel: 14, slope: 1, shadow: 0.6, shadowSize: 20)]
        + knob(1246, 1608, 44, body: redPart, cap: .plastic(0x19191B, spec: 0.2, gloss: 36), angle: 0.5, ribs: 18)
    dial(1524, 1608, ["12", "1", "2", "3", "4", "5", "6", "7", "8", "9", "10", "11"], turn: 0)
    l += [Layer(shape: .circle(1524, 1608, 54), material: .plastic(0x1A1A1C, spec: 0.2, gloss: 36), bevel: 12, slope: 1, shadow: 0.6, shadowSize: 16),
          Layer(shape: .pointer(1524, 1608, from: -50, to: 58, width: 24, angle: -0.52), material: .plastic(0x202022, spec: 0.25, gloss: 40), bevel: 11, slope: 1.1, shadow: 0.6, shadowSize: 12)]
    // Band switch.
    l += [Layer(shape: .box(Rect(1344, 1448, 82, 40), 4), material: void),
          Layer(shape: .box(Rect(1349, 1453, 40, 30), 3), material: .plastic(0x2C2C2F, spec: 0.2, gloss: 34), bevel: 6, slope: 0.9)]
    labels += [Label(text: "ДМВ", x: 1290, y: 1468, size: 24, colour: ink), Label(text: "МВ", x: 1466, y: 1468, size: 24, colour: ink)]
    return Skin(id: "yunist-c401", title: "Юність Ц-401, Red (1970s)", width: Int(W), height: H, opening: o, radius: 62, bulge: 0.05, layers: l, labels: labels)
}

/// From https://commons.wikimedia.org/wiki/File:Sony_logo.svg (public domain; trademarked).
let sonyWordmark = "m 456.0129,225.27997 c -46.41279,0 -89.42079,-13.82399 -118.09279,-39.60319 A 96.895989,96.895989 0 0 1 305.79212,112.48639 98.329588,98.329588 0 0 1 337.92011,39.551995 C 364.54411,15.359998 411.64811,0 456.0129,0 c 49.07519,0 88.37119,12.364799 118.39999,39.603195 a 97.407989,97.407989 0 0 1 31.69279,72.883195 101.52959,101.52959 0 0 1 -31.69279,73.19039 c -27.9808,25.9328 -71.9104,39.60319 -118.39999,39.60319 v -29.64479 c 24.6016,0 47.43679,-8.4992 63.38559,-24.3712 15.9488,-15.872 23.1936,-35.1232 23.1936,-58.87999 0,-22.681601 -7.9616,-43.878398 -23.1936,-58.879996 -15.744,-15.487998 -39.11679,-24.217597 -63.38559,-24.217597 -24.2688,0 -47.74399,8.652799 -63.48799,24.217597 -15.1808,15.027198 -23.04,36.300795 -23.04,58.879996 a 82.35519,82.35519 0 0 0 23.04,58.87999 c 15.744,15.6928 39.06559,24.3712 63.48799,24.3712 z M 117.12014,0 C 92.313748,0 64.128151,4.6591995 40.320154,15.359998 18.099355,25.292797 1.5754749e-4,41.241595 1.5754749e-4,67.686392 A 54.220794,54.220794 0 0 0 14.720156,104.95999 c 6.425599,5.9392 16.793599,16.0256 43.878396,21.9648 12.108798,2.55999 37.990395,6.68159 63.769588,9.39519 25.7792,2.7136 50.7648,5.12 61.0048,7.8592 8.1408,2.0736 21.83679,4.8896 21.83679,20.2496 0,15.36 -14.41279,19.968 -16.92159,20.9664 -2.5088,0.9984 -19.8144,8.9344 -50.8928,8.9344 a 216.42237,216.42237 0 0 1 -60.59519,-10.4192 c -11.596799,-4.1472 -23.756797,-9.6 -35.097596,-23.4496 a 40.268795,40.268795 0 0 1 -7.295999,-22.2208 H 6.2465567 v 78.84799 H 37.529754 v -10.67519 a 4.4543995,4.4543995 0 0 1 6.7584,-3.84 246.42557,246.42557 0 0 0 45.772794,14.79679 c 16.435202,3.4304 27.059192,5.9136 47.487992,5.9136 a 202.62398,202.62398 0 0 0 63.6416,-8.9856 111.07839,111.07839 0 0 0 37.81119,-18.66239 51.814394,51.814394 0 0 0 20.24959,-41.4976 58.060793,58.060793 0 0 0 -16.35839,-40.80639 72.012792,72.012792 0 0 0 -20.1728,-13.798402 148.60798,148.60798 0 0 0 -24.88319,-8.678399 c -16.2304,-3.967999 -52.6848,-8.934399 -70.1184,-10.675198 -18.27839,-1.8944 -49.99679,-4.5312 -62.668789,-8.447999 -3.839999,-1.2032 -11.673599,-4.9152 -11.673599,-14.003199 0,-6.476799 3.584,-11.955198 10.649599,-16.383998 C 75.26415,34.303996 97.945747,29.926396 121.60014,29.926396 a 166.98878,166.98878 0 0 1 66.7136,13.030399 72.857591,72.857591 0 0 1 15.87199,9.471999 47.718394,47.718394 0 0 1 15.6416,26.163197 h 25.2672 V 9.9583988 h -28.16 v 7.9615992 c 0,2.56 -2.56,5.939199 -7.68,3.1488 C 196.55694,14.463998 160.87054,0.17919998 117.12014,0 Z m 618.21433,12.595199 137.62558,124.185581 -1.408,-83.609586 c -0.1536,-10.982399 -2.1504,-15.564798 -14.0288,-15.564798 H 831.66726 V 12.595199 h 117.75998 v 25.011197 h -25.26719 c -12.0832,0 -12.8,3.891199 -13.0048,15.564798 l 2.1248,159.769586 h -40.32 L 714.41927,71.475192 V 171.85278 c 0.128,10.9312 0.64,16.0768 11.8784,16.0768 h 28.16 v 25.0112 H 639.02728 v -25.0112 h 27.0336 c 10.08639,0 9.67679,-9.6256 9.67679,-16.64 V 54.118394 c 0,-7.679999 -1.0752,-16.486398 -16.89599,-16.486398 h -21.9136 V 12.595199 Z M 1083.776,187.87838 a 55.859193,55.859193 0 0 0 6.9632,-0.4352 8.627199,8.627199 0 0 0 5.4272,-4.8128 28.006397,28.006397 0 0 0 0.5376,-5.4016 v -39.552 c 0,-1.3312 0,-1.3568 -1.6896,-3.456 -1.6896,-2.0992 -72.0896,-81.919986 -75.2896,-85.503986 -3.9936,-4.351999 -11.008,-11.084798 -21.68316,-11.084798 h -24.448 V 12.595199 h 137.98396 v 24.985597 h -16.64 c -3.84,0 -6.4,3.660799 -3.1232,7.679999 0,0 46.4384,55.551995 46.8736,56.140795 0.4352,0.5888 0.8192,0.7168 1.408,0.1792 0.5888,-0.5376 47.5904,-55.807995 47.9488,-56.319995 a 4.7871994,4.7871994 0 0 0 -4.096,-7.679999 h -17.0752 V 12.595199 H 1280 v 25.036797 h -25.2672 c -9.1648,0 -12.8,1.689599 -19.7888,9.471998 l -76.16,86.886386 a 5.3759994,5.3759994 0 0 0 -0.9216,3.6864 v 39.5264 a 28.159997,28.159997 0 0 0 0.5632,5.4016 8.524799,8.524799 0 0 0 5.4016,4.8128 50.611194,50.611194 0 0 0 6.912,0.4352 h 25.8304 v 25.0368 h -137.2672 v -25.0368 z"

/// Sony, 1988. Layout from the front panel drawing in the operating instructions.
func pvm1344q() -> Skin {
    let o = opening(230, 186, 1500), H = 1850, W: Float = 1960
    let grey = Material.plastic(0x5A5C60, spec: 0.12, gloss: 16, grain: 0.06)
    let panel = Material.plastic(0x2B2D31, spec: 0.12, gloss: 22, grain: 0.04)
    let key = Material.plastic(0x7C7F84, spec: 0.18, gloss: 28)
    var l: [Layer] = [
        Layer(shape: .box(Rect(0, 0, W, Float(H)), 16), material: grey, bevel: 10, slope: 1),
        // Deep, straight-sided hood around the tube.
        Layer(shape: .hood(Rect(50, 116, W - 100, 1312), 0.34), material: .plastic(0x2A2B30, spec: 0.13, gloss: 24, grain: 0.04), bevel: 58, slope: -0.55, power: 0.15, inner: 0.35, innerSize: 34),
        Layer(shape: .box(o.inset(-18), 26, bulge: 0.008), material: .plastic(0x0C0C0E, spec: 0.2, gloss: 40), bevel: 14, slope: -0.8),
        Layer(shape: .box(o.inset(-5), 24, bulge: 0.012), material: void),
        // Joint between the hood and the control section.
        Layer(shape: .box(Rect(0, 1534, W, 7), 1), material: void),
        Layer(shape: .box(Rect(4, 1541, W - 8, 3), 1), material: .plastic(0x85888D)),
        // Loudspeaker and control panel.
        Layer(shape: .box(Rect(58, 1572, 408, 246), 6), material: .plastic(0x4C4E52, spec: 0.1, gloss: 16, grain: 0.05), bevel: 5, slope: -0.8),
        Layer(shape: .holes(Rect(70, 1584, 384, 222), pitch: 13, radius: 3.7), material: void),
        Layer(shape: .box(Rect(488, 1572, 1414, 246), 6), material: panel, bevel: 5, slope: -0.8, inner: 0.25, innerSize: 8),
    ]
    let ink: UInt32 = 0xD9DBDF
    var labels = [Label(text: "Trinitron", x: 236, y: 48, size: 25, colour: ink, tracking: 1),
                  Label(text: "COLOR VIDEO MONITOR", x: 188, y: 80, size: 15, colour: ink, bold: false, tracking: 1),
                  Label(text: "PVM-1344Q", x: 1826, y: 1480, size: 22, colour: ink, bold: false, tracking: 1)]
    for (i, c) in [UInt32(0xD8362C), 0x3FA35A, 0x3A78C8].enumerated() {
        l += [Layer(shape: .circle(100 + Float(i) * 25, 48, 8.5), material: .plastic(c, spec: 0.15))]
    }
    func text(_ t: String, _ x: Float, _ y: Float, _ size: Float = 13) { labels.append(Label(text: t, x: x, y: y, size: size, colour: ink, tracking: 0.2)) }

    // Colour system lights.
    for (i, t) in ["PAL", "SECAM", "NTSC 3.58", "NTSC 4.43"].enumerated() {
        let y = 1642 + Float(i) * 40
        l += lamp(618, y, 5.5, i == 0 ? 0xFF3A24 : 0x4A1512)
        text(t, 560, y)
    }
    // Inputs above, switches below.
    text("INPUT", 818, 1598, 14)
    for (i, t) in ["A", "B", "Y/C", "RGB"].enumerated() {
        let x = 704 + Float(i) * 76
        l += button(Rect(x - 20, 1642, 40, 28), i == 3 ? .lamp(0xB9BDC2, 0.12) : key, radius: 3)
        text(t, x, 1624)
        l += button(Rect(x - 20, 1752, 40, 28), .plastic(0x3E4146, spec: 0.18, gloss: 28), radius: 3)
        let two = [("BLUE", "ONLY"), ("UNDER", "SCAN"), ("H-V", "DELAY"), ("EXT", "SYNC")][i]
        text(two.0, x, 1718); text(two.1, x, 1734)
    }
    // Screwdriver trimmers.
    for (i, t) in ["BIAS", "GAIN"].enumerated() {
        let x = 1026 + Float(i) * 58
        text(t, x, 1624)
        for (j, c) in ["R", "G", "B"].enumerated() {
            let y = 1662 + Float(j) * 48
            l += [Layer(shape: .circle(x, y, 13), material: void, bevel: 3, slope: -0.8),
                  Layer(shape: .circle(x, y, 9), material: .plastic(0x54575C, spec: 0.2), bevel: 3, slope: 0.7),
                  Layer(shape: .pointer(x, y, from: -6, to: 6, width: 3, angle: Float(i * 3 + j) * 0.5 - 0.8), material: void)]
            if i == 0 { text(c, 996, y) }
        }
    }
    // Memory pin hole, response light, reset.
    text("MEMORY", 1174, 1624); l += [Layer(shape: .circle(1174, 1650, 6), material: void)]
    l += lamp(1174, 1690, 5.5, 0x4A1512)
    text("RESET", 1174, 1718); l += button(Rect(1154, 1734, 40, 46), key, radius: 3)
    // Six pairs of + and - keys.
    for (i, t) in ["APERTURE", "BRIGHT", "CHROMA", "PHASE", "CONTRAST", "VOL"].enumerated() {
        let x = 1264 + Float(i) * 87
        text(t, x, 1598)
        l += [Layer(shape: .box(Rect(x - 29, 1616, 58, 170), 5), material: void)]
        for (j, y) in [Float(1621), 1704].enumerated() {
            l += button(Rect(x - 24, y, 48, 77), key, radius: 4, well: false)
            labels.append(Label(text: i == 3 ? ["GRN", "PUR"][j] : ["+", "–"][j], x: x, y: y + 38, size: i == 3 ? 14 : 24, colour: 0x202226, tracking: 0))
        }
    }
    text("POWER", 1826, 1598)
    l += lamp(1826, 1640, 7, 0x6CFF5A)
    l += button(Rect(1800, 1716, 52, 60), .plastic(0x1F9A5C, spec: 0.2, gloss: 30), radius: 4)
    return Skin(id: "sony-pvm-1344q", title: "Sony PVM-1344Q (1988)", width: Int(W), height: H, opening: o, radius: 22, bulge: 0.012, layers: l, labels: labels,
                badge: Badge(path: sonyWordmark, viewWidth: 1280, viewHeight: 225.28, x: W / 2, y: 1482, width: 224))
}

// MARK: Main

let skins = [walnutConsole(), portable(), blackLivingRoom(), silverFlat(), broadcast(), rgbMonitor(), homeComputer(), vgaMonitor(), elektron(), yunist(), pvm1344q()]
let args = CommandLine.arguments.dropFirst()
let folder = URL(fileURLWithPath: args.first ?? "Sources/ZXSim/Resources/Skins", isDirectory: true)
let only = Set(args.dropFirst())
try FileManager.default.createDirectory(at: folder, withIntermediateDirectories: true)

for s in skins where only.isEmpty || only.contains(s.id) {
    let url = folder.appendingPathComponent(s.id + ".png")
    let d = CGImageDestinationCreateWithURL(url as CFURL, UTType.png.identifier as CFString, 1, nil)!
    CGImageDestinationAddImage(d, render(s), nil)
    guard CGImageDestinationFinalize(d) else { fatalError("cannot write \(url.path)") }
    print(s.id, s.width, s.height)
}
// One line per skin: opening = x, y, width, height of the glass in pixels of the image.
let lines = skins.map { s in
    let o = [s.opening.x, s.opening.y, s.opening.w, s.opening.h].map { String(Int($0)) }.joined(separator: ", ")
    return "  {\"id\": \"\(s.id)\", \"title\": \"\(s.title)\", \"width\": \(s.width), \"height\": \(s.height), \"opening\": [\(o)]}"
}
try ("[\n" + lines.joined(separator: ",\n") + "\n]\n").write(to: folder.appendingPathComponent("skins.json"), atomically: true, encoding: .utf8)
