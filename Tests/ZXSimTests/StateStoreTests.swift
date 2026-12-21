import XCTest
import ZXMachine
@testable import ZXSim

final class StateStoreTests: XCTestCase {
    private func makeMachine() -> OpaquePointer {
        let rom = [UInt8](repeating: 0, count: 16384)
        return rom.withUnsafeBufferPointer { zx_machine_create($0.baseAddress)! }
    }

    private func tempDir() throws -> URL {
        let d = FileManager.default.temporaryDirectory.appendingPathComponent("zxsim-states-\(UUID().uuidString)", isDirectory: true)
        try FileManager.default.createDirectory(at: d, withIntermediateDirectories: true)
        addTeardownBlock { try? FileManager.default.removeItem(at: d) }
        return d
    }

    func testSanitizeAndProgramNames() {
        XCTAssertEqual(StateStore.sanitize("A/B:C*D"), "A_B_C_D")
        XCTAssertEqual(StateStore.sanitize("  ..hidden.. "), "hidden")
        XCTAssertEqual(StateStore.sanitize(""), "Spectrum")
        XCTAssertEqual(StateStore.sanitize(String(repeating: "x", count: 200)).count, 80)
        XCTAssertEqual(StateStore.sanitize("Robin of the Wood (1985)"), "Robin of the Wood (1985)")
        XCTAssertEqual(StateManager.programName(fromFile: "Exolon.tap.zip"), "Exolon")
        XCTAssertEqual(StateManager.programName(fromFile: "Silkworm(MastertronicPlus).tap.zip"), "Silkworm(MastertronicPlus)")
        XCTAssertEqual(StateManager.programName(fromFile: "game.z80"), "game")
        XCTAssertEqual(StateManager.programName(fromFile: "my.game.v2.tzx"), "my.game.v2")
    }

    func testNamingAndKinds() throws {
        let store = StateStore(directory: URL(fileURLWithPath: "/x/States"))
        XCTAssertEqual(store.quickURL(program: "Exolon").lastPathComponent, "Exolon.quick.zxstate")
        XCTAssertEqual(store.quickURL(program: nil).lastPathComponent, "Spectrum.quick.zxstate")
        XCTAssertEqual(store.autosaveURL.lastPathComponent, "Auto-save on quit.zxstate")
        XCTAssertEqual(store.kind(of: store.quickURL(program: "A")), .quick)
        XCTAssertEqual(store.kind(of: store.autosaveURL), .auto)
        XCTAssertEqual(store.kind(of: URL(fileURLWithPath: "/x/Exolon 2026.zxstate")), .saved)
        let name = store.suggestedName(program: "Exolon", date: Date(timeIntervalSince1970: 0))
        XCTAssertTrue(name.hasPrefix("Exolon 19") && name.hasSuffix(".zxstate"), name)
    }

    func testSaveListLoadAndQuickTarget() throws {
        let dir = try tempDir()
        let store = StateStore(directory: dir.appendingPathComponent("nested"))      // created on first write
        XCTAssertFalse(store.hasQuickState)
        XCTAssertTrue(store.entries().isEmpty)

        let m = makeMachine(); defer { zx_machine_free(m) }
        for _ in 0..<3 { zx_machine_run_frame(m) }
        zx_machine_poke(m, 0x8000, 0x42)
        let old = try XCTUnwrap(StateCodec.save(machine: m, title: "Old Game", date: Date(timeIntervalSince1970: 1_600_000_000)))
        zx_machine_run_frame(m)
        let new = try XCTUnwrap(StateCodec.save(machine: m, title: "New Game", date: Date(timeIntervalSince1970: 1_700_000_000)))
        try store.write(old, to: store.quickURL(program: "Old Game"))
        try store.write(new, to: store.quickURL(program: "New Game"))
        try store.write(new, to: store.directory.appendingPathComponent("Manual.zxstate"))
        try store.write(Data("junk".utf8), to: store.directory.appendingPathComponent("Junk.zxstate"))   // unreadable: ignored

        XCTAssertTrue(store.hasQuickState)
        let list = store.entries()
        XCTAssertEqual(list.map { $0.summary.title }, ["New Game", "New Game", "Old Game"], "newest first, junk skipped")
        XCTAssertEqual(Set(list.map { $0.kind }), [.quick, .saved])
        let e = try XCTUnwrap(list.last)
        XCTAssertEqual(e.date, Date(timeIntervalSince1970: 1_600_000_000))
        XCTAssertEqual(e.summary.frames, 3)
        XCTAssertFalse(e.summary.hasTape)
        XCTAssertEqual(e.contents, "")
        // thumbnail: a PNG of the framebuffer
        let thumb = try XCTUnwrap(e.summary.thumbnail)
        XCTAssertEqual(Array(thumb.prefix(4)), [0x89, 0x50, 0x4E, 0x47])
        XCTAssertNotNil(NSImage(data: thumb))

        // quick load: this program's slot, else the newest quick save
        XCTAssertEqual(store.quickLoadTarget(program: "Old Game")?.summary.title, "Old Game")
        XCTAssertEqual(store.quickLoadTarget(program: "Other")?.summary.title, "New Game")
        XCTAssertEqual(store.quickLoadTarget(program: nil)?.summary.title, "New Game")

        // restoring through the codec
        let m2 = makeMachine(); defer { zx_machine_free(m2) }
        let r = StateCodec.load(machine: m2, data: old)
        XCTAssertNil(r.error)
        XCTAssertEqual(zx_machine_frame_count(m2), 3)
        XCTAssertEqual(zx_machine_peek(m2, 0x8000), 0x42)
        let bad = StateCodec.load(machine: m2, data: Data(old.prefix(100)))
        XCTAssertNotNil(bad.error)
        XCTAssertEqual(zx_machine_frame_count(m2), 3, "a failed load changes nothing")
    }

    func testSummaryDescribesTapeAndDisks() throws {
        let m = makeMachine(); defer { zx_machine_free(m) }
        let tap: [UInt8] = [2, 0, 0xFF, 0xFF]            // one TAP block: flag 0xFF, checksum 0xFF
        var err = [CChar](repeating: 0, count: 128)
        XCTAssertEqual(tap.withUnsafeBufferPointer { zx_machine_load_file(m, $0.baseAddress, tap.count, "a.tap", &err, 128) }, 1)
        var trd = [UInt8](repeating: 0, count: 640 * 1024)
        trd[0x8E3] = 0x16
        XCTAssertEqual(zx_beta_insert(zx_machine_beta(m), 1, trd, trd.count, "d.trd", &err, 128), 1)
        zx_machine_run_frame(m)
        let data = try XCTUnwrap(StateCodec.save(machine: m, title: "Combo", date: Date()))
        let s = try XCTUnwrap(StateCodec.summary(of: data))
        XCTAssertTrue(s.hasTape)
        XCTAssertEqual(s.drives, [1])
        let e = StateEntry(url: URL(fileURLWithPath: "/x/a.zxstate"), summary: s, date: Date(), kind: .saved)
        XCTAssertEqual(e.contents, "tape, disk B")
    }
}
