import Foundation
import AppKit

final class UnfairLock: @unchecked Sendable {
    private let p: UnsafeMutablePointer<os_unfair_lock>
    init() { p = .allocate(capacity: 1); p.initialize(to: os_unfair_lock()) }
    deinit { p.deallocate() }
    func lock() { os_unfair_lock_lock(p) }
    func unlock() { os_unfair_lock_unlock(p) }
    func tryLock() -> Bool { os_unfair_lock_trylock(p) }
    @inline(__always) func withLock<T>(_ body: () throws -> T) rethrows -> T {
        lock(); defer { unlock() }
        return try body()
    }
}

/// Result handed from the emulation thread back to a blocked caller (quit time).
final class Box<T: Sendable>: @unchecked Sendable {
    private let lock = UnfairLock()
    private var value: T?
    func set(_ v: T) { lock.withLock { value = v } }
    func get() -> T? { lock.withLock { value } }
}

func logErr(_ s: String) {
    FileHandle.standardError.write(Data(("[ZXSim] " + s + "\n").utf8))
}

/// Finds files shipped with the app (SwiftPM resource bundle, .app Resources, source tree).
enum ResourceLocator {
    static func url(_ name: String) -> URL? {
        let fm = FileManager.default
        var dirs: [URL] = []
        let bundleName = "ZXSim_ZXSim.bundle"
        if let r = Bundle.main.resourceURL {
            dirs += [r, r.appendingPathComponent(bundleName), r.appendingPathComponent(bundleName + "/Resources"),
                     r.appendingPathComponent(bundleName + "/Contents/Resources"), r.appendingPathComponent("Resources")]
        }
        let exeDir = Bundle.main.bundleURL
        dirs += [exeDir.appendingPathComponent(bundleName), exeDir.appendingPathComponent(bundleName + "/Resources"), exeDir]
        // Development fallback: the source tree.
        dirs.append(URL(fileURLWithPath: #filePath).deletingLastPathComponent().deletingLastPathComponent().appendingPathComponent("Resources"))
        for d in dirs {
            let u = d.appendingPathComponent(name)
            if fm.fileExists(atPath: u.path) { return u }
        }
        return nil
    }

    /// Walks up from the executable and cwd looking for roms/<name>.
    static func devROM(_ name: String) -> URL? {
        let fm = FileManager.default
        var starts = [URL(fileURLWithPath: fm.currentDirectoryPath), Bundle.main.bundleURL]
        if let e = Bundle.main.executableURL { starts.append(e.deletingLastPathComponent()) }
        for s in starts {
            var d = s
            for _ in 0..<8 {
                let u = d.appendingPathComponent("roms/" + name)
                if fm.fileExists(atPath: u.path) { return u }
                d = d.deletingLastPathComponent()
            }
        }
        return nil
    }
}

@MainActor
enum RomManager {
    static var supportDir: URL {
        let base = FileManager.default.urls(for: .applicationSupportDirectory, in: .userDomainMask)[0]
        return base.appendingPathComponent("ZXSim", isDirectory: true)
    }

    static func find(_ name: String) -> Data? {
        var candidates: [URL] = []
        if name == "48.rom", let env = ProcessInfo.processInfo.environment["ZXSIM_ROM"] { candidates.append(URL(fileURLWithPath: env)) }
        candidates.append(supportDir.appendingPathComponent(name))
        if let u = ResourceLocator.url(name) { candidates.append(u) }
        if let u = ResourceLocator.devROM(name) { candidates.append(u) }
        for c in candidates {
            if let d = try? Data(contentsOf: c), d.count == 16384 { return d }
        }
        return nil
    }

    /// Asks for a ROM file, validates its size and copies it to Application Support.
    static func prompt(name: String, title: String, message: String) -> Data? {
        let alert = NSAlert()
        alert.messageText = title
        alert.informativeText = message
        alert.addButton(withTitle: "Choose File…")
        alert.addButton(withTitle: "Cancel")
        guard alert.runModal() == .alertFirstButtonReturn else { return nil }
        return choose(name: name)
    }

    enum LaunchChoice { case rom(Data), nesOnly, quit }

    /// At launch without 48.rom: choose it, go on with the NES only, or quit.
    static func promptAtLaunch() -> LaunchChoice {
        let alert = NSAlert()
        alert.messageText = "48K ROM not found"
        alert.informativeText = "The ZX Spectrum needs the 16 KB 48K ROM image (48.rom). Choose the file; it will be copied to ~/Library/Application Support/ZXSim/. You can also go on with only the NES."
        alert.addButton(withTitle: "Choose File…")
        alert.addButton(withTitle: "NES Only")
        alert.addButton(withTitle: "Quit")
        switch alert.runModal() {
        case .alertFirstButtonReturn: return choose(name: "48.rom").map { .rom($0) } ?? .quit
        case .alertSecondButtonReturn: return .nesOnly
        default: return .quit
        }
    }

    static func choose(name: String) -> Data? {
        let panel = NSOpenPanel()
        panel.message = "Select a 16384-byte ROM image (\(name))"
        panel.canChooseFiles = true
        panel.canChooseDirectories = false
        guard panel.runModal() == .OK, let url = panel.url else { return nil }
        guard let d = try? Data(contentsOf: url), d.count == 16384 else {
            let a = NSAlert(); a.messageText = "Not a 16K ROM image"
            a.informativeText = "\(url.lastPathComponent) must be exactly 16384 bytes."
            a.runModal()
            return nil
        }
        do {
            try FileManager.default.createDirectory(at: supportDir, withIntermediateDirectories: true)
            try d.write(to: supportDir.appendingPathComponent(name))
        } catch { logErr("could not store ROM: \(error)") }
        return d
    }
}
