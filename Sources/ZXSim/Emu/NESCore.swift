import Foundation
import QuartzCore
import NESMachine

/// What the UI needs to know about the NES, whether or not it is the active machine.
struct NESStatus: Sendable, Equatable {
    var hasCartridge = false
    var gameName = ""
    var crc32: UInt32 = 0
    var mapper = 0
    var region = NESRegionChoice.ntsc          // in use, never .auto
    var detectedRegion = NESRegionChoice.ntsc
    var regionChoice = NESRegionChoice.auto
    var pixelAspect: Float = 8.0 / 7.0
    var hasBattery = false
    /// Battery RAM has changed and is not yet in its file.
    var batteryDirty = false
    /// The last failure to write a battery save, and how many there have been.
    var saveError: String?
    var saveErrorCount = 0
}

/// The result of loading a cartridge or a state.
struct NESLoadResult: Sendable {
    var error: String?
    /// Something the user should know although the load worked.
    var warning: String?
}

/// The NES as a `MachineCore`: the only code on the emulation side that drives nes_*.
/// Created, used and closed on the emulation thread only.
final class NESCore: MachineCore {
    let kind = MachineKind.nes

    /// Battery RAM is written this long after the last change, and at the latest this long after the first.
    static let quietDelay = 2.0, maxDelay = 10.0

    /// Internal so that tests can look into the machine.
    private(set) var machine: OpaquePointer
    private let store: BatteryStore
    private let sampleRate: Int
    private let clock: () -> Double

    private var choice = NESRegionChoice.auto
    private var cart: NESCartInfo?
    private var gameName = ""
    private var saveURL: URL?               // nil: never write (no battery, or the file is unusable)
    private var saved = Data()              // what the file holds, or the RAM at load
    private var firstChange: Double?
    private var lastChange = 0.0
    private var saveError: String?
    private var saveErrorCount = 0

    init?(sampleRate: Int, store: BatteryStore = .standard, clock: @escaping () -> Double = { CACurrentMediaTime() }) {
        guard let m = nes_machine_create() else { logErr("nes_machine_create failed"); return nil }
        machine = m
        self.store = store
        self.sampleRate = sampleRate
        self.clock = clock
        nes_machine_set_audio_rate(m, Int32(sampleRate))
    }

    func close() {
        flush()
        nes_machine_free(machine)
    }

    var region: NESRegion { nes_machine_region(machine) }
    var frameSeconds: Double { nes_region_frame_seconds(region) }

    func runFrame() {
        nes_machine_run_frame(machine)
        if nes_machine_battery_dirty(machine, 1) != 0 { noteChange(clock()) }
    }

    func publish(to mailbox: FrameMailbox, timestamp: Double) {
        guard let fb = nes_machine_framebuffer(machine) else { return }
        var i = NESFrameInfo()
        nes_machine_frame_info(machine, &i)
        let f = FrameFormat(kind: .nes, width: Int(NES_SCREEN_W), height: Int(NES_SCREEN_H), bytesPerPixel: 2,
                            pixelAspect: Float(i.pixel_aspect), frameSeconds: nes_region_frame_seconds(i.region),
                            nesRegion: Int(i.region.rawValue), samplesPerDot: Int(i.samples_per_dot),
                            phasePerLine: Int(i.phase_per_line))
        mailbox.publish(UnsafeRawPointer(fb), format: f,
                        phase: FrameSignalPhase(phase: Int(i.phase), firstLineOdd: i.first_line_odd != 0),
                        timestamp: timestamp)
    }

    func readAudio(into buf: UnsafeMutableBufferPointer<Float>) -> Int {
        Int(nes_machine_audio_read(machine, buf.baseAddress, buf.count))
    }

    func handle(_ c: EmuCommand, _ ctx: CoreContext) {
        switch c {
        case .reset: nes_machine_reset(machine)
        case .nesPower:
            flush()
            nes_machine_power(machine)
            ctx.discontinuity(self)
        case .nesPads(let p1, let p2):
            nes_machine_set_pad(machine, 0, p1)
            nes_machine_set_pad(machine, 1, p2)
        case .nesSetRegion(let r):
            flush()
            choice = r
            nes_machine_set_region(machine, r.cValue)
            ctx.discontinuity(self)
        case .nesLoad(let rom, let done):
            let r = load(rom)
            if r.error == nil { ctx.discontinuity(self) }
            done(r)
        case .nesSaveState(let title, let done): done(saveState(title: title, date: Date()))
        case .nesLoadState(let data, let rom, let done):
            let r = loadState(data, rom: rom)
            if r.error == nil { ctx.discontinuity(self) }
            done(r)
        case .nesFetchBattery(let done): done(batteryData())
        case .nesFlushBattery(let done):
            flush()
            done(firstChange != nil ? saveError : nil)
        default: break
        }
    }

    // MARK: cartridge

    private static func errorText(_ err: [CChar], or fallback: String) -> String {
        let s = NESStrings.cstr(err)
        return s.isEmpty ? fallback : s
    }

    private static func load(_ m: OpaquePointer, _ rom: NESCartridge) -> String? {
        var err = [CChar](repeating: 0, count: 256)
        let ok = rom.data.withUnsafeBytes {
            nes_machine_load_rom(m, $0.bindMemory(to: UInt8.self).baseAddress, rom.data.count, rom.name,
                                 rom.region.cValue, &err, err.count)
        }
        return ok != 0 ? nil : errorText(err, or: "Could not load \(rom.name)")
    }

    private static func cartInfo(_ m: OpaquePointer) -> NESCartInfo? {
        var ci = NESCartInfo()
        return nes_machine_cart_info(m, &ci) != 0 ? ci : nil
    }

    /// Takes over the cartridge just loaded into `machine` and puts its battery save in.
    private func adopt(_ rom: NESCartridge) -> String? {
        choice = rom.region
        cart = Self.cartInfo(machine)
        var name = rom.name
        if let cart {
            name = withUnsafeBytes(of: cart.name) { String(decoding: $0.prefix { $0 != 0 }, as: UTF8.self) }
        }
        gameName = NESCartridge.gameName(name)
        saveURL = nil; saved = Data(); firstChange = nil; saveError = nil

        let size = nes_machine_battery_size(machine)
        guard size > 0, let cart else { return nil }
        let url = store.url(game: gameName, crc32: cart.crc32)
        var warning: String?
        switch store.load(url, expectedSize: size) {
        case .none: saveURL = url
        case .data(let d):
            _ = d.withUnsafeBytes { nes_machine_battery_write(machine, $0.bindMemory(to: UInt8.self).baseAddress, d.count) }
            saveURL = url
        case .wrongSize(let actual, let moved):
            saveURL = url
            warning = "The saved game was \(actual) bytes, but this cartridge has \(size) bytes of save memory. "
                + "It was renamed to \(moved.lastPathComponent) and the game starts with empty save memory."
        case .unusable(let why):
            warning = "The saved game \(url.lastPathComponent) cannot be used (\(why)). "
                + "It is left untouched, and this session's progress will not be written to it."
        }
        saved = batteryData() ?? Data()
        _ = nes_machine_battery_dirty(machine, 1)
        return warning
    }

    private func load(_ rom: NESCartridge) -> NESLoadResult {
        flush()                                     // the game being left
        if let error = Self.load(machine, rom) { return NESLoadResult(error: error) }
        return NESLoadResult(warning: adopt(rom))
    }

    // MARK: battery

    func batteryData() -> Data? {
        let size = nes_machine_battery_size(machine)
        guard size > 0 else { return nil }
        var d = Data(count: size)
        let n = d.withUnsafeMutableBytes { nes_machine_battery_read(machine, $0.bindMemory(to: UInt8.self).baseAddress, size) }
        return d.prefix(n)
    }

    private func noteChange(_ now: Double) {
        guard saveURL != nil else { return }
        if firstChange == nil { firstChange = now }
        lastChange = now
    }

    /// Writes a change that is due (called regularly, also while paused or inactive).
    func tick(now: Double) {
        guard let first = firstChange else { return }
        if now - lastChange >= Self.quietDelay || now - first >= Self.maxDelay { flush() }
    }

    /// Writes battery RAM now if it differs from the file. After a failure it is tried again later.
    func flush() {
        if nes_machine_battery_dirty(machine, 1) != 0 { noteChange(clock()) }
        guard firstChange != nil, let url = saveURL, let data = batteryData() else { firstChange = nil; return }
        if data == saved { firstChange = nil; return }
        do {
            try store.write(data, to: url)
            saved = data; firstChange = nil; saveError = nil
        } catch {
            logErr("could not write \(url.path): \(error)")
            saveError = "Could not write \(url.lastPathComponent): \(error.localizedDescription)"
            saveErrorCount += 1
            firstChange = clock(); lastChange = clock()
        }
    }

    // MARK: states

    func saveState(title: String, date: Date) -> Data? {
        guard cart != nil else { return nil }
        let thumb = nes_machine_framebuffer(machine).flatMap { NESPalette.png(framebuffer: $0, region: region) }
        var result: Data?
        title.withCString { t in
            var meta = NESStateMeta()
            meta.title = t
            meta.created = UInt64(max(0, date.timeIntervalSince1970))
            func run(_ ptr: UnsafePointer<UInt8>?, _ count: Int) {
                meta.thumb = ptr; meta.thumb_len = count; meta.thumb_format = ptr == nil ? 0 : UInt32(NES_THUMB_PNG)
                let n = nes_machine_save_state(machine, &meta, nil, 0)
                guard n > 0 else { return }
                var buf = Data(count: n)
                let got = buf.withUnsafeMutableBytes { nes_machine_save_state(machine, &meta, $0.bindMemory(to: UInt8.self).baseAddress, n) }
                if got == n { result = buf }
            }
            if let thumb { thumb.withUnsafeBytes { run($0.bindMemory(to: UInt8.self).baseAddress, thumb.count) } } else { run(nil, 0) }
        }
        return result
    }

    private static func restore(_ m: OpaquePointer, _ data: Data) -> String? {
        var err = [CChar](repeating: 0, count: 256)
        let ok = data.withUnsafeBytes {
            nes_machine_load_state(m, $0.bindMemory(to: UInt8.self).baseAddress, data.count, &err, err.count)
        }
        return ok != 0 ? nil : errorText(err, or: "The state could not be loaded.")
    }

    /// Restores a state. With `rom` (another game than the running one) a second machine is
    /// prepared first, so a failure leaves the running game as it was.
    private func loadState(_ data: Data, rom: NESCartridge?) -> NESLoadResult {
        flush()
        var warning: String?
        if let rom {
            guard let next = nes_machine_create() else { return NESLoadResult(error: "Out of memory") }
            nes_machine_set_audio_rate(next, Int32(sampleRate))
            // Check on the new machine that the state fits before anything of this one changes.
            if let e = Self.load(next, rom) ?? Self.restore(next, data) {
                nes_machine_free(next)
                return NESLoadResult(error: e)
            }
            nes_machine_free(next)
            if let e = Self.load(machine, rom) { return NESLoadResult(error: e) }
            warning = adopt(rom)
        }
        let before = batteryData()
        if let e = Self.restore(machine, data) { return NESLoadResult(error: e, warning: warning) }
        // The state brings its region along; keep the reported choice in step with it.
        if let cart {
            let detected = NESRegionChoice(cart.region), now = NESRegionChoice(region)
            if (choice == .auto ? detected : choice) != now { choice = now == detected ? .auto : now }
        }
        let after = batteryData()
        if let url = saveURL, before != after {
            do { try store.backUp(url) } catch {
                // Without a backup the old save must survive: stop writing to it.
                saveURL = nil
                warning = "Could not back up \(url.lastPathComponent) (\(error.localizedDescription)); it is left untouched."
            }
            noteChange(clock())
        }
        _ = nes_machine_battery_dirty(machine, 1)
        return NESLoadResult(warning: warning)
    }

    // MARK: status

    private func status() -> NESStatus {
        var s = NESStatus()
        s.hasCartridge = cart != nil
        s.region = NESRegionChoice(region)
        s.regionChoice = choice
        var i = NESFrameInfo()
        nes_machine_frame_info(machine, &i)
        s.pixelAspect = Float(i.pixel_aspect)
        if let cart {
            s.gameName = gameName
            s.crc32 = cart.crc32
            s.mapper = Int(cart.mapper)
            s.detectedRegion = NESRegionChoice(cart.region)
            s.hasBattery = nes_machine_battery_size(machine) > 0
        }
        s.batteryDirty = firstChange != nil
        s.saveError = saveError
        s.saveErrorCount = saveErrorCount
        return s
    }

    func fillStatus(_ s: inout EmuStatus, force: Bool) {
        s.frames = nes_machine_frame_count(machine)
        s.nes = status()
    }

    func fillUnsavedStatus(_ s: inout EmuStatus) { s.nes = status() }
}
