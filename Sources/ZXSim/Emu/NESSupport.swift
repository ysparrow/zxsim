import Foundation
import ImageIO
import UniformTypeIdentifiers
import NESMachine

/// The region the user can pick in Machine > NES Region.
enum NESRegionChoice: String, Codable, Sendable, CaseIterable {
    case auto, ntsc, pal, dendy

    var cValue: NESRegion {
        switch self {
        case .auto: return NES_REGION_AUTO
        case .ntsc: return NES_REGION_NTSC
        case .pal: return NES_REGION_PAL
        case .dendy: return NES_REGION_DENDY
        }
    }

    init(_ r: NESRegion) {
        switch r {
        case NES_REGION_NTSC: self = .ntsc
        case NES_REGION_PAL: self = .pal
        case NES_REGION_DENDY: self = .dendy
        default: self = .auto
        }
    }

    var title: String {
        switch self {
        case .auto: return "Auto"
        case .ntsc: return "NTSC"
        case .pal: return "PAL"
        case .dendy: return "Dendy"
        }
    }
}

/// A cartridge image ready to load: the .nes bytes (already taken out of a zip).
struct NESCartridge: Sendable, Equatable {
    var data: Data
    var name: String
    var region: NESRegionChoice = .auto

    /// The CRC32 and detected region, without loading anything; nil and a message if the image is bad.
    static func info(data: Data, name: String) -> (info: (crc32: UInt32, region: NESRegionChoice)?, error: String?) {
        var ci = NESCartInfo()
        var err = [CChar](repeating: 0, count: 256)
        let ok = data.withUnsafeBytes {
            nes_rom_info($0.bindMemory(to: UInt8.self).baseAddress, data.count, name, &ci, &err, err.count)
        }
        if ok == 0 { return (nil, NESStrings.cstr(err)) }
        return ((ci.crc32, NESRegionChoice(ci.region)), nil)
    }

    /// The name a game is known by: the file name without its extension.
    static func gameName(_ file: String) -> String {
        let base = (file as NSString).lastPathComponent
        return (base as NSString).pathExtension.lowercased() == "nes" ? (base as NSString).deletingPathExtension : base
    }
}

enum NESStrings {
    static func cstr(_ a: [CChar]) -> String {
        String(decoding: a.prefix { $0 != 0 }.map { UInt8(bitPattern: $0) }, as: UTF8.self)
    }
}

/// The decoded NES palettes (512 sRGB colours per region), computed once.
enum NESPalette {
    private static let lock = UnfairLock()
    nonisolated(unsafe) private static var cache: [UInt32: [Float]] = [:]

    /// 512 x 3 floats in 0...1.
    static func rgb(_ region: NESRegion) -> [Float] {
        lock.withLock {
            if let c = cache[region.rawValue] { return c }
            var c = [Float](repeating: 0, count: Int(NES_PALETTE_SIZE) * 3)
            c.withUnsafeMutableBufferPointer { nes_palette_rgb(region, $0.baseAddress) }
            cache[region.rawValue] = c
            return c
        }
    }

    /// For the renderer: `region` is the raw value of `NESRegion` as carried by a `FrameFormat`.
    static func colours(region: Int) -> [SIMD4<Float>] {
        let c = rgb(NESRegion(rawValue: UInt32(max(region, 1))))
        return (0..<Int(NES_PALETTE_SIZE)).map { SIMD4(c[$0 * 3], c[$0 * 3 + 1], c[$0 * 3 + 2], 1) }
    }

    /// PNG of a framebuffer in the region's palette.
    static func png(framebuffer fb: UnsafePointer<UInt16>, region: NESRegion) -> Data? {
        let w = Int(NES_SCREEN_W), h = Int(NES_SCREEN_H)
        let c = rgb(region)
        var px = [UInt32](repeating: 0, count: w * h)
        for i in 0..<(w * h) {
            let o = Int(fb[i] & UInt16(NES_PIXEL_MASK)) * 3
            let r = UInt32(c[o] * 255 + 0.5), g = UInt32(c[o + 1] * 255 + 0.5), b = UInt32(c[o + 2] * 255 + 0.5)
            px[i] = 0xFF00_0000 | (b << 16) | (g << 8) | r
        }
        let out = NSMutableData()
        let ok: Bool = px.withUnsafeMutableBytes { raw in
            guard let ctx = CGContext(data: raw.baseAddress, width: w, height: h, bitsPerComponent: 8, bytesPerRow: w * 4,
                                      space: CGColorSpaceCreateDeviceRGB(), bitmapInfo: CGImageAlphaInfo.premultipliedLast.rawValue),
                  let img = ctx.makeImage(),
                  let dest = CGImageDestinationCreateWithData(out, UTType.png.identifier as CFString, 1, nil)
            else { return false }
            CGImageDestinationAddImage(dest, img, nil)
            return CGImageDestinationFinalize(dest)
        }
        return ok ? out as Data : nil
    }
}
