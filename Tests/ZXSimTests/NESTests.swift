import XCTest
import Carbon.HIToolbox
import NESMachine
import ZXMachine
@testable import ZXSim

// MARK: - helpers: ROMs and zips built in code, temporary folders

/// A mapper 0 image (32K PRG, 8K CHR): `code` at $8000, run from reset.
private func nesImage(_ code: [UInt8] = [0x4C, 0x00, 0x80], battery: Bool = false, mapper: UInt8 = 0, tag: UInt8 = 0) -> Data {
    var prg = [UInt8](repeating: 0xEA, count: 0x8000)
    prg.replaceSubrange(0..<code.count, with: code)
    prg[0x7F00] = tag                          // makes images differ (CRC)
    prg[0x7FFC] = 0x00; prg[0x7FFD] = 0x80     // reset vector
    let header: [UInt8] = [0x4E, 0x45, 0x53, 0x1A, 2, 1, (battery ? 2 : 0) | (mapper << 4), mapper & 0xF0] + [UInt8](repeating: 0, count: 8)
    return Data(header + prg + [UInt8](repeating: 0, count: 0x2000))
}

/// Reads pad 1 for ever and stores it at $6000 (A in bit 7 ... Right in bit 0).
private let padReader: [UInt8] = [
    0xA9, 0x01, 0x8D, 0x16, 0x40, 0xA9, 0x00, 0x8D, 0x16, 0x40, 0xA2, 0x08,
    0xAD, 0x16, 0x40, 0x4A, 0x26, 0x00, 0xCA, 0xD0, 0xF7,
    0xA5, 0x00, 0x8D, 0x00, 0x60, 0x4C, 0x00, 0x80,
]
/// Stores 0x42 at $6000 once, then loops.
private let writesSave: [UInt8] = [0xA9, 0x42, 0x8D, 0x00, 0x60, 0x4C, 0x05, 0x80]

/// A ZIP with stored entries (the reader does not check CRCs).
private func zipFile(_ entries: [(String, Data)]) -> Data {
    var out = Data(), dir = Data()
    func le16(_ v: Int) -> [UInt8] { [UInt8(v & 255), UInt8(v >> 8 & 255)] }
    func le32(_ v: Int) -> [UInt8] { le16(v & 0xFFFF) + le16(v >> 16) }
    for (name, data) in entries {
        let n = Array(name.utf8), at = out.count
        out.append(contentsOf: [0x50, 0x4B, 3, 4] + le16(20) + le16(0) + le16(0) + le32(0) + le32(0))
        out.append(contentsOf: le32(data.count) + le32(data.count) + le16(n.count) + le16(0) + n)
        out.append(data)
        dir.append(contentsOf: [0x50, 0x4B, 1, 2] + le16(20) + le16(20) + le16(0) + le16(0) + le32(0) + le32(0))
        dir.append(contentsOf: le32(data.count) + le32(data.count) + le16(n.count) + le16(0) + le16(0))
        dir.append(contentsOf: le16(0) + le16(0) + le32(0) + le32(at) + n)
    }
    let off = out.count
    out.append(dir)
    out.append(contentsOf: [0x50, 0x4B, 5, 6] + le16(0) + le16(0) + le16(entries.count) + le16(entries.count))
    out.append(contentsOf: le32(dir.count) + le32(off) + le16(0))
    return out
}

private func tempDir(_ test: XCTestCase) throws -> URL {
    let d = FileManager.default.temporaryDirectory.appendingPathComponent("zxsim-nes-\(UUID().uuidString)", isDirectory: true)
    try FileManager.default.createDirectory(at: d, withIntermediateDirectories: true)
    test.addTeardownBlock { try? FileManager.default.removeItem(at: d) }
    return d
}

private final class Clock: @unchecked Sendable { var now = 100.0 }

private final class Answer<T: Sendable>: @unchecked Sendable { var value: T? }

/// A NESCore driven directly on the test thread.
private struct Bench {
    let core: NESCore
    let ctx = CoreContext(ring: AudioRing(), mailbox: FrameMailbox())
    let store: BatteryStore
    let clock = Clock()

    init(_ dir: URL) throws {
        store = BatteryStore(directory: dir.appendingPathComponent("saves"))
        let c = clock
        core = try XCTUnwrap(NESCore(sampleRate: 48000, store: store, clock: { c.now }))
    }

    func load(_ data: Data, _ name: String = "Game.nes", _ region: NESRegionChoice = .auto) -> NESLoadResult {
        let a = Answer<NESLoadResult>()
        core.handle(.nesLoad(NESCartridge(data: data, name: name, region: region)) { a.value = $0 }, ctx)
        return a.value!
    }

    func frames(_ n: Int) { for _ in 0..<n { core.runFrame() } }
    var status: NESStatus { var s = EmuStatus(); core.fillStatus(&s, force: true); return s.nes }
    func peek(_ a: UInt16) -> UInt8 { nes_machine_peek(core.machine, a) }
    func save(_ name: String, _ data: Data) -> URL {
        store.url(game: name, crc32: NESCartridge.info(data: data, name: name + ".nes").info!.crc32)
    }
}

// MARK: - tests

final class NESCoreTests: XCTestCase {
    func testLoadPublishesTheRegionsFormat() throws {
        let b = try Bench(try tempDir(self)); defer { b.core.close() }
        XCTAssertNil(b.load(nesImage(), "Game (Europe).nes").error)
        var s = b.status
        XCTAssertEqual(s.gameName, "Game (Europe)")
        XCTAssertEqual(s.region, .pal); XCTAssertEqual(s.detectedRegion, .pal); XCTAssertEqual(s.regionChoice, .auto)
        XCTAssertEqual(s.pixelAspect, 1.3862, accuracy: 0.001)
        XCTAssertFalse(s.hasBattery)
        let box = FrameMailbox()
        b.frames(2)
        b.core.publish(to: box, timestamp: 1)
        var f = try XCTUnwrap(box.latest()).format
        XCTAssertEqual(f.kind, .nes); XCTAssertEqual(f.width, 256); XCTAssertEqual(f.height, 240); XCTAssertEqual(f.bytesPerPixel, 2)
        XCTAssertEqual(f.samplesPerDot, 10)
        XCTAssertEqual(f.frameSeconds, b.core.frameSeconds)
        XCTAssertEqual(f.frameSeconds, 1 / 50.007, accuracy: 1e-4)

        b.core.handle(.nesSetRegion(.ntsc), b.ctx)
        s = b.status
        XCTAssertEqual(s.region, .ntsc); XCTAssertEqual(s.regionChoice, .ntsc); XCTAssertEqual(s.detectedRegion, .pal)
        b.core.publish(to: box, timestamp: 2)
        f = try XCTUnwrap(box.latest()).format
        XCTAssertEqual(f.pixelAspect, 8 / 7, accuracy: 0.001); XCTAssertEqual(f.samplesPerDot, 8)
        b.core.handle(.nesSetRegion(.dendy), b.ctx)
        XCTAssertEqual(b.status.region, .dendy)
        b.core.handle(.nesSetRegion(.auto), b.ctx)
        XCTAssertEqual(b.status.region, .pal)
        XCTAssertNil(b.load(nesImage(), "Game (Europe).nes", .ntsc).error)
        XCTAssertEqual(b.status.region, .ntsc, "a remembered region is applied at load")
    }

    func testFailedLoadKeepsTheRunningGame() throws {
        let b = try Bench(try tempDir(self)); defer { b.core.close() }
        XCTAssertNil(b.load(nesImage(), "Good.nes").error)
        let e = b.load(nesImage(mapper: 0xF0), "Bad.nes").error
        XCTAssertTrue(e?.contains("mapper") == true, e ?? "no error")
        XCTAssertNotNil(b.load(Data("junk".utf8), "Junk.nes").error)
        XCTAssertEqual(b.status.gameName, "Good")
    }

    func testPadsReachTheMachine() throws {
        let b = try Bench(try tempDir(self)); defer { b.core.close() }
        XCTAssertNil(b.load(nesImage(padReader)).error)
        b.core.handle(.nesPads(NESInput.a | NESInput.right, 0), b.ctx)
        b.frames(2)
        XCTAssertEqual(b.peek(0x6000), 0x81)
        b.core.handle(.nesPads(0, 0), b.ctx)
        b.frames(2)
        XCTAssertEqual(b.peek(0x6000), 0)
    }

    func testBatteryIsWrittenAfterAQuietMomentAndLoadedAgain() throws {
        let b = try Bench(try tempDir(self))
        let rom = nesImage(writesSave, battery: true)
        XCTAssertNil(b.load(rom).warning)
        let file = b.save("Game", rom)
        XCTAssertTrue(file.lastPathComponent.hasPrefix("Game-") && file.lastPathComponent.hasSuffix(".sav"))
        XCTAssertTrue(b.status.hasBattery)
        b.frames(2)
        XCTAssertTrue(b.status.batteryDirty)
        b.core.tick(now: b.clock.now + 1)
        XCTAssertFalse(FileManager.default.fileExists(atPath: file.path), "not yet")
        b.core.tick(now: b.clock.now + 2.5)
        XCTAssertEqual(try Data(contentsOf: file).first, 0x42)
        XCTAssertEqual(try Data(contentsOf: file).count, 8192)
        XCTAssertFalse(b.status.batteryDirty)
        b.core.close()

        let c = try Bench(file.deletingLastPathComponent().deletingLastPathComponent()); defer { c.core.close() }
        XCTAssertNil(c.load(nesImage(writesSave, battery: true)).warning)
        XCTAssertEqual(c.core.batteryData()?.first, 0x42, "loaded with the cartridge")
    }

    func testBatteryIsWrittenOnGameSwitchPowerCycleAndClose() throws {
        let dir = try tempDir(self)
        let rom = nesImage(writesSave, battery: true)
        for how in 0..<3 {
            let b = try Bench(dir.appendingPathComponent("\(how)"))
            XCTAssertNil(b.load(rom).error)
            b.frames(2)
            let file = b.save("Game", rom)
            switch how {
            case 0: XCTAssertNil(b.load(nesImage(tag: 1), "Other.nes").error)
            case 1: b.core.handle(.nesPower, b.ctx)
            default: break
            }
            if how < 2 { XCTAssertEqual(try Data(contentsOf: file).first, 0x42, "\(how)") }
            b.core.close()
            XCTAssertEqual(try Data(contentsOf: file).first, 0x42, "\(how)")
        }
    }

    func testWrongSizeSaveIsRenamedNotOverwritten() throws {
        let b = try Bench(try tempDir(self)); defer { b.core.close() }
        let rom = nesImage(writesSave, battery: true)
        let file = b.save("Game", rom)
        let old = Data(repeating: 7, count: 100)
        try b.store.write(old, to: file)
        let r = b.load(rom)
        XCTAssertNil(r.error)
        XCTAssertNotNil(r.warning)
        let moved = URL(fileURLWithPath: file.path + ".wrong-size.bak")
        XCTAssertEqual(try Data(contentsOf: moved), old)
        XCTAssertEqual(b.core.batteryData()?.first, 0)
        // A second bad file does not replace the first copy.
        try b.store.write(Data(repeating: 8, count: 5), to: file)
        XCTAssertNotNil(b.load(rom).warning)
        XCTAssertEqual(try Data(contentsOf: moved), old)
        b.frames(2)
        b.core.flush()
        XCTAssertEqual(try Data(contentsOf: file).count, 8192)
    }

    func testAFailedWriteIsReportedAndRetried() throws {
        let dir = try tempDir(self)
        let b = try Bench(dir); defer { b.core.close() }
        let rom = nesImage(writesSave, battery: true)
        try Data().write(to: b.store.directory)          // a file where the folder should be
        XCTAssertNil(b.load(rom).error)
        b.frames(2)
        b.core.flush()
        XCTAssertNotNil(b.status.saveError)
        XCTAssertTrue(b.status.batteryDirty)
        try FileManager.default.removeItem(at: b.store.directory)
        b.core.tick(now: b.clock.now + 3)
        XCTAssertNil(b.status.saveError)
        XCTAssertEqual(try Data(contentsOf: b.save("Game", rom)).first, 0x42)
    }

    func testStateRoundTripKeepsABackupOfTheSave() throws {
        let b = try Bench(try tempDir(self)); defer { b.core.close() }
        let rom = nesImage(writesSave, battery: true)
        XCTAssertNil(b.load(rom).error)
        let before = try XCTUnwrap(NESCartridge.info(data: rom, name: "Game.nes").info).crc32
        let fresh = try XCTUnwrap(b.core.saveState(title: "Game", date: Date()))
        let summary = try XCTUnwrap(StateCodec.nesSummary(of: fresh).summary)
        XCTAssertEqual(summary.romCRC, before)
        XCTAssertEqual(summary.title, "Game")
        XCTAssertNotNil(summary.thumbnail)
        b.frames(2)
        b.core.flush()
        let file = b.save("Game", rom)
        let answer = Answer<NESLoadResult>()
        b.core.handle(.nesLoadState(fresh, rom: nil) { answer.value = $0 }, b.ctx)
        XCTAssertNil(answer.value?.error)
        XCTAssertEqual(try Data(contentsOf: URL(fileURLWithPath: file.path + ".bak")).first, 0x42)
        // Another game running: the state's ROM is loaded first.
        XCTAssertNil(b.load(nesImage(tag: 9), "Other.nes").error)
        b.core.handle(.nesLoadState(fresh, rom: NESCartridge(data: rom, name: "Game.nes")) { answer.value = $0 }, b.ctx)
        XCTAssertNil(answer.value?.error)
        XCTAssertEqual(b.status.gameName, "Game")
    }

    func testAStateBringsItsRegionAlong() throws {
        let b = try Bench(try tempDir(self)); defer { b.core.close() }
        XCTAssertNil(b.load(nesImage()).error)
        b.core.handle(.nesSetRegion(.pal), b.ctx)
        b.frames(2)
        let state = try XCTUnwrap(b.core.saveState(title: "Game", date: Date()))
        b.core.handle(.nesSetRegion(.auto), b.ctx)
        let answer = Answer<NESLoadResult>()
        b.core.handle(.nesLoadState(state, rom: nil) { answer.value = $0 }, b.ctx)
        XCTAssertNil(answer.value?.error)
        XCTAssertEqual(b.status.region, .pal)
        XCTAssertEqual(b.status.regionChoice, .pal)
    }

    func testAStateThatCannotLoadKeepsTheRunningGame() throws {
        let b = try Bench(try tempDir(self)); defer { b.core.close() }
        XCTAssertNil(b.load(nesImage(), "Running.nes").error)
        let answer = Answer<NESLoadResult>()
        b.core.handle(.nesLoadState(Data("junk".utf8), rom: NESCartridge(data: nesImage(tag: 3), name: "Other.nes")) { answer.value = $0 }, b.ctx)
        XCTAssertNotNil(answer.value?.error)
        XCTAssertEqual(b.status.gameName, "Running")
    }
}

final class NESEmulatorTests: XCTestCase {
    private func waitFor(_ seconds: Double, _ cond: () -> Bool) {
        let end = Date().addingTimeInterval(seconds)
        while Date() < end, !cond() { Thread.sleep(forTimeInterval: 0.01) }
    }

    func testSwitchingKeepsSpectrumRecordingAndSavesTheNESGame() throws {
        let dir = try tempDir(self)
        let store = BatteryStore(directory: dir)
        let rom = try Data(contentsOf: URL(fileURLWithPath: #filePath).deletingLastPathComponent()
            .deletingLastPathComponent().deletingLastPathComponent().appendingPathComponent("roms/48.rom"))
        let e = Emulator(rom: nil, ring: AudioRing(), mailbox: FrameMailbox(), sampleRate: 48000, audioAvailable: false,
                         cores: [{ NESCore(sampleRate: $0, store: store) }])
        e.start(); defer { e.stop() }
        waitFor(2) { e.status().machine == .nes }
        XCTAssertEqual(e.status().machine, .nes)

        // The Spectrum is added later and keeps its unsaved recording while the NES is active.
        e.send(.installSpectrum(rom: rom))
        e.send(.activate(.spectrum))
        waitFor(2) { e.status().machine == .spectrum }
        e.send(.setRecording(true))
        waitFor(2) { e.status().recording != 0 }
        XCTAssertNotEqual(e.status().recording, 0)

        let done = DispatchSemaphore(value: 0)
        let cart = nesImage(writesSave, battery: true)
        e.send(.nesLoad(NESCartridge(data: cart, name: "Game.nes")) { r in XCTAssertNil(r.error); done.signal() })
        XCTAssertEqual(done.wait(timeout: .now() + 3), .success)
        e.send(.activate(.nes))
        waitFor(3) { e.status().nes.batteryDirty }
        e.send(.activate(.spectrum))
        waitFor(2) { e.status().machine == .spectrum }
        // The delayed write happens although the NES is no longer running.
        let file = store.url(game: "Game", crc32: NESCartridge.info(data: cart, name: "Game.nes").info!.crc32)
        waitFor(5) { FileManager.default.fileExists(atPath: file.path) }
        XCTAssertEqual(try Data(contentsOf: file).first, 0x42)
        XCTAssertNotEqual(e.status().recording, 0, "the Spectrum's state is untouched")
        XCTAssertEqual(e.status().nes.gameName, "Game", "reported while inactive")
    }
}

@MainActor
final class NESRoutingTests: XCTestCase {
    func testFilesGoToTheirMachine() throws {
        let dir = try tempDir(self)
        func file(_ name: String, _ data: Data = Data([1])) throws -> URL {
            let u = dir.appendingPathComponent(name); try data.write(to: u); return u
        }
        let rom = nesImage()
        guard case .nesROM(let c) = FileRouter.route(try file("A.NES", rom)) else { return XCTFail() }
        XCTAssertEqual(c.data, rom); XCTAssertEqual(c.name, "A.NES")
        guard case .nesROM(let z) = FileRouter.route(try file("set.zip", zipFile([("x/readme.txt", Data()), ("x/Inner (E).nes", rom)]))) else { return XCTFail() }
        XCTAssertEqual(z.data, rom); XCTAssertEqual(z.name, "Inner (E).nes")
        XCTAssertEqual(FileRouter.route(try file("tape.zip", zipFile([("g.tap", Data([1]))]))), .spectrum)
        XCTAssertEqual(FileRouter.route(try file("bad.zip")), .spectrum)          // the Spectrum path reports it
        for n in ["a.tap", "a.tzx", "a.z80", "a.sna", "a.trd", "a.scl", "a.wav"] { XCTAssertEqual(FileRouter.route(try file(n)), .spectrum, n) }
        XCTAssertEqual(FileRouter.route(try file("s.zxstate")), .spectrumState)
        XCTAssertEqual(FileRouter.route(try file("s.nesstate")), .nesState)
        XCTAssertEqual(FileRouter.route(try file("s.txt")), .unsupported)
        XCTAssertEqual(FileRouter.route(dir.appendingPathComponent("missing.nes")), .unreadable)
        XCTAssertTrue(FileRouter.isNES(dir.appendingPathComponent("set.zip")))
        XCTAssertFalse(FileRouter.isNES(dir.appendingPathComponent("tape.zip")))
        XCTAssertEqual(StateManager.programName(fromFile: "Game.nes.zip"), "Game")
    }

    func testRomIndexAndRegionPerGame() throws {
        let dir = try tempDir(self)
        let lib = NESLibrary(file: dir.appendingPathComponent("saves/rom-index.json"))
        let rom = nesImage(), other = nesImage(tag: 5)
        let crc = try XCTUnwrap(NESCartridge.info(data: rom, name: "g.nes").info).crc32
        XCTAssertNil(lib.url(for: crc))
        XCTAssertEqual(lib.region(crc), .auto)
        let zip = dir.appendingPathComponent("g.zip")
        try zipFile([("g.nes", rom)]).write(to: zip)
        lib.record(url: zip, crc: crc)
        lib.setRegion(.dendy, crc: crc)
        let found = try XCTUnwrap(lib.cartridge(for: crc))
        XCTAssertEqual(found.url.standardizedFileURL.resolvingSymlinksInPath(), zip.standardizedFileURL.resolvingSymlinksInPath())
        XCTAssertEqual(found.cartridge.data, rom)
        XCTAssertEqual(found.cartridge.region, .dendy)
        try other.write(to: zip)                               // no longer that game (and not a zip)
        XCTAssertNil(lib.cartridge(for: crc))
        try FileManager.default.removeItem(at: zip)
        XCTAssertNil(lib.cartridge(for: crc))
        XCTAssertEqual(lib.region(crc), .dendy)
        lib.setRegion(.auto, crc: crc)
        XCTAssertNil(lib.entry(crc)?.region)
    }

    func testStateStoreKeepsTheMachinesApart() throws {
        let store = StateStore(directory: try tempDir(self))
        XCTAssertEqual(store.quickURL(program: "A", machine: .nes).lastPathComponent, "A.quick.nesstate")
        XCTAssertEqual(store.quickURL(program: nil, machine: .nes).lastPathComponent, "NES.quick.nesstate")
        XCTAssertEqual(store.autosaveURL(.nes).lastPathComponent, "Auto-save on quit.nesstate")
        XCTAssertEqual(store.kind(of: store.autosaveURL(.nes)), .auto)
        XCTAssertEqual(store.kind(of: store.quickURL(program: "A", machine: .nes)), .quick)
        XCTAssertTrue(store.suggestedName(program: "A", machine: .nes).hasSuffix(".nesstate"))
        try store.write(Data("junk".utf8), to: store.quickURL(program: "A", machine: .nes))
        XCTAssertTrue(store.hasQuickState(.nes))
        XCTAssertFalse(store.hasQuickState(.spectrum))
        XCTAssertFalse(store.hasQuickState)
        XCTAssertNil(store.quickLoadTarget(program: "A", machine: .nes), "unreadable")
        XCTAssertNil(store.newestAutosave())
    }

    func testStateStoreListsBothKindsAndOffersTheNewestAutosave() throws {
        let dir = try tempDir(self)
        let b = try Bench(dir); defer { b.core.close() }
        XCTAssertNil(b.load(nesImage(), "N.nes").error)
        let nes = try XCTUnwrap(b.core.saveState(title: "N", date: Date(timeIntervalSince1970: 1_700_000_000)))
        let store = StateStore(directory: dir.appendingPathComponent("states"))
        let zx = [UInt8](repeating: 0, count: 16384).withUnsafeBufferPointer { zx_machine_create($0.baseAddress)! }
        defer { zx_machine_free(zx) }
        let spectrum = try XCTUnwrap(StateCodec.save(machine: zx, title: "S", date: Date(timeIntervalSince1970: 1_600_000_000)))
        try store.write(spectrum, to: store.quickURL(program: "S"))
        try store.write(nes, to: store.quickURL(program: "N", machine: .nes))
        try store.write(spectrum, to: store.autosaveURL(.spectrum))
        Thread.sleep(forTimeInterval: 0.05)
        try store.write(nes, to: store.autosaveURL(.nes))
        XCTAssertEqual(Set(store.entries().map { $0.summary.machine }), [.spectrum, .nes])
        XCTAssertEqual(store.quickLoadTarget(program: "Other")?.summary.title, "S")
        XCTAssertEqual(store.quickLoadTarget(program: "Other", machine: .nes)?.summary.title, "N")
        XCTAssertEqual(store.newestAutosave()?.summary.machine, .nes)
    }

    func testPrefsKeepSwapControllers() throws {
        XCTAssertFalse(try JSONDecoder().decode(AppPrefs.self, from: Data("{}".utf8)).swapControllers)
        var p = AppPrefs(); p.swapControllers = true
        XCTAssertTrue(try JSONDecoder().decode(AppPrefs.self, from: JSONEncoder().encode(p)).swapControllers)
    }

    func testPalettePerRegion() {
        let ntsc = NESPalette.colours(region: 1), pal = NESPalette.colours(region: 2)
        XCTAssertEqual(ntsc.count, 512)
        XCTAssertNotEqual(ntsc, pal)                                       // emphasis bits are swapped
        XCTAssertGreaterThan(ntsc[0x20].x, 0.9)
        XCTAssertLessThan(ntsc[0x0F].x, 0.05)
    }
}

@MainActor
final class NESInputTests: XCTestCase {
    func testKeys() {
        let expected: [(Int, UInt8)] = [
            (kVK_UpArrow, NESInput.up), (kVK_DownArrow, NESInput.down), (kVK_LeftArrow, NESInput.left),
            (kVK_RightArrow, NESInput.right), (kVK_ANSI_X, NESInput.a), (kVK_ANSI_Z, NESInput.b),
            (kVK_Return, NESInput.start), (kVK_RightShift, NESInput.select),
        ]
        let map = NESKeyMap.standard
        for (k, b) in expected { XCTAssertEqual(map.button(keyCode: k), b) }
        for k in [kVK_Shift, kVK_Tab, kVK_ANSI_A, kVK_Space] { XCTAssertEqual(map.button(keyCode: k), 0) }
    }

    func testRedefinedKeysAreStoredAndNeverShared() throws {
        var map = NESKeyMap.standard
        XCTAssertNil(map.assign(kVK_ANSI_W, to: .up))
        XCTAssertEqual(map.button(keyCode: kVK_ANSI_W), NESInput.up)
        XCTAssertEqual(map.button(keyCode: kVK_UpArrow), 0)
        XCTAssertEqual(map.assign(kVK_ANSI_Z, to: .a), .b, "B had Z")
        XCTAssertEqual(map.button(keyCode: kVK_ANSI_Z), NESInput.a)
        XCTAssertEqual(map.button(keyCode: kVK_ANSI_X), NESInput.b, "and takes the old key of A")
        XCTAssertNil(map.assign(kVK_ANSI_Z, to: .a), "the same key again changes nothing")
        for k in [kVK_Tab, kVK_Escape, kVK_Command, kVK_CapsLock, 500] { map.assign(k, to: .a) }
        XCTAssertEqual(map.key(.a), kVK_ANSI_Z)

        var prefs = AppPrefs()
        prefs.nesKeys = map; prefs.muted = true
        XCTAssertEqual(try JSONDecoder().decode(AppPrefs.self, from: JSONEncoder().encode(prefs)), prefs)
        for bad in ["[1,2]", "[1,1,2,3,4,5,6,7]", "[48,1,2,3,4,5,6,7]", "\"x\"", "null"] {
            let p = try JSONDecoder().decode(AppPrefs.self, from: Data("{\"muted\":true,\"nesKeys\":\(bad)}".utf8))
            XCTAssertEqual(p.nesKeys, .standard, bad)
            XCTAssertTrue(p.muted, "the other preferences survive")
        }
        XCTAssertEqual(try JSONDecoder().decode(AppPrefs.self, from: Data("{}".utf8)).nesKeys, .standard)
    }

    private func event(_ type: NSEvent.EventType, _ code: Int, flags: UInt = 0) throws -> NSEvent {
        try XCTUnwrap(NSEvent.keyEvent(with: type, location: .zero, modifierFlags: .init(rawValue: flags), timestamp: 0, windowNumber: 0,
                                       context: nil, characters: "", charactersIgnoringModifiers: "", isARepeat: false, keyCode: UInt16(code)))
    }

    func testInputManagerUsesTheRedefinedKeys() throws {
        let input = InputManager()
        var pads: [UInt8] = []
        input.send = { if case .nesPads(let a, _) = $0 { pads.append(a) } }
        input.machine = .nes
        input.keyDown(try event(.keyDown, kVK_ANSI_X))
        var map = NESKeyMap.standard
        map.assign(kVK_Option, to: .a); map.assign(kVK_Space, to: .select)
        input.nesKeyMap = map
        XCTAssertEqual(pads, [NESInput.a, 0], "a held key is let go when the keys change")
        input.keyDown(try event(.keyDown, kVK_ANSI_X))
        XCTAssertEqual(pads.count, 2, "X does nothing any more")
        input.flagsChanged(try event(.flagsChanged, kVK_Option, flags: 0x80020))
        input.keyDown(try event(.keyDown, kVK_Space))
        input.flagsChanged(try event(.flagsChanged, kVK_RightShift, flags: 0xA0024))
        input.flagsChanged(try event(.flagsChanged, kVK_Option, flags: 0x20004))
        input.keyUp(try event(.keyUp, kVK_Space))
        XCTAssertEqual(pads.dropFirst(2), [NESInput.a, NESInput.a | NESInput.select, NESInput.select, 0])
    }

    func testKeysWindow() throws {
        var stored = NESKeyMap.standard
        let w = NESKeysWindow(map: stored) { stored = $0 }
        w.window.sendEvent(try event(.keyDown, kVK_ANSI_W))
        XCTAssertEqual(stored, .standard, "keys count only after a click")
        w.wait(for: .start)
        w.window.sendEvent(try event(.keyDown, kVK_Tab))
        XCTAssertEqual(w.waiting, .start, "Tab is refused and the window still waits")
        w.window.sendEvent(try event(.flagsChanged, kVK_Control, flags: 0x40001))
        XCTAssertEqual(stored.key(.start), kVK_Control)
        XCTAssertNil(w.waiting)
        w.wait(for: .a)
        w.window.sendEvent(try event(.keyDown, kVK_Escape))
        XCTAssertNil(w.waiting)
        XCTAssertEqual(stored.key(.a), kVK_ANSI_X, "Esc leaves the key alone")

        w.setAll()
        let keys = [kVK_ANSI_W, kVK_ANSI_S, kVK_ANSI_A, kVK_ANSI_D, kVK_ANSI_K, kVK_ANSI_J, kVK_Space, kVK_Return]
        for k in keys { w.window.sendEvent(try event(.keyDown, k)) }
        XCTAssertEqual(NESKeysWindow.order.map(stored.key), keys)
        XCTAssertNil(w.waiting)
        w.useDefaults()
        XCTAssertEqual(stored, .standard)
    }

    func testKeyNames() {
        XCTAssertEqual(KeyName.of(kVK_RightShift), "Right Shift")
        XCTAssertEqual(KeyName.of(kVK_UpArrow), "↑")
        XCTAssertEqual(KeyName.of(kVK_ANSI_5), KeyName.of(kVK_ANSI_Keypad5).replacingOccurrences(of: "Keypad ", with: ""))
        let names = (0..<128).filter(NESKeyMap.isUsable).map(KeyName.of)
        XCTAssertFalse(names.contains(""))
    }

    func testPadButtons() {
        XCTAssertEqual(NESInput.buttons([.south]), NESInput.a)
        XCTAssertEqual(NESInput.buttons([.north]), NESInput.a)
        XCTAssertEqual(NESInput.buttons([.west]), NESInput.b)
        XCTAssertEqual(NESInput.buttons([.east]), NESInput.b)
        XCTAssertEqual(NESInput.buttons([.menu]), NESInput.start)
        XCTAssertEqual(NESInput.buttons([.options]), NESInput.select)
        XCTAssertEqual(NESInput.buttons([.up, .left]), NESInput.up | NESInput.left)
        XCTAssertEqual(NESInput.buttons([.leftShoulder, .rightTrigger]), 0)
    }

    func testPortsAndOpposites() {
        XCTAssertEqual(NESInput.filterOpposites(NESInput.up | NESInput.down | NESInput.a), NESInput.a)
        XCTAssertEqual(NESInput.filterOpposites(NESInput.left | NESInput.right | NESInput.up), NESInput.up)
        func ports(_ k: UInt8, _ p: [PadButtons], _ swapped: Bool = false) -> [UInt8] {
            let r = NESInput.ports(keyboard: k, pads: p, swapped: swapped); return [r.0, r.1]
        }
        XCTAssertEqual(ports(NESInput.b, [[.south], [.west], [.menu]]), [NESInput.a | NESInput.b, NESInput.b])
        XCTAssertEqual(ports(NESInput.start, [[.south], [.west]], true), [NESInput.start | NESInput.b, NESInput.a])
        XCTAssertEqual(ports(0, [[.south]], true), [0, NESInput.a], "one pad and the keyboard can be two players")
        XCTAssertEqual(ports(NESInput.left, [[.right]]), [0, 0], "opposites are filtered after combining")
        XCTAssertEqual(ports(0, []), [0, 0])
    }

    func testInputManagerSendsPadsForTheNESAndReleasesOnSwitch() throws {
        let input = InputManager()
        final class Log { var sent: [String] = [] }
        let log = Log()
        input.send = { c in
            switch c {
            case .nesPads(let a, let b): log.sent.append("pads \(a) \(b)")
            case .releaseAllKeys: log.sent.append("release")
            case .kempston(let k): log.sent.append("kempston \(k)")
            case .key(let r, let bit, let p): log.sent.append("key \(r) \(bit) \(p)")
            default: log.sent.append("?")
            }
        }
        func key(_ code: Int, down: Bool) throws {
            let e = try XCTUnwrap(NSEvent.keyEvent(with: down ? .keyDown : .keyUp, location: .zero, modifierFlags: [], timestamp: 0,
                                                   windowNumber: 0, context: nil, characters: "", charactersIgnoringModifiers: "",
                                                   isARepeat: false, keyCode: UInt16(code)))
            down ? input.keyDown(e) : input.keyUp(e)
        }
        try key(kVK_ANSI_X, down: true)
        XCTAssertEqual(log.sent.last, "key 0 2 true", "the Spectrum gets matrix keys")
        log.sent = []
        input.machine = .nes
        XCTAssertEqual(log.sent, ["release", "kempston 0"], "held keys are released on the machine being left")
        log.sent = []
        try key(kVK_ANSI_X, down: true)
        XCTAssertEqual(log.sent, ["pads 1 0"])
        input.setNESControllers([[], [.menu]])
        XCTAssertEqual(log.sent.last, "pads 1 8")
        log.sent = []
        input.machine = .spectrum
        XCTAssertEqual(log.sent, ["pads 0 0"])
    }
}
