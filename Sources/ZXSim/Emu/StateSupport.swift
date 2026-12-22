import Foundation
import ImageIO
import UniformTypeIdentifiers
import ZXMachine
import NESMachine

/// What the app needs to know about a saved state without loading it.
struct StateSummary: Sendable, Equatable {
    var title: String
    var created: Date?
    var frames: UInt64
    var hasTape: Bool
    var drives: [Int]
    var inTRDOS: Bool
    var thumbnail: Data?
    var machine = MachineKind.spectrum
    /// NES only: the ROM the state belongs to.
    var romCRC: UInt32 = 0
    var romName = ""
}

/// Swift side of the machine's save-state API. The functions that take a machine pointer must be
/// called on the emulation thread only.
enum StateCodec {
    static let fileExtension = "zxstate"

    /// The plain (ideal) palette used for thumbnails and snapshots: index bit0 B, bit1 R, bit2 G, bit3 bright.
    static let palette: [UInt32] = (0..<16).map { i in
        let v: UInt32 = i & 8 != 0 ? 255 : 205
        let b: UInt32 = (i & 1) != 0 ? v : 0, r: UInt32 = (i & 2) != 0 ? v : 0, g: UInt32 = (i & 4) != 0 ? v : 0
        return 0xFF00_0000 | (b << 16) | (g << 8) | r      // RGBA, little endian
    }

    /// PNG of a framebuffer (352x296 palette indices) in the plain palette.
    static func png(framebuffer fb: UnsafePointer<UInt8>) -> Data? {
        let w = Int(ZX_SCREEN_W), h = Int(ZX_SCREEN_H)
        var px = [UInt32](repeating: 0, count: w * h)
        for i in 0..<(w * h) { px[i] = palette[Int(fb[i] & 15)] }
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

    private static func cstr(_ a: [CChar]) -> String {
        String(decoding: a.prefix { $0 != 0 }.map { UInt8(bitPattern: $0) }, as: UTF8.self)
    }

    /// Serialises the machine (emulation thread). The thumbnail is the current framebuffer.
    static func save(machine m: OpaquePointer, title: String, date: Date) -> Data? {
        let thumb = zx_machine_framebuffer(m).flatMap { png(framebuffer: $0) }
        var result: Data?
        title.withCString { t in
            var meta = ZXStateMeta()
            meta.title = t
            meta.created = UInt64(max(0, date.timeIntervalSince1970))
            func run(_ ptr: UnsafePointer<UInt8>?, _ count: Int) {
                meta.thumb = ptr; meta.thumb_len = count; meta.thumb_format = ptr == nil ? 0 : UInt32(ZX_THUMB_PNG)
                let n = zx_machine_save_state(m, &meta, nil, 0)
                guard n > 0 else { return }
                var buf = Data(count: n)
                let got = buf.withUnsafeMutableBytes { zx_machine_save_state(m, &meta, $0.bindMemory(to: UInt8.self).baseAddress, n) }
                if got == n { result = buf }
            }
            if let thumb { thumb.withUnsafeBytes { run($0.bindMemory(to: UInt8.self).baseAddress, thumb.count) } } else { run(nil, 0) }
        }
        return result
    }

    /// Restores a state (emulation thread). `warning` is set on success when the file came from other ROMs.
    static func load(machine m: OpaquePointer, data: Data) -> (error: String?, warning: String?) {
        var err = [CChar](repeating: 0, count: 256)
        let ok = data.withUnsafeBytes { raw -> Int32 in
            zx_machine_load_state(m, raw.bindMemory(to: UInt8.self).baseAddress, data.count, &err, err.count)
        }
        let msg = cstr(err)
        if ok == 0 { return (msg.isEmpty ? "The state could not be loaded." : msg, nil) }
        return (nil, msg.isEmpty ? nil : msg)
    }

    /// Standard `.z80` v3 snapshot of the current machine (emulation thread).
    static func z80(machine m: OpaquePointer) -> Data? {
        let n = zx_machine_save_z80(m, nil, 0)
        guard n > 0 else { return nil }
        var buf = Data(count: n)
        let got = buf.withUnsafeMutableBytes { zx_machine_save_z80(m, $0.bindMemory(to: UInt8.self).baseAddress, n) }
        return got == n ? buf : nil
    }

    /// Reads the description of a state file (any thread; does not touch a machine).
    static func summary(of data: Data) -> StateSummary? {
        data.withUnsafeBytes { raw -> StateSummary? in
            guard let base = raw.bindMemory(to: UInt8.self).baseAddress else { return nil }
            var info = ZXStateInfo()
            var err = [CChar](repeating: 0, count: 128)
            guard zx_state_read_info(base, data.count, &info, &err, err.count) != 0 else { return nil }
            let title = info.title.map { String(decoding: UnsafeRawBufferPointer(start: $0, count: info.title_len), as: UTF8.self) } ?? ""
            var thumb: Data?
            if info.thumb_format == UInt32(ZX_THUMB_PNG), let p = info.thumb { thumb = Data(bytes: p, count: info.thumb_len) }
            return StateSummary(title: title, created: info.created > 0 ? Date(timeIntervalSince1970: TimeInterval(info.created)) : nil,
                                frames: info.frames, hasTape: info.has_tape != 0,
                                drives: (0..<4).filter { info.drive_mask & (1 << UInt32($0)) != 0 },
                                inTRDOS: info.trdos_paged != 0, thumbnail: thumb)
        }
    }
}

extension StateCodec {
    static let nesFileExtension = "nesstate"

    static func fileExtension(for machine: MachineKind) -> String { machine == .nes ? nesFileExtension : fileExtension }
    static func machine(ofFile url: URL) -> MachineKind? {
        switch url.pathExtension.lowercased() {
        case fileExtension: return .spectrum
        case nesFileExtension: return .nes
        default: return nil
        }
    }

    /// Reads the description of a .nesstate; `error` says why it cannot be read.
    static func nesSummary(of data: Data) -> (summary: StateSummary?, error: String?) {
        data.withUnsafeBytes { raw -> (StateSummary?, String?) in
            var info = NESStateInfo()
            var err = [CChar](repeating: 0, count: 256)
            guard let base = raw.bindMemory(to: UInt8.self).baseAddress,
                  nes_state_read_info(base, data.count, &info, &err, err.count) != 0 else {
                let m = NESStrings.cstr(err)
                return (nil, m.isEmpty ? "This is not a NES saved state." : m)
            }
            func text(_ p: UnsafePointer<CChar>?, _ n: Int) -> String {
                p.map { String(decoding: UnsafeRawBufferPointer(start: $0, count: n), as: UTF8.self) } ?? ""
            }
            var thumb: Data?
            if info.thumb_format == UInt32(NES_THUMB_PNG), let p = info.thumb { thumb = Data(bytes: p, count: info.thumb_len) }
            return (StateSummary(title: text(info.title, info.title_len),
                                 created: info.created > 0 ? Date(timeIntervalSince1970: TimeInterval(info.created)) : nil,
                                 frames: info.frames, hasTape: false, drives: [], inTRDOS: false, thumbnail: thumb,
                                 machine: .nes, romCRC: info.rom_crc32, romName: text(info.rom_name, info.rom_name_len)), nil)
        }
    }
}

/// One saved state in the States folder.
struct StateEntry: Identifiable, Sendable, Equatable {
    enum Kind: String, Sendable { case quick = "Quick save", auto = "Auto-save", saved = "Saved" }
    var url: URL
    var summary: StateSummary
    var date: Date                 // when it was saved (file header, else file date)
    var kind: Kind
    var id: URL { url }

    /// "tape", "disk A", "tape, disk A+B", ...
    var contents: String {
        var parts: [String] = []
        if summary.hasTape { parts.append("tape") }
        if !summary.drives.isEmpty {
            parts.append("disk " + summary.drives.map { String(UnicodeScalar(UInt8(65 + $0))) }.joined(separator: "+"))
        }
        if summary.inTRDOS { parts.append("in TR-DOS") }
        return parts.joined(separator: ", ")
    }
}

/// The folder of saved states: ~/Library/Application Support/ZXSim/States (override: ZXSIM_STATES_DIR).
struct StateStore: Sendable {
    let directory: URL

    static var standard: StateStore {
        if let p = ProcessInfo.processInfo.environment["ZXSIM_STATES_DIR"], !p.isEmpty {
            return StateStore(directory: URL(fileURLWithPath: p, isDirectory: true))
        }
        let base = FileManager.default.urls(for: .applicationSupportDirectory, in: .userDomainMask)[0]
        return StateStore(directory: base.appendingPathComponent("ZXSim/States", isDirectory: true))
    }

    static let quickSuffix = ".quick"
    static let autosaveName = "Auto-save on quit"

    /// A file-system safe version of a program name.
    static func sanitize(_ name: String) -> String {
        var s = name.unicodeScalars.map { u -> Character in
            if u.value < 32 || "/\\:*?\"<>|".unicodeScalars.contains(u) { return "_" }
            return Character(u)
        }.map(String.init).joined()
        s = s.trimmingCharacters(in: CharacterSet.whitespaces.union(CharacterSet(charactersIn: ".")))
        if s.count > 80 { s = String(s.prefix(80)).trimmingCharacters(in: .whitespaces) }
        return s.isEmpty ? "Spectrum" : s
    }

    private static func fallbackName(_ machine: MachineKind) -> String { machine == .nes ? "NES" : "Spectrum" }

    func quickURL(program: String?, machine: MachineKind = .spectrum) -> URL {
        directory.appendingPathComponent(Self.sanitize(program ?? Self.fallbackName(machine)) + Self.quickSuffix
                                         + "." + StateCodec.fileExtension(for: machine))
    }

    func autosaveURL(_ machine: MachineKind) -> URL {
        directory.appendingPathComponent(Self.autosaveName + "." + StateCodec.fileExtension(for: machine))
    }
    var autosaveURL: URL { autosaveURL(.spectrum) }

    /// The newer of the two auto-saves: the one to offer at launch.
    func newestAutosave() -> StateEntry? {
        // By file time: the header only has whole seconds, and both machines may be saved at one quit.
        func written(_ u: URL) -> Date {
            (try? FileManager.default.attributesOfItem(atPath: u.path)[.modificationDate] as? Date) ?? .distantPast
        }
        return MachineKind.allCases.compactMap { entry(at: autosaveURL($0)) }.max { written($0.url) < written($1.url) }
    }

    /// "Exolon 2026-12-21 19.40.05.zxstate"
    func suggestedName(program: String?, date: Date = Date(), machine: MachineKind = .spectrum) -> String {
        let f = DateFormatter()
        f.locale = Locale(identifier: "en_US_POSIX")
        f.dateFormat = "yyyy-MM-dd HH.mm.ss"
        return Self.sanitize(program ?? Self.fallbackName(machine)) + " " + f.string(from: date) + "."
            + StateCodec.fileExtension(for: machine)
    }

    func kind(of url: URL) -> StateEntry.Kind {
        let base = url.deletingPathExtension().lastPathComponent
        if base == Self.autosaveName { return .auto }
        if base.hasSuffix(Self.quickSuffix) { return .quick }
        return .saved
    }

    func ensureDirectory() throws {
        try FileManager.default.createDirectory(at: directory, withIntermediateDirectories: true)
    }

    func entry(at url: URL) -> StateEntry? {
        guard let data = try? Data(contentsOf: url, options: .mappedIfSafe),
              let s = StateCodec.machine(ofFile: url) == .nes ? StateCodec.nesSummary(of: data).summary
                                                              : StateCodec.summary(of: data) else { return nil }
        let mtime = (try? url.resourceValues(forKeys: [.contentModificationDateKey]))?.contentModificationDate
        return StateEntry(url: url, summary: s, date: s.created ?? mtime ?? .distantPast, kind: kind(of: url))
    }

    /// All readable states, newest first.
    func entries() -> [StateEntry] {
        let urls = (try? FileManager.default.contentsOfDirectory(at: directory, includingPropertiesForKeys: nil)) ?? []
        return urls.filter { StateCodec.machine(ofFile: $0) != nil }
            .compactMap { entry(at: $0) }
            .sorted { $0.date > $1.date }
    }

    /// Is there any quick save? Looks at file names only.
    var hasQuickState: Bool { hasQuickState(.spectrum) }

    func hasQuickState(_ machine: MachineKind) -> Bool {
        let urls = (try? FileManager.default.contentsOfDirectory(at: directory, includingPropertiesForKeys: nil)) ?? []
        return urls.contains { kind(of: $0) == .quick && StateCodec.machine(ofFile: $0) == machine }
    }

    /// The state "Load State" restores: this program's quick slot, else the newest quick save of any program.
    func quickLoadTarget(program: String?, machine: MachineKind = .spectrum) -> StateEntry? {
        if let p = program {
            let u = quickURL(program: p, machine: machine)
            if FileManager.default.fileExists(atPath: u.path), let e = entry(at: u) { return e }
        }
        return entries().first { $0.kind == .quick && $0.summary.machine == machine }
    }

    /// Writes atomically, creating the folder if needed.
    func write(_ data: Data, to url: URL) throws {
        try FileManager.default.createDirectory(at: url.deletingLastPathComponent(), withIntermediateDirectories: true)
        try data.write(to: url, options: .atomic)
    }
}
