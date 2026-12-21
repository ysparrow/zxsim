import Foundation

enum Preset: String, Codable, CaseIterable, Sendable {
    case raw, sharp, pal, worn, custom
    var title: String {
        switch self {
        case .raw: return "Raw pixels"
        case .sharp: return "Sharp RGB monitor"
        case .pal: return "PAL TV"
        case .worn: return "Worn TV"
        case .custom: return "Custom"
        }
    }
}

enum PaletteKind: Int, Codable, CaseIterable, Sendable {
    case ideal, ula
    var title: String { self == .ideal ? "Ideal (0xD7 / 0xFF)" : "Real ULA (approx. 0xCD / 0xFF)" }
}

enum MaskType: Int, Codable, CaseIterable, Sendable {
    case none, grille, shadow
    var title: String {
        switch self {
        case .none: return "Off"
        case .grille: return "Aperture grille"
        case .shadow: return "Shadow mask"
        }
    }
}

enum JoystickMode: Int, Codable, CaseIterable, Sendable {
    case keyboard, kempston, cursor
    var title: String {
        switch self {
        case .keyboard: return "Arrows = cursor keys (CAPS+5/6/7/8)"
        case .kempston: return "Arrows = Kempston joystick"
        case .cursor: return "Arrows = Cursor joystick (5/6/7/8, fire 0)"
        }
    }
}

/// Every parameter of the CRT pipeline. Defaults = the "PAL TV" preset.
struct CRTSettings: Codable, Equatable, Sendable {
    var preset: Preset = .pal
    // a. palette
    var palette: PaletteKind = .ideal
    // b. PAL composite
    var palEnabled = true
    var chromaBandwidthMHz: Float = 1.3   // -3 dB point of the chroma low-pass
    var lumaBandwidthMHz: Float = 5.0     // -3 dB point of the luma low-pass
    var delayLine: Float = 0.7            // PAL delay-line chroma averaging 0...1
    // c. phosphor
    var phosphorDecay: Float = 0.30       // fraction of previous frame light kept
    // d. beam
    var scanlines: Float = 0.75
    var beamMin: Float = 0.30             // beam sigma (in scanlines) for dark lines
    var beamMax: Float = 0.52             // ... and for the brightest lines
    var hSpot: Float = 0.42               // horizontal spot sigma (source pixels)
    // e. mask, bloom, geometry
    var maskType: MaskType = .grille
    var maskStrength: Float = 0.25
    var maskScale: Float = 1.0
    var bloom: Float = 0.15
    var bloomRadius: Float = 1.5
    var curvature: Float = 0.04
    var corner: Float = 0.04
    var vignette: Float = 0.20
    var noise: Float = 0
    var jitter: Float = 0
    var hum: Float = 0
    // f. gamma / colour
    var crtGamma: Float = 2.2
    var saturation: Float = 1.0
    var brightness: Float = 1.0

    static func make(_ p: Preset) -> CRTSettings {
        var s = CRTSettings()
        s.preset = p
        switch p {
        case .raw, .custom:
            s.palEnabled = false; s.phosphorDecay = 0; s.scanlines = 0; s.maskType = .none
            s.bloom = 0; s.curvature = 0; s.corner = 0; s.vignette = 0; s.hSpot = 0.3
        case .sharp:
            s.palEnabled = false; s.phosphorDecay = 0.12; s.scanlines = 0.55
            s.beamMin = 0.33; s.beamMax = 0.48; s.hSpot = 0.33
            s.maskType = .grille; s.maskStrength = 0.2; s.bloom = 0.08
            s.curvature = 0.02; s.corner = 0.02; s.vignette = 0.08
        case .pal:
            break
        case .worn:
            s.chromaBandwidthMHz = 0.9; s.lumaBandwidthMHz = 3.5; s.delayLine = 0.3
            s.phosphorDecay = 0.45; s.scanlines = 0.8; s.beamMin = 0.34; s.beamMax = 0.6
            s.hSpot = 0.55; s.maskType = .shadow; s.maskStrength = 0.4
            s.bloom = 0.32; s.bloomRadius = 2.2
            s.curvature = 0.14; s.corner = 0.08; s.vignette = 0.38
            s.noise = 0.10; s.jitter = 0.35; s.hum = 0.18; s.saturation = 0.92
        }
        return s
    }
}

/// Non-CRT preferences.
struct AppPrefs: Codable, Equatable, Sendable {
    var windowScale = 2
    var aspectCorrection = true
    var frameBlending = true
    var showStatus = true
    var fastLoad = true
    var autoTape = true
    /// Opening a tape resets to BASIC and types LOAD "".
    var autoLoadTape = true
    var tapeSound = false
    var muted = false
    var joystick: JoystickMode = .keyboard
    /// Screen glare: bloom haze plus brightness-dependent beam widening
    /// (halation). Off gives clean edges around high-contrast objects.
    var glare = true
    /// Save a state when quitting and offer to resume it at the next launch.
    var autoSaveOnQuit = false

    init() {}

    /// Decodes field by field so prefs saved by older versions (missing keys) still load.
    init(from decoder: Decoder) throws {
        let c = try decoder.container(keyedBy: CodingKeys.self)
        let d = AppPrefs()
        windowScale = try c.decodeIfPresent(Int.self, forKey: .windowScale) ?? d.windowScale
        aspectCorrection = try c.decodeIfPresent(Bool.self, forKey: .aspectCorrection) ?? d.aspectCorrection
        frameBlending = try c.decodeIfPresent(Bool.self, forKey: .frameBlending) ?? d.frameBlending
        showStatus = try c.decodeIfPresent(Bool.self, forKey: .showStatus) ?? d.showStatus
        fastLoad = try c.decodeIfPresent(Bool.self, forKey: .fastLoad) ?? d.fastLoad
        autoTape = try c.decodeIfPresent(Bool.self, forKey: .autoTape) ?? d.autoTape
        autoLoadTape = try c.decodeIfPresent(Bool.self, forKey: .autoLoadTape) ?? d.autoLoadTape
        tapeSound = try c.decodeIfPresent(Bool.self, forKey: .tapeSound) ?? d.tapeSound
        muted = try c.decodeIfPresent(Bool.self, forKey: .muted) ?? d.muted
        joystick = try c.decodeIfPresent(JoystickMode.self, forKey: .joystick) ?? d.joystick
        glare = try c.decodeIfPresent(Bool.self, forKey: .glare) ?? d.glare
        autoSaveOnQuit = try c.decodeIfPresent(Bool.self, forKey: .autoSaveOnQuit) ?? d.autoSaveOnQuit
    }
}

enum Persist {
    static func load<T: Decodable>(_ type: T.Type, key: String) -> T? {
        guard let d = UserDefaults.standard.data(forKey: key) else { return nil }
        return try? JSONDecoder().decode(T.self, from: d)
    }
    static func save<T: Encodable>(_ v: T, key: String) {
        if let d = try? JSONEncoder().encode(v) { UserDefaults.standard.set(d, forKey: key) }
    }
}

/// Spectrum palettes, indexed as in zxmachine.h (bit0 B, bit1 R, bit2 G, bit3 bright).
enum Palette {
    static func table(_ kind: PaletteKind) -> [SIMD4<Float>] {
        let normal: Float, bright: Float = 1.0
        switch kind {
        case .ideal: normal = 215.0 / 255.0
        case .ula: normal = 205.0 / 255.0
        }
        var out = [SIMD4<Float>]()
        for i in 0..<16 {
            let b = Float(i & 1), r = Float((i >> 1) & 1), g = Float((i >> 2) & 1)
            let level: Float = (i & 8) != 0 ? bright : normal
            if i == 8 { out.append(SIMD4(0, 0, 0, 1)); continue }  // bright black = black
            if kind == .ula && (i & 7) != 0 {
                // The ULA drives the video DAC with luma-weighted levels; saturated
                // primaries sit slightly below the whites. Mild approximation.
                let k: Float = (i & 8) != 0 ? 1.0 : 0.97
                out.append(SIMD4(r * level * k, g * level * k, b * level * k, 1))
            } else {
                out.append(SIMD4(r * level, g * level, b * level, 1))
            }
        }
        return out
    }
}
