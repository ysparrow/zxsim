import Foundation
import NESMachine

/// CPU side of the NES composite decoder (`nes_frame_fs` in CRT.metal): everything that is
/// constant for a region and a pair of bandwidths.
///
/// The PPU's signal has 12 samples per colour subcarrier cycle and a dot lasts `samplesPerDot`
/// of them. Every output pixel (two per dot) filters the samples around its centre.
///
/// Flat areas must decode to exactly the palette colour, which is the mean of the signal (and
/// of the signal times the two subcarrier references) over one cycle. So each kernel is a
/// Gaussian corrected until the weights of every residue class (sample index mod 12) add up to
/// 1/12: its response is exactly 1 at DC and exactly 0 at the subcarrier and all its harmonics.
enum NESComposite {
    static let cycle = 12
    /// Longest kernel (must match CRT.metal).
    static let maxTaps = 96
    static let maxRadius = 36
    /// Floats in the parameter block: header, 12 (cos, sin) pairs, three kernels.
    static let paramCount = 8 + 24 + 3 * maxTaps
    /// Floats in the signal table: 512 pixels x 12 phases, then the mean (luma) of every pixel.
    static let tableCount = Int(NES_PALETTE_SIZE) * cycle + Int(NES_PALETTE_SIZE)
    /// Decoder hue rotation and matrix, the same as in colour.c (`nes_palette_rgb`); the tests
    /// compare the two over the whole palette.
    static let hueDegrees = -8.0

    static func isPAL(_ region: Int) -> Bool {
        region == Int(NES_REGION_PAL.rawValue) || region == Int(NES_REGION_DENDY.rawValue)
    }

    /// Signal samples per second: 12 times the colour subcarrier.
    static func sampleRate(region: Int) -> Double { isPAL(region) ? 12 * 4_433_618.75 : 12 * 3_579_545.0 }

    /// Signal of every pixel at every phase, followed by every pixel's mean level.
    static func signalTable(region: Int) -> [Float] {
        let r = NESRegion(rawValue: UInt32(max(region, 1)))
        var t = [Float](repeating: 0, count: tableCount)
        let n = Int(NES_PALETTE_SIZE)
        for pixel in 0..<n {
            var sum: Float = 0
            for p in 0..<cycle {
                let s = nes_signal_sample(UInt16(pixel), Int32(p), r)
                t[pixel * cycle + p] = s
                sum += s
            }
            t[n * cycle + pixel] = sum / Float(cycle)
        }
        return t
    }

    /// Demodulation reference at sample phase p, scaled so that the mean of signal x reference
    /// over a cycle is the U (cos) and V (sin) of colour.c.
    static func reference(_ p: Int) -> (cos: Float, sin: Float) {
        let a = -(Double(p) - 0.5) * .pi / 6 + hueDegrees * .pi / 180
        return (Float(2 * cos(a)), Float(2 * sin(a)))
    }

    struct Kernels: Equatable {
        /// Kernel radius in samples and length (NTSC: 2r, offsets +-0.5, 1.5...; PAL: 2r+1, integer offsets).
        var radius = 0
        var count = 0
        /// Luma low-pass without the subcarrier notch (applied to the colours' mean levels).
        var lumaPlain: [Float] = []
        /// Luma low-pass with the notch (applied to the signal).
        var lumaNotched: [Float] = []
        var chroma: [Float] = []
    }

    /// Gaussian standard deviation in samples of a low-pass with its -3 dB point at `bandwidthMHz`.
    static func sigma(bandwidthMHz: Float, region: Int) -> Double {
        log(2.0).squareRoot() / (2 * .pi * max(Double(bandwidthMHz), 0.05) * 1e6) * sampleRate(region: region)
    }

    static func kernels(region: Int, lumaMHz: Float, chromaMHz: Float) -> Kernels {
        let sl = sigma(bandwidthMHz: lumaMHz, region: region), sc = sigma(bandwidthMHz: chromaMHz, region: region)
        var k = Kernels()
        // At least 12: the correction window spans two cycles.
        k.radius = min(maxRadius, max(cycle, Int((2.8 * max(sl, sc)).rounded(.up))))
        // Offsets of the taps from the output pixel's centre: NTSC centres fall on a sample
        // boundary (half-integer offsets), PAL centres in the middle of a sample.
        let pal = isPAL(region)
        k.count = 2 * k.radius + (pal ? 1 : 0)
        let offsets = (0..<k.count).map { Double($0 - k.radius) + (pal ? 0 : 0.5) }
        func gauss(_ s: Double) -> [Double] {
            let g = offsets.map { exp(-$0 * $0 / (2 * s * s)) }
            let t = g.reduce(0, +)
            return g.map { $0 / t }
        }
        /// Spreads each residue class's error over a cos^2 window two cycles wide (whose own
        /// residue classes each add up to 1).
        func notched(_ g: [Double]) -> [Double] {
            var sums = [Double](repeating: 0, count: cycle)
            for (j, x) in g.enumerated() { sums[j % cycle] += x }
            return g.enumerated().map { j, x in
                let d = offsets[j]
                let w = abs(d) < Double(cycle) ? pow(cos(.pi * d / Double(2 * cycle)), 2) : 0
                return x + w * (1 / Double(cycle) - sums[j % cycle])
            }
        }
        let luma = gauss(sl)
        k.lumaPlain = luma.map(Float.init)
        k.lumaNotched = notched(luma).map(Float.init)
        k.chroma = notched(gauss(sc)).map(Float.init)
        return k
    }

    /// The parameter block of `nes_frame_fs`.
    static func parameters(kernels k: Kernels, format: FrameFormat, phase: FrameSignalPhase, dotCrawl: Float) -> [Float] {
        var out = [Float](repeating: 0, count: paramCount)
        out[0] = Float(phase.phase)
        out[1] = Float(format.phasePerLine)
        out[2] = Float(format.samplesPerDot)
        out[3] = isPAL(format.nesRegion) ? 1 : 0
        out[4] = phase.firstLineOdd ? 1 : 0
        out[5] = Float(k.count)
        out[6] = Float(k.radius)
        out[7] = dotCrawl
        for p in 0..<cycle {
            let r = reference(p)
            out[8 + 2 * p] = r.cos
            out[9 + 2 * p] = r.sin
        }
        for (i, list) in [k.lumaPlain, k.lumaNotched, k.chroma].enumerated() {
            out.replaceSubrange((32 + i * maxTaps)..<(32 + i * maxTaps + list.count), with: list)
        }
        return out
    }
}
