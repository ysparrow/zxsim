import Foundation
import ZXArchive

/// The folder of battery saves: ~/Library/Application Support/ZXSim/NES Saves
/// (override: ZXSIM_NES_SAVES_DIR). The ROM index lives there too.
struct BatteryStore: Sendable {
    let directory: URL

    static var standard: BatteryStore {
        if let p = ProcessInfo.processInfo.environment["ZXSIM_NES_SAVES_DIR"], !p.isEmpty {
            return BatteryStore(directory: URL(fileURLWithPath: p, isDirectory: true))
        }
        let base = FileManager.default.urls(for: .applicationSupportDirectory, in: .userDomainMask)[0]
        return BatteryStore(directory: base.appendingPathComponent("ZXSim/NES Saves", isDirectory: true))
    }

    /// "<sanitised game name>-<crc32>.sav"
    func url(game: String, crc32: UInt32) -> URL {
        let n = StateStore.sanitize(game.isEmpty ? "NES" : game)
        return directory.appendingPathComponent(n + "-" + String(format: "%08x", crc32) + ".sav")
    }

    enum Loaded: Equatable {
        case none
        case data(Data)
        /// The file did not fit the cartridge; it was renamed to `movedTo`.
        case wrongSize(actual: Int, movedTo: URL)
        /// The file exists but cannot be read or moved aside: it must not be overwritten.
        case unusable(String)
    }

    func load(_ url: URL, expectedSize: Int) -> Loaded {
        let fm = FileManager.default
        guard fm.fileExists(atPath: url.path) else { return .none }
        let data: Data
        do { data = try Data(contentsOf: url) } catch { return .unusable(error.localizedDescription) }
        if data.count == expectedSize { return .data(data) }
        let dest = freeName(url, suffix: ".wrong-size.bak")
        do { try fm.moveItem(at: url, to: dest) } catch { return .unusable(error.localizedDescription) }
        return .wrongSize(actual: data.count, movedTo: dest)
    }

    /// "x.sav" + suffix, numbered if that exists.
    private func freeName(_ url: URL, suffix: String) -> URL {
        var candidate = URL(fileURLWithPath: url.path + suffix)
        var i = 2
        while FileManager.default.fileExists(atPath: candidate.path) {
            candidate = URL(fileURLWithPath: url.path + suffix.dropLast(4) + "-\(i).bak")
            i += 1
        }
        return candidate
    }

    /// Writes atomically, creating the folder if needed.
    func write(_ data: Data, to url: URL) throws {
        try FileManager.default.createDirectory(at: url.deletingLastPathComponent(), withIntermediateDirectories: true)
        try data.write(to: url, options: .atomic)
    }

    /// Keeps a copy of the file as "x.sav.bak" (before a save state replaces battery RAM).
    func backUp(_ url: URL) throws {
        guard FileManager.default.fileExists(atPath: url.path) else { return }
        try write(try Data(contentsOf: url), to: URL(fileURLWithPath: url.path + ".bak"))
    }
}

/// What is remembered per game, keyed by the CRC32 of its ROM: where it was last opened from
/// (a state only names its ROM) and the region chosen for it.
struct NESLibrary: Sendable {
    let file: URL

    struct Entry: Codable, Equatable, Sendable {
        var path: String?
        var bookmark: Data?
        var region: NESRegionChoice?
    }

    static var standard: NESLibrary { NESLibrary(file: BatteryStore.standard.directory.appendingPathComponent("rom-index.json")) }

    private func load() -> [String: Entry] {
        guard let d = try? Data(contentsOf: file), let m = try? JSONDecoder().decode([String: Entry].self, from: d) else { return [:] }
        return m
    }

    private func key(_ crc: UInt32) -> String { String(format: "%08x", crc) }

    private func change(_ crc: UInt32, _ body: (inout Entry) -> Void) {
        var m = load()
        var e = m[key(crc)] ?? Entry()
        body(&e)
        guard e != m[key(crc)] else { return }
        m[key(crc)] = e
        do {
            try FileManager.default.createDirectory(at: file.deletingLastPathComponent(), withIntermediateDirectories: true)
            let enc = JSONEncoder(); enc.outputFormatting = [.prettyPrinted, .sortedKeys]
            try enc.encode(m).write(to: file, options: .atomic)
        } catch { logErr("could not store the ROM index: \(error)") }
    }

    func entry(_ crc: UInt32) -> Entry? { load()[key(crc)] }
    func region(_ crc: UInt32) -> NESRegionChoice { entry(crc)?.region ?? .auto }
    func setRegion(_ r: NESRegionChoice, crc: UInt32) { change(crc) { $0.region = r == .auto ? nil : r } }
    func record(url: URL, crc: UInt32) {
        change(crc) {
            $0.path = url.path
            $0.bookmark = try? url.bookmarkData()
        }
    }

    /// Where the ROM was last opened from: the bookmark follows a moved file, the path is the fallback.
    func url(for crc: UInt32) -> URL? {
        guard let e = entry(crc) else { return nil }
        var stale = false
        if let b = e.bookmark, let u = try? URL(resolvingBookmarkData: b, bookmarkDataIsStale: &stale),
           FileManager.default.fileExists(atPath: u.path) { return u }
        if let p = e.path, FileManager.default.fileExists(atPath: p) { return URL(fileURLWithPath: p) }
        return nil
    }

    /// The indexed ROM, verified to have this CRC.
    func cartridge(for crc: UInt32) -> (cartridge: NESCartridge, url: URL)? {
        guard let u = url(for: crc), case .nesROM(let c) = FileRouter.route(u),
              NESCartridge.info(data: c.data, name: c.name).info?.crc32 == crc else { return nil }
        var cart = c
        cart.region = region(crc)
        return (cart, u)
    }
}

/// Which machine a file belongs to.
enum FileRouter {
    enum Route: Equatable {
        /// A .nes image, or the one inside a zip.
        case nesROM(NESCartridge)
        case nesState
        case spectrumState
        /// Everything else goes to the Spectrum, which reports what it cannot use.
        case spectrum
        case unsupported
        case unreadable
    }

    static func zipEntry(_ zip: Data, extensions: [String]) -> (data: Data, name: String)? {
        let cstrings = extensions.map { strdup($0) }
        defer { cstrings.forEach { free($0) } }
        var ptrs: [UnsafePointer<CChar>?] = cstrings.map { $0.map { UnsafePointer($0) } }
        var name = [CChar](repeating: 0, count: 256)
        var err = [CChar](repeating: 0, count: 256)
        var len = 0
        let out: UnsafeMutablePointer<UInt8>? = zip.withUnsafeBytes { raw in
            ptrs.withUnsafeMutableBufferPointer { p in
                zx_zip_extract(raw.bindMemory(to: UInt8.self).baseAddress, zip.count, p.baseAddress, Int32(p.count),
                               &name, name.count, &err, err.count, &len)
            }
        }
        guard let out else { return nil }
        defer { free(out) }
        return (Data(bytes: out, count: len), NESStrings.cstr(name))
    }

    static func route(_ url: URL) -> Route {
        let ext = url.pathExtension.lowercased()
        guard AppModel.fileExtensions.contains(ext) else { return .unsupported }
        switch ext {
        case "nesstate": return .nesState
        case "zxstate": return .spectrumState
        case "nes", "zip":
            guard let data = try? Data(contentsOf: url) else { return .unreadable }
            if ext == "nes" { return .nesROM(NESCartridge(data: data, name: url.lastPathComponent)) }
            if let e = zipEntry(data, extensions: ["nes"]) { return .nesROM(NESCartridge(data: e.data, name: e.name)) }
            return .spectrum
        default: return .spectrum
        }
    }

    static func isNES(_ url: URL) -> Bool {
        switch route(url) {
        case .nesROM, .nesState: return true
        default: return false
        }
    }
}
