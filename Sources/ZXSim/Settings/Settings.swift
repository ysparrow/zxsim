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

    /// The NES's television is that of the console's region.
    func title(for machine: MachineKind, palRegion: Bool) -> String {
        self == .pal && machine == .nes && !palRegion ? "NTSC TV" : title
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
    /// NES only: how much of the colour subcarrier gets into the picture's brightness
    /// (0: none, as with separate luma and chroma; 1: a plain notch filter).
    var dotCrawl: Float = 0.5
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

    init() {}

    /// Decodes field by field: a missing or unreadable key falls back to its default,
    /// so stored profiles survive fields being added (or an enum case being removed).
    init(from decoder: Decoder) throws {
        let c = try decoder.container(keyedBy: CodingKeys.self)
        let d = CRTSettings()
        func v<T: Decodable>(_ key: CodingKeys, _ def: T) -> T { (try? c.decodeIfPresent(T.self, forKey: key)) ?? def }
        preset = v(.preset, d.preset)
        palette = v(.palette, d.palette)
        palEnabled = v(.palEnabled, d.palEnabled)
        chromaBandwidthMHz = v(.chromaBandwidthMHz, d.chromaBandwidthMHz)
        lumaBandwidthMHz = v(.lumaBandwidthMHz, d.lumaBandwidthMHz)
        delayLine = v(.delayLine, d.delayLine)
        dotCrawl = v(.dotCrawl, d.dotCrawl)
        phosphorDecay = v(.phosphorDecay, d.phosphorDecay)
        scanlines = v(.scanlines, d.scanlines)
        beamMin = v(.beamMin, d.beamMin)
        beamMax = v(.beamMax, d.beamMax)
        hSpot = v(.hSpot, d.hSpot)
        maskType = v(.maskType, d.maskType)
        maskStrength = v(.maskStrength, d.maskStrength)
        maskScale = v(.maskScale, d.maskScale)
        bloom = v(.bloom, d.bloom)
        bloomRadius = v(.bloomRadius, d.bloomRadius)
        curvature = v(.curvature, d.curvature)
        corner = v(.corner, d.corner)
        vignette = v(.vignette, d.vignette)
        noise = v(.noise, d.noise)
        jitter = v(.jitter, d.jitter)
        hum = v(.hum, d.hum)
        crtGamma = v(.crtGamma, d.crtGamma)
        saturation = v(.saturation, d.saturation)
        brightness = v(.brightness, d.brightness)
    }

    /// The slider range of every continuous parameter (single source of truth for the
    /// Display Settings window and for sanitising settings read from a file).
    static func limits() -> [(keyPath: WritableKeyPath<CRTSettings, Float>, range: ClosedRange<Float>)] {
        [(\.chromaBandwidthMHz, 0.3...4.0), (\.lumaBandwidthMHz, 1.5...7.0), (\.delayLine, 0...1),
         (\.dotCrawl, 0...1),
         (\.saturation, 0...1.6), (\.phosphorDecay, 0...0.9), (\.scanlines, 0...1),
         (\.beamMin, 0.15...0.7), (\.beamMax, 0.15...0.8), (\.hSpot, 0.15...1.0),
         (\.maskStrength, 0...1), (\.maskScale, 0.5...4), (\.bloom, 0...1), (\.bloomRadius, 0.5...4),
         (\.curvature, 0...0.4), (\.corner, 0...0.3), (\.vignette, 0...1),
         (\.noise, 0...1), (\.jitter, 0...1.5), (\.hum, 0...1),
         (\.crtGamma, 1.6...3.0), (\.brightness, 0.4...1.8)]
    }

    static func range(of keyPath: WritableKeyPath<CRTSettings, Float>) -> ClosedRange<Float> {
        limits().first { $0.keyPath == keyPath }?.range ?? 0...1
    }

    /// A copy with every value clamped to its slider range (non-finite values become the default).
    func sanitized() -> CRTSettings {
        var s = self
        let d = CRTSettings()
        for (kp, r) in Self.limits() {
            let x = s[keyPath: kp]
            s[keyPath: kp] = x.isFinite ? min(max(x, r.lowerBound), r.upperBound) : d[keyPath: kp]
        }
        return s
    }

    /// Same look, ignoring which preset label the settings carry.
    func sameLook(as other: CRTSettings) -> Bool {
        var a = self, b = other
        a.preset = .custom; b.preset = .custom
        return a == b
    }

    /// The built-in preset `p` as `machine` uses it.
    static func make(_ p: Preset, for machine: MachineKind) -> CRTSettings {
        machine == .spectrum ? make(p) : makeNES(p)
    }

    /// The NES presets. Its picture has 240 lines instead of 296 and wider dots, so scanlines
    /// are larger on screen and are kept gentler; `.pal` is the television of the NES's region.
    private static func makeNES(_ p: Preset) -> CRTSettings {
        var s = make(p)
        switch p {
        case .raw, .custom: break
        case .sharp:
            s.scanlines = 0.45; s.beamMin = 0.34; s.beamMax = 0.50; s.hSpot = 0.28
            s.brightness = 1.1
        case .pal:
            s.lumaBandwidthMHz = 4.2; s.chromaBandwidthMHz = 1.3
            s.phosphorDecay = 0.30; s.scanlines = 0.70; s.beamMin = 0.31; s.beamMax = 0.50; s.hSpot = 0.32
            s.bloom = 0.12
            s.maskStrength = 0.22; s.brightness = 1.12
        case .worn:
            s.lumaBandwidthMHz = 3.0; s.chromaBandwidthMHz = 0.9; s.dotCrawl = 0.85
            s.scanlines = 0.65; s.beamMin = 0.36; s.beamMax = 0.62; s.hSpot = 0.48; s.brightness = 1.12
        }
        return s
    }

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
    /// SAVE is completed by a ROM trap and recorded at once (see Tape recording).
    var fastSave = true
    var autoTape = true
    /// Opening a tape resets to BASIC and types LOAD "".
    var autoLoadTape = true
    var tapeSound = false
    var muted = false
    var joystick: JoystickMode = .keyboard
    /// Screen glare: bloom haze plus brightness-dependent beam widening
    /// (halation). Off gives clean edges around high-contrast objects.
    var glare = true
    /// Id of the television drawn around the picture (see Skin); nil: none.
    var skin: String?
    /// Save a state when quitting and offer to resume it at the next launch.
    var autoSaveOnQuit = false
    /// NES: exchange the two game controllers (player 1 and 2).
    var swapControllers = false
    /// NES: keyboard keys and gamepad buttons of both players.
    var nesControls = NESControls.standard

    init() {}

    /// Written by an earlier version: player 1's keys only.
    private enum OldKeys: String, CodingKey { case nesKeys }

    /// Decodes field by field so prefs saved by older versions (missing keys) still load.
    init(from decoder: Decoder) throws {
        let c = try decoder.container(keyedBy: CodingKeys.self)
        let d = AppPrefs()
        windowScale = try c.decodeIfPresent(Int.self, forKey: .windowScale) ?? d.windowScale
        aspectCorrection = try c.decodeIfPresent(Bool.self, forKey: .aspectCorrection) ?? d.aspectCorrection
        frameBlending = try c.decodeIfPresent(Bool.self, forKey: .frameBlending) ?? d.frameBlending
        showStatus = try c.decodeIfPresent(Bool.self, forKey: .showStatus) ?? d.showStatus
        fastLoad = try c.decodeIfPresent(Bool.self, forKey: .fastLoad) ?? d.fastLoad
        fastSave = try c.decodeIfPresent(Bool.self, forKey: .fastSave) ?? d.fastSave
        autoTape = try c.decodeIfPresent(Bool.self, forKey: .autoTape) ?? d.autoTape
        autoLoadTape = try c.decodeIfPresent(Bool.self, forKey: .autoLoadTape) ?? d.autoLoadTape
        tapeSound = try c.decodeIfPresent(Bool.self, forKey: .tapeSound) ?? d.tapeSound
        muted = try c.decodeIfPresent(Bool.self, forKey: .muted) ?? d.muted
        joystick = try c.decodeIfPresent(JoystickMode.self, forKey: .joystick) ?? d.joystick
        glare = try c.decodeIfPresent(Bool.self, forKey: .glare) ?? d.glare
        skin = try c.decodeIfPresent(String.self, forKey: .skin)
        autoSaveOnQuit = try c.decodeIfPresent(Bool.self, forKey: .autoSaveOnQuit) ?? d.autoSaveOnQuit
        swapControllers = try c.decodeIfPresent(Bool.self, forKey: .swapControllers) ?? d.swapControllers
        if let v = try c.decodeIfPresent(NESControls.self, forKey: .nesControls) { nesControls = v }
        else if let old = try? decoder.container(keyedBy: OldKeys.self).decode([Int].self, forKey: .nesKeys) {
            nesControls = NESControls(player1Keys: old)
        }
    }
}

enum Persist {
    /// Test and snapshot runs leave the user's preferences and recent documents alone.
    static let disabled: Bool = {
        let e = ProcessInfo.processInfo.environment
        return e["ZXSIM_NO_PERSIST"] != nil || e["ZXSIM_SNAPSHOT"] != nil
    }()

    static func load<T: Decodable>(_ type: T.Type, key: String) -> T? {
        guard let d = UserDefaults.standard.data(forKey: key) else { return nil }
        return try? JSONDecoder().decode(T.self, from: d)
    }
    static func save<T: Encodable>(_ v: T, key: String) {
        if disabled { return }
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
