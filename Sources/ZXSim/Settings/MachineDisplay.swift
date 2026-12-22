import Foundation

/// The complete look of one machine. Each machine has its own; `AppModel` keeps the active
/// machine's in `settings`, `prefs` and `profileLibrary.activeID` and the other one here.
struct MachineDisplay: Equatable, Sendable {
    var crt = CRTSettings()
    var glare = true
    var aspectCorrection = true
    var frameBlending = true
    var skin: String?
    var activeProfileID: UUID?
    /// NES "Crop Overscan"; nil = not chosen, so the region decides.
    var cropOverscan: Bool?

    /// Lines hidden at the top and at the bottom: by default 8 on NTSC, whose televisions
    /// cut them off, and none on PAL and Dendy.
    static func cropLines(_ choice: Bool?, palRegion: Bool) -> Int { choice ?? !palRegion ? 8 : 0 }

    static var nesDefault: MachineDisplay { MachineDisplay(crt: CRTSettings.make(.pal, for: .nes)) }
}

/// Where the looks are kept. The Spectrum's are where they always were (the CRT settings under
/// their own key, the display options among the app preferences); the NES has keys of its own.
enum MachineDisplayStore {
    static let crtKey = "crt.settings.v1", prefsKey = "app.prefs.v1"
    static let nesCRTKey = "nes.crt.settings.v1", nesDisplayKey = "nes.display.v1"

    private struct NESDisplay: Codable {
        var glare: Bool?, aspectCorrection: Bool?, frameBlending: Bool?, cropOverscan: Bool?, skin: String?
    }

    private static func decode<T: Decodable>(_ type: T.Type, _ key: String, _ defaults: UserDefaults) -> T? {
        defaults.data(forKey: key).flatMap { try? JSONDecoder().decode(T.self, from: $0) }
    }

    private static func encode<T: Encodable>(_ v: T, _ key: String, _ defaults: UserDefaults) {
        if let d = try? JSONEncoder().encode(v) { defaults.set(d, forKey: key) }
    }

    static func load(_ machine: MachineKind, _ defaults: UserDefaults = .standard) -> MachineDisplay {
        var look: MachineDisplay
        switch machine {
        case .spectrum:
            let p = decode(AppPrefs.self, prefsKey, defaults) ?? AppPrefs()
            look = MachineDisplay(crt: decode(CRTSettings.self, crtKey, defaults) ?? CRTSettings(), glare: p.glare,
                                  aspectCorrection: p.aspectCorrection, frameBlending: p.frameBlending, skin: p.skin)
        case .nes:
            look = .nesDefault
            look.crt = decode(CRTSettings.self, nesCRTKey, defaults) ?? look.crt
            if let d = decode(NESDisplay.self, nesDisplayKey, defaults) {
                look.glare = d.glare ?? look.glare
                look.aspectCorrection = d.aspectCorrection ?? look.aspectCorrection
                look.frameBlending = d.frameBlending ?? look.frameBlending
                look.cropOverscan = d.cropOverscan
                look.skin = d.skin
            }
        }
        look.activeProfileID = DisplayProfileStore.activeID(machine, defaults)
        return look
    }

    static func saveCRT(_ crt: CRTSettings, _ machine: MachineKind, _ defaults: UserDefaults = .standard) {
        encode(crt, machine == .nes ? nesCRTKey : crtKey, defaults)
    }

    /// Writes the app preferences. `prefs` holds the display options of `live`, the machine
    /// whose look is in use; those in the shared preferences record are always the Spectrum's,
    /// taken from `other` while the NES is live.
    static func savePrefs(_ prefs: AppPrefs, live: MachineKind, other: MachineDisplay, cropOverscan: Bool?,
                          _ defaults: UserDefaults = .standard) {
        var shared = prefs
        if live == .nes {
            shared.glare = other.glare
            shared.aspectCorrection = other.aspectCorrection
            shared.frameBlending = other.frameBlending
            shared.skin = other.skin
            encode(NESDisplay(glare: prefs.glare, aspectCorrection: prefs.aspectCorrection,
                              frameBlending: prefs.frameBlending, cropOverscan: cropOverscan, skin: prefs.skin), nesDisplayKey, defaults)
        }
        encode(shared, prefsKey, defaults)
    }
}
