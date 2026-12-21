import XCTest
import ZXMachine
@testable import ZXSim

/// Drives the real Emulator thread (as the app does) through its command queue: type SAVE,
/// look at the recorder status, export, insert the recorded tape.
final class EmulatorRecordingTests: XCTestCase {
    private var rom: Data { get throws {
        try Data(contentsOf: URL(fileURLWithPath: #filePath).deletingLastPathComponent().deletingLastPathComponent().deletingLastPathComponent().appendingPathComponent("roms/48.rom"))
    } }

    private func wait(_ seconds: Double, until cond: () -> Bool = { false }) {
        let end = Date().addingTimeInterval(seconds)
        while Date() < end, !cond() { Thread.sleep(forTimeInterval: 0.02) }
    }

    private func chord(_ e: Emulator, _ keys: [(Int, Int)]) {
        for k in keys { e.send(.key(row: k.0, bit: k.1, pressed: true)) }
        wait(0.12)
        for k in keys { e.send(.key(row: k.0, bit: k.1, pressed: false)) }
        wait(0.2)
    }

    private func export(_ e: Emulator, tzx: Bool) -> (Data?, String?) {
        let sem = DispatchSemaphore(value: 0)
        nonisolated(unsafe) var result: (Data?, String?) = (nil, nil)
        e.send(.exportRecorded(tzx: tzx) { d, err in result = (d, err); sem.signal() })
        XCTAssertEqual(sem.wait(timeout: .now() + 3), .success)
        return result
    }

    func testSaveRecordsAndTheCommandsWork() throws {
        let e = Emulator(rom: try rom, ring: AudioRing(), mailbox: FrameMailbox(), sampleRate: 48000, audioAvailable: false)
        e.start()
        defer { e.stop() }
        wait(2.5)                                       // boot
        XCTAssertEqual(e.status().recordedBlocks, 0)
        let S = (1, 1), P = (5, 0), X = (0, 2), SYM = (7, 1), ENTER = (6, 0), Z = (0, 1)
        // SAVE "x"  (fast save is the default)
        chord(e, [S]); chord(e, [SYM, P]); chord(e, [X]); chord(e, [SYM, P]); chord(e, [ENTER])
        wait(1)
        chord(e, [Z])                                   // "Start tape, then press any key"
        wait(3, until: { e.status().recordedBlocks == 2 })
        var s = e.status()
        XCTAssertEqual(s.recordedBlocks, 2)
        XCTAssertEqual(s.recordedUnsaved, 2)
        XCTAssertEqual(s.recording, 0)

        let (tap, err) = export(e, tzx: false)
        XCTAssertNil(err)
        let bytes = [UInt8](try XCTUnwrap(tap))
        XCTAssertEqual(Array(bytes.prefix(2)), [19, 0], "header block of 19 bytes")
        XCTAssertEqual(Array(bytes[3..<14]), [0] + Array("x         ".utf8), "program header named x")
        let (tzx, _) = export(e, tzx: true)
        XCTAssertEqual(Array(try XCTUnwrap(tzx).prefix(8)), Array("ZXTape!".utf8) + [0x1A])

        e.send(.markRecordedSaved)
        wait(1, until: { e.status().recordedUnsaved == 0 })
        s = e.status()
        XCTAssertEqual(s.recordedUnsaved, 0)
        XCTAssertEqual(s.recordedBlocks, 2)

        // insert the recorded tape: it appears as the current tape with 2 blocks
        let sem = DispatchSemaphore(value: 0)
        nonisolated(unsafe) var insertErr: String? = "unset"
        e.send(.insertRecordedTape { insertErr = $0; sem.signal() })
        XCTAssertEqual(sem.wait(timeout: .now() + 3), .success)
        XCTAssertNil(insertErr)
        wait(1, until: { e.status().tapeBlockCount == 2 })
        XCTAssertEqual(e.status().tapeBlockCount, 2)
        XCTAssertEqual(e.status().tapeBlocks.first, "Standard: Program: x")

        // arming, clearing
        e.send(.setRecording(true))
        wait(1, until: { e.status().recording == 1 })
        XCTAssertEqual(e.status().recording, 1)
        e.send(.setRecording(false))
        e.send(.clearRecorded)
        wait(1, until: { e.status().recordedBlocks == 0 })
        XCTAssertEqual(e.status().recordedBlocks, 0)
        XCTAssertEqual(e.status().recording, 0)
        XCTAssertNotNil(export(e, tzx: false).1, "nothing to export now")
    }

    func testPrefsDecodeWithoutFastSaveKey() throws {
        let old = #"{"windowScale":3,"fastLoad":false}"#.data(using: .utf8)!
        let p = try JSONDecoder().decode(AppPrefs.self, from: old)
        XCTAssertTrue(p.fastSave, "missing key falls back to the default (on)")
        XCTAssertFalse(p.fastLoad)
    }

    func testAppendingToTapAndTzxFiles() throws {
        let dir = FileManager.default.temporaryDirectory.appendingPathComponent("zxsim-append-\(getpid())")
        try FileManager.default.createDirectory(at: dir, withIntermediateDirectories: true)
        defer { try? FileManager.default.removeItem(at: dir) }
        let tap = dir.appendingPathComponent("a.tap"), tzx = dir.appendingPathComponent("a.tzx")
        try Data([2, 0, 0xFF, 0xFF]).write(to: tap)
        try AppModel.append(Data([3, 0, 1, 2, 3]), to: tap, tzx: false)
        XCTAssertEqual([UInt8](try Data(contentsOf: tap)), [2, 0, 0xFF, 0xFF, 3, 0, 1, 2, 3])
        let head = Data("ZXTape!".utf8) + Data([0x1A, 1, 20])
        try (head + Data([0x20, 5, 0])).write(to: tzx)
        try AppModel.append(head + Data([0x10, 0xE8, 3, 1, 0, 9]), to: tzx, tzx: true)
        XCTAssertEqual([UInt8](try Data(contentsOf: tzx)), [UInt8](head) + [0x20, 5, 0, 0x10, 0xE8, 3, 1, 0, 9], "the 10-byte header is not repeated")
        // a file that is not a .tzx is refused and left alone
        let bad = dir.appendingPathComponent("bad.tzx")
        try Data("not a tape".utf8).write(to: bad)
        XCTAssertThrowsError(try AppModel.append(head + Data([0x20, 1, 0]), to: bad, tzx: true))
        XCTAssertEqual(try Data(contentsOf: bad), Data("not a tape".utf8))
    }
}
