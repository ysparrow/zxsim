import Foundation

/// Everything a Display Profile captures: the complete CRT pipeline plus the display
/// options that belong to "the look". Window size, status overlay and all machine/tape
/// options are deliberately not part of a profile.
struct DisplayLook: Codable, Equatable, Sendable {
    var crt: CRTSettings = { var s = CRTSettings(); s.preset = .custom; return s }()
    var glare = true
    var aspectCorrection = true
    var frameBlending = true
    /// Id of the skin (see Skin); nil: none.
    var skin: String?

    init() {}

    init(crt: CRTSettings, glare: Bool, aspectCorrection: Bool, frameBlending: Bool, skin: String? = nil) {
        self.crt = crt; self.glare = glare; self.aspectCorrection = aspectCorrection; self.frameBlending = frameBlending
        self.skin = skin
        normalize()
    }

    /// Tolerant: missing or unreadable keys fall back to defaults; values are clamped to the slider ranges.
    init(from decoder: Decoder) throws {
        let c = try decoder.container(keyedBy: CodingKeys.self)
        let d = DisplayLook()
        crt = (try? c.decodeIfPresent(CRTSettings.self, forKey: .crt)) ?? d.crt
        glare = (try? c.decodeIfPresent(Bool.self, forKey: .glare)) ?? d.glare
        aspectCorrection = (try? c.decodeIfPresent(Bool.self, forKey: .aspectCorrection)) ?? d.aspectCorrection
        frameBlending = (try? c.decodeIfPresent(Bool.self, forKey: .frameBlending)) ?? d.frameBlending
        skin = try? c.decodeIfPresent(String.self, forKey: .skin)
        normalize()
    }

    /// A profile's settings always carry the "Custom" label and in-range values.
    private mutating func normalize() {
        crt = crt.sanitized()
        crt.preset = .custom
    }

    /// Equality for the "modified" state: the preset label is irrelevant.
    func matches(_ other: DisplayLook) -> Bool {
        crt.sameLook(as: other.crt) && glare == other.glare
            && aspectCorrection == other.aspectCorrection && frameBlending == other.frameBlending && skin == other.skin
    }
}

/// A named, user-defined display look.
struct DisplayProfile: Codable, Equatable, Identifiable, Sendable {
    var id: UUID
    var name: String
    var look: DisplayLook

    init(id: UUID = UUID(), name: String, look: DisplayLook) {
        self.id = id; self.name = name; self.look = look
    }

    init(from decoder: Decoder) throws {
        let c = try decoder.container(keyedBy: CodingKeys.self)
        id = (try? c.decodeIfPresent(UUID.self, forKey: .id)) ?? UUID()
        name = (try? c.decodeIfPresent(String.self, forKey: .name)) ?? "Profile"
        look = (try? c.decodeIfPresent(DisplayLook.self, forKey: .look)) ?? DisplayLook()
    }
}

/// The on-disk format of an exported profile (`.json`).
struct DisplayProfileFile: Codable, Equatable, Sendable {
    static let formatID = "zxsim-display-profile"
    static let currentVersion = 1

    enum ImportError: Error, Equatable {
        case notAProfile
        case newerVersion(Int)
        var message: String {
            switch self {
            case .notAProfile: return "This file is not a ZXSim display profile."
            case .newerVersion(let v): return "This profile was written by a newer version of ZXSim (format \(v))."
            }
        }
    }

    var format = DisplayProfileFile.formatID
    var version = DisplayProfileFile.currentVersion
    var name: String
    var look: DisplayLook

    init(_ profile: DisplayProfile) { name = profile.name; look = profile.look }

    func encoded() throws -> Data {
        let e = JSONEncoder()
        e.outputFormatting = [.prettyPrinted, .sortedKeys]
        return try e.encode(self)
    }

    /// Decodes an exported file. Everything but the format marker is tolerant.
    static func decode(_ data: Data) throws -> DisplayProfileFile {
        guard let f = try? JSONDecoder().decode(DisplayProfileFile.self, from: data), f.format == formatID else {
            throw ImportError.notAProfile
        }
        if f.version > currentVersion { throw ImportError.newerVersion(f.version) }
        return f
    }

    init(from decoder: Decoder) throws {
        let c = try decoder.container(keyedBy: CodingKeys.self)
        format = (try? c.decodeIfPresent(String.self, forKey: .format)) ?? ""
        version = (try? c.decodeIfPresent(Int.self, forKey: .version)) ?? Self.currentVersion
        name = (try? c.decodeIfPresent(String.self, forKey: .name)) ?? "Imported"
        look = (try? c.decodeIfPresent(DisplayLook.self, forKey: .look)) ?? DisplayLook()
    }
}

/// The user's profiles and which one is active. Pure value type: all rules (names,
/// "modified" state, add/rename/delete) live here so they can be unit-tested.
struct DisplayProfileLibrary: Equatable, Sendable {
    static let maxNameLength = 60
    private(set) var profiles: [DisplayProfile] = []
    /// The profile the current settings were taken from (nil = a built-in preset or custom settings).
    var activeID: UUID?

    init(profiles: [DisplayProfile] = [], activeID: UUID? = nil) {
        self.profiles = profiles
        self.activeID = profiles.contains { $0.id == activeID } ? activeID : nil
    }

    enum NameError: Error, Equatable {
        case empty
        case tooLong
        case reserved
        /// A profile with this name exists (the associated value is its id).
        case duplicate(UUID)

        var message: String {
            switch self {
            case .empty: return "Enter a name for the profile."
            case .tooLong: return "The name can have at most \(DisplayProfileLibrary.maxNameLength) characters."
            case .reserved: return "This name is used by a built-in preset. Choose another name."
            case .duplicate: return "A profile with this name already exists."
            }
        }
    }

    // MARK: Names

    /// Trims surrounding whitespace and newlines.
    static func normalize(_ raw: String) -> String { raw.trimmingCharacters(in: .whitespacesAndNewlines) }

    private static func same(_ a: String, _ b: String) -> Bool {
        a.compare(b, options: [.caseInsensitive, .diacriticInsensitive]) == .orderedSame
    }

    static func isReserved(_ name: String) -> Bool {
        Preset.allCases.contains { same($0.title, name) || same($0.title(for: .nes, palRegion: false), name) }
    }

    /// Validates a user-entered name. `excluding` is the profile being renamed (it may keep its own name).
    func validate(_ raw: String, excluding: UUID? = nil) -> Result<String, NameError> {
        let n = Self.normalize(raw)
        if n.isEmpty { return .failure(.empty) }
        if n.count > Self.maxNameLength { return .failure(.tooLong) }
        if Self.isReserved(n) { return .failure(.reserved) }
        if let d = profiles.first(where: { $0.id != excluding && Self.same($0.name, n) }) { return .failure(.duplicate(d.id)) }
        return .success(n)
    }

    /// A free name derived from `base` ("Name", "Name 2", ...), for imports.
    func uniqueName(from base: String) -> String {
        var b = Self.normalize(base)
        if b.isEmpty { b = "Profile" }
        if b.count > Self.maxNameLength { b = String(b.prefix(Self.maxNameLength)) }
        func free(_ n: String) -> Bool { validate(n) == .success(n) }
        if free(b) { return b }
        for i in 2... {
            let suffix = " \(i)"
            let n = String(b.prefix(Self.maxNameLength - suffix.count)) + suffix
            if free(n) { return n }
        }
        return b
    }

    // MARK: Lookup

    func profile(id: UUID?) -> DisplayProfile? { id.flatMap { id in profiles.first { $0.id == id } } }
    var activeProfile: DisplayProfile? { profile(id: activeID) }

    /// True when a profile is active and the current look differs from the stored one.
    func isModified(current: DisplayLook) -> Bool {
        guard let p = activeProfile else { return false }
        return !p.look.matches(current)
    }

    /// Title for menus and the preset popup, e.g. "My TV (modified)".
    func title(of profile: DisplayProfile, current: DisplayLook) -> String {
        profile.id == activeID && isModified(current: current) ? profile.name + " (modified)" : profile.name
    }

    // MARK: Mutation (names must have been validated)

    /// Adds a profile and makes it active.
    @discardableResult
    mutating func add(name: String, look: DisplayLook) -> DisplayProfile {
        let p = DisplayProfile(name: name, look: look)
        profiles.append(p)
        activeID = p.id
        return p
    }

    mutating func update(id: UUID, look: DisplayLook) {
        guard let i = profiles.firstIndex(where: { $0.id == id }) else { return }
        profiles[i].look = look
    }

    mutating func rename(id: UUID, to name: String) {
        guard let i = profiles.firstIndex(where: { $0.id == id }) else { return }
        profiles[i].name = name
    }

    mutating func delete(id: UUID) {
        profiles.removeAll { $0.id == id }
        if activeID == id { activeID = nil }
    }
}

/// UserDefaults persistence (JSON). Keys: `display.profiles.v1` (array of profiles) and
/// `display.activeProfile.v1` (UUID string).
enum DisplayProfileStore {
    static let profilesKey = "display.profiles.v1"
    static let activeKey = "display.activeProfile.v1"

    /// Decodes one array element without failing the whole array when it is unreadable.
    private struct Lossy: Decodable {
        let value: DisplayProfile?
        init(from decoder: Decoder) throws { value = try? DisplayProfile(from: decoder) }
    }

    /// The NES's active profile; the profiles themselves are shared.
    static let nesActiveKey = "display.activeProfile.nes.v1"

    static func activeID(_ machine: MachineKind, _ defaults: UserDefaults = .standard) -> UUID? {
        defaults.string(forKey: machine == .nes ? nesActiveKey : activeKey).flatMap { UUID(uuidString: $0) }
    }

    static func load(_ defaults: UserDefaults = .standard) -> DisplayProfileLibrary {
        var profiles: [DisplayProfile] = []
        if let d = defaults.data(forKey: profilesKey), let items = try? JSONDecoder().decode([Lossy].self, from: d) {
            for p in items.compactMap(\.value) where !profiles.contains(where: { $0.id == p.id }) { profiles.append(p) }
        }
        let active = defaults.string(forKey: activeKey).flatMap { UUID(uuidString: $0) }
        return DisplayProfileLibrary(profiles: profiles, activeID: active)
    }

    /// `machine` is the one whose active profile `lib.activeID` is.
    static func save(_ lib: DisplayProfileLibrary, _ defaults: UserDefaults = .standard, machine: MachineKind = .spectrum) {
        if let d = try? JSONEncoder().encode(lib.profiles) { defaults.set(d, forKey: profilesKey) }
        let key = machine == .nes ? nesActiveKey : activeKey
        if let id = lib.activeID { defaults.set(id.uuidString, forKey: key) } else { defaults.removeObject(forKey: key) }
    }
}
