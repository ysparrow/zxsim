import MetalKit
import XCTest
import NESMachine
import simd
@testable import ZXSim

private let ntsc = Int(NES_REGION_NTSC.rawValue), pal = Int(NES_REGION_PAL.rawValue)

private func format(_ region: Int) -> FrameFormat {
    var f = FrameFormat.nesNTSC
    if region != ntsc { f.nesRegion = region; f.samplesPerDot = 10; f.phasePerLine = 2; f.pixelAspect = 1.3862 }
    return f
}

private func frame(_ pixel: (_ x: Int, _ y: Int) -> UInt16) -> [UInt16] {
    var p = [UInt16](repeating: 0, count: 256 * 240)
    for y in 0..<240 { for x in 0..<256 { p[y * 256 + x] = pixel(x, y) } }
    return p
}

/// A decoded frame as sRGB-like values (CRT gamma 2.2 and brightness 1 undone).
private struct Picture {
    let rgb: [SIMD3<Float>]
    let finite: Bool
    subscript(x: Int, y: Int) -> SIMD3<Float> { rgb[y * 512 + x] }
}

/// The matrix of colour.c inverted: (y, u, v) of a colour that did not clip.
private func yuv(_ c: SIMD3<Float>) -> SIMD3<Float> {
    let m = simd_float3x3(columns: (SIMD3(1, 1, 1), SIMD3(0, -0.395, 2.032), SIMD3(1.140, -0.581, 0)))
    return m.inverse * c
}

@MainActor
final class NESCompositeTests: XCTestCase {
    private func makeRenderer() throws -> Renderer {
        let view = MTKView(frame: NSRect(x: 0, y: 0, width: 64, height: 64), device: MTLCreateSystemDefaultDevice())
        guard let r = Renderer(view: view, mailbox: FrameMailbox()) else { throw XCTSkip("no Metal device") }
        view.isPaused = true
        XCTAssertTrue(r.crtAvailable, r.shaderStatus)
        r.paletteProvider = { NESPalette.colours(region: $0.nesRegion) }
        return r
    }

    private func settings(_ change: (inout CRTSettings) -> Void = { _ in }) -> CRTSettings {
        var s = CRTSettings.make(.pal, for: .nes)
        s.brightness = 1; s.crtGamma = 2.2; s.saturation = 1; s.phosphorDecay = 0
        change(&s)
        return s
    }

    private func decode(_ r: Renderer, _ pixels: [UInt16], _ region: Int, phase: Int = 0, odd: Bool = false) throws -> Picture {
        let out = try XCTUnwrap(pixels.withUnsafeBytes {
            r.decodeFrame($0.baseAddress!, format: format(region), phase: FrameSignalPhase(phase: phase, firstLineOdd: odd))
        })
        XCTAssertEqual(out.width, 512)
        var finite = true
        let rgb = out.pixels.map { p -> SIMD3<Float> in
            if !(p.x.isFinite && p.y.isFinite && p.z.isFinite) { finite = false }
            return SIMD3(powf(max(p.x, 0), 1 / 2.2), powf(max(p.y, 0), 1 / 2.2), powf(max(p.z, 0), 1 / 2.2))
        }
        return Picture(rgb: rgb, finite: finite)
    }

    private func maxDifference(_ a: SIMD3<Float>, _ b: SIMD3<Float>) -> Float { simd_reduce_max(simd_abs(a - b)) }

    // MARK: flat areas

    /// Every colour with every emphasis as a flat field decodes to the palette of colour.c.
    func testFlatFieldsMatchThePalette() throws {
        let r = try makeRenderer()
        for (region, delay) in [(ntsc, Float(0.7)), (pal, 0), (pal, 0.7), (pal, 1), (Int(NES_REGION_DENDY.rawValue), 0.7)] {
            // Exact for every delay-line setting: flat colour has no line-to-line (Hanover) bars.
            r.settings = settings { $0.delayLine = delay }
            let ref = NESPalette.colours(region: region)
            var worst: Float = 0
            for emphasis in 0..<8 {
                // 64 bands of 3 lines; the delay line makes a band's first line depend on the band above.
                let pixels = frame { _, y in y < 192 ? UInt16(emphasis << 6 | y / 3) : 0x0F }
                for (phase, odd) in [(0, false), (5, true)] {
                    let p = try decode(r, pixels, region, phase: phase, odd: odd)
                    XCTAssertTrue(p.finite)
                    for colour in 0..<64 {
                        let c = ref[emphasis << 6 | colour]
                        for y in [colour * 3 + 1, colour * 3 + 2] {
                            for x in [0, 1, 2, 100, 101, 102, 103, 104, 105, 255, 510, 511] {
                                worst = max(worst, maxDifference(p[x, y], SIMD3(c.x, c.y, c.z)))
                            }
                        }
                    }
                }
            }
            print("flat fields, region \(region): largest error \(worst * 255) / 255")
            XCTAssertLessThan(worst * 255, 1.5, "region \(region)")
        }
    }

    func testFlatFieldsDoNotDependOnBandwidthOrCrawl() throws {
        let r = try makeRenderer()
        let pixels = frame { _, _ in 0x16 }
        let c = NESPalette.colours(region: ntsc)[0x16]
        for (luma, chroma, crawl) in [(1.5, 0.3, 1), (7, 4, 1), (7, 0.3, 0)] as [(Float, Float, Float)] {
            r.settings = settings { $0.lumaBandwidthMHz = luma; $0.chromaBandwidthMHz = chroma; $0.dotCrawl = crawl }
            let p = try decode(r, pixels, ntsc, phase: 4)
            for x in 0..<512 { XCTAssertLessThan(maxDifference(p[x, 100], SIMD3(c.x, c.y, c.z)) * 255, 1.5) }
        }
    }

    func testWithoutCompositeThePaletteIsUsedDirectly() throws {
        let r = try makeRenderer()
        r.settings = settings { $0.palEnabled = false }
        let p = try decode(r, frame { x, _ in x & 1 == 0 ? 0x16 : 0x2A }, ntsc, phase: 7)
        let ref = NESPalette.colours(region: ntsc)
        for x in 0..<512 {
            let c = ref[x / 2 & 1 == 0 ? 0x16 : 0x2A]
            XCTAssertLessThan(maxDifference(p[x, 50], SIMD3(c.x, c.y, c.z)) * 255, 1)
        }
    }

    // MARK: artefacts

    /// Alternating columns of two greys are a 2.7 MHz luma signal, close enough to the NTSC
    /// subcarrier (3.6 MHz) to be taken for colour: a hue that turns once every six dots, with
    /// the amplitude of the signal's fundamental times the chroma filter at the difference.
    func testAlternatingColumnsBecomeColour() throws {
        let r = try makeRenderer()
        r.settings = settings()
        let pixels = frame { x, _ in x & 1 == 0 ? 0x00 : 0x10 }
        let table = NESComposite.signalTable(region: ntsc)
        let low = table[512 * 12 + 0x00], high = table[512 * 12 + 0x10]
        // Fundamental of the 16-sample square wave.
        var re = 0.0, im = 0.0
        for n in 0..<16 {
            let v = Double(n < 8 ? low : high), a = -2 * Double.pi * Double(n) / 16
            re += v * cos(a) / 16; im += v * sin(a) / 16
        }
        // The chroma filter at 1/48 cycles per sample (the difference of 1/12 and 1/16).
        let k = NESComposite.kernels(region: ntsc, lumaMHz: r.settings.lumaBandwidthMHz, chromaMHz: r.settings.chromaBandwidthMHz)
        var hr = 0.0, hi = 0.0
        for (j, w) in k.chroma.enumerated() {
            let a = 2 * Double.pi * (Double(j - k.radius) + 0.5) / 48
            hr += Double(w) * cos(a); hi += Double(w) * sin(a)
        }
        let expected = Float(2 * (re * re + im * im).squareRoot() * (hr * hr + hi * hi).squareRoot())
        XCTAssertGreaterThan(expected, 0.08, "clearly coloured")

        let a = try decode(r, pixels, ntsc, phase: 0)
        let b = try decode(r, pixels, ntsc, phase: 4)
        for x in 100..<124 {
            let c = yuv(a[x, 60])
            XCTAssertEqual((c.y * c.y + c.z * c.z).squareRoot(), expected, accuracy: 0.012, "column \(x)")
        }
        // One turn of the hue per 12 output pixels (6 dots); half a turn inverts it.
        let c0 = yuv(a[100, 60]), c6 = yuv(a[106, 60]), c12 = yuv(a[112, 60])
        XCTAssertEqual(c0.y, c12.y, accuracy: 0.01); XCTAssertEqual(c0.z, c12.z, accuracy: 0.01)
        XCTAssertEqual(c0.y, -c6.y, accuracy: 0.02); XCTAssertEqual(c0.z, -c6.z, accuracy: 0.02)
        XCTAssertGreaterThan(maxDifference(a[100, 60], b[100, 60]), 0.05, "the colour follows the phase")
    }

    /// Black|white edges, luma only: without crawl the edge looks the same in every phase;
    /// with it the edge moves with the phase while the flat parts stay put.
    func testDotCrawlAtVerticalEdges() throws {
        let r = try makeRenderer()
        let pixels = frame { x, _ in x < 128 ? 0x16 : 0x30 }
        func spread(_ crawl: Float, _ columns: Range<Int>) throws -> Float {
            r.settings = settings { $0.saturation = 0; $0.dotCrawl = crawl }
            let shots = try [0, 4, 8].map { try decode(r, pixels, ntsc, phase: $0) }
            var worst: Float = 0
            for x in columns { for y in 100..<103 { for s in shots { worst = max(worst, maxDifference(s[x, y], shots[0][x, 100])) } } }
            return worst
        }
        XCTAssertLessThan(try spread(0, 236..<276), 0.003)
        XCTAssertGreaterThan(try spread(0.5, 236..<276), 0.03)
        XCTAssertGreaterThan(try spread(1, 236..<276), try spread(0.5, 236..<276))
        XCTAssertLessThan(try spread(1, 40..<200), 0.003, "flat areas do not crawl")
    }

    /// PAL: the delay line reduces the line-to-line difference of false colour from fine detail.
    func testDelayLineSmoothsCrossColourBetweenLines() throws {
        let r = try makeRenderer()
        let pixels = frame { x, _ in x & 1 == 0 ? 0x00 : 0x10 }
        func bars(_ delay: Float) throws -> Float {
            r.settings = settings { $0.delayLine = delay }
            let p = try decode(r, pixels, pal)
            var sum: Float = 0
            for x in 100..<200 { for y in 50..<80 { sum += simd_length(SIMD2(yuv(p[x, y]).y - yuv(p[x, y + 1]).y,
                                                                            yuv(p[x, y]).z - yuv(p[x, y + 1]).z)) } }
            return sum / 3000
        }
        let without = try bars(0), with = try bars(1)
        XCTAssertGreaterThan(without, 0.02)
        XCTAssertLessThan(with, 0.85 * without)
    }

    func testNoiseFramesStayFinite() throws {
        let r = try makeRenderer()
        var seed: UInt32 = 1
        let pixels = frame { _, _ in seed = seed &* 1103515245 &+ 12345; return UInt16(seed >> 16 & 511) }
        for region in [ntsc, pal] {
            for preset in Preset.allCases {
                r.settings = CRTSettings.make(preset, for: .nes)
                XCTAssertTrue(try decode(r, pixels, region, phase: 3, odd: true).finite)
            }
        }
    }

    func testSpectrumFramesDoNotDependOnNESSettings() throws {
        let r = try makeRenderer()
        var pixels = [UInt8](repeating: 0, count: FrameMailbox.size)
        for i in pixels.indices { pixels[i] = UInt8(i % 16) }
        func shot(_ crawl: Float) throws -> [SIMD4<Float>] {
            var s = CRTSettings.make(.pal); s.dotCrawl = crawl
            r.settings = s
            return try XCTUnwrap(pixels.withUnsafeBytes { r.decodeFrame($0.baseAddress!, format: .spectrum) }).pixels
        }
        XCTAssertEqual(try shot(0), try shot(1))
    }

    // MARK: kernels and cost

    func testKernelsNullTheSubcarrierAndItsHarmonics() {
        for region in [ntsc, pal] {
            for (luma, chroma) in [(1.5, 0.3), (4.2, 1.3), (7, 4)] as [(Float, Float)] {
                let k = NESComposite.kernels(region: region, lumaMHz: luma, chromaMHz: chroma)
                XCTAssertLessThanOrEqual(k.count, NESComposite.maxTaps)
                for list in [k.lumaNotched, k.chroma] {
                    for residue in 0..<12 {
                        let sum = stride(from: residue, to: list.count, by: 12).reduce(Float(0)) { $0 + list[$1] }
                        XCTAssertEqual(sum, 1 / 12, accuracy: 1e-6)
                    }
                }
                XCTAssertEqual(k.lumaPlain.reduce(0, +), 1, accuracy: 1e-5)
            }
        }
    }

    func testFramePassCost() throws {
        let r = try makeRenderer()
        var seed: UInt32 = 1
        let pixels = frame { _, _ in seed = seed &* 1103515245 &+ 12345; return UInt16(seed >> 16 & 63) }
        for region in [ntsc, pal] {
            for (name, chroma) in [("TV", Float(1.3)), ("widest kernel", 0.3)] {
                r.settings = settings { $0.chromaBandwidthMHz = chroma }
                var times: [Double] = []
                for i in 0..<20 {
                    let t = pixels.withUnsafeBytes {
                        r.decodeFrame($0.baseAddress!, format: format(region), phase: FrameSignalPhase(phase: i % 12))
                    }
                    times.append(try XCTUnwrap(t).gpuSeconds * 1000)
                }
                times.sort()
                print(String(format: "frame pass, region %d, %@: median %.2f ms GPU", region, name, times[10]))
                XCTAssertLessThan(times[10], 16, "within a frame")
            }
        }
    }
}
