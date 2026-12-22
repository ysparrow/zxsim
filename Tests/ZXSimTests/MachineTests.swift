import XCTest
@testable import ZXSim

/// What a fake core saw, readable from the test thread.
private final class CoreLog: @unchecked Sendable {
    private let lk = NSLock()
    private var _frames = 0, _closed = false, _commands = 0
    var frames: Int { lk.withLock { _frames } }
    var closed: Bool { lk.withLock { _closed } }
    var commands: Int { lk.withLock { _commands } }
    func frame() { lk.withLock { _frames += 1 } }
    func close() { lk.withLock { _closed = true } }
    func command() { lk.withLock { _commands += 1 } }
}

/// Publishes NES-format frames filled with one byte.
private final class FakeCore: MachineCore {
    let kind: MachineKind
    let frameSeconds = 0.01
    let log: CoreLog
    private let pixels = [UInt8](repeating: 0x21, count: FrameFormat.nesNTSC.byteCount)
    init(_ kind: MachineKind, _ log: CoreLog) { self.kind = kind; self.log = log }
    func runFrame() { log.frame() }
    func publish(to mailbox: FrameMailbox, timestamp: Double) {
        pixels.withUnsafeBytes { mailbox.publish($0.baseAddress!, format: .nesNTSC, timestamp: timestamp) }
    }
    func readAudio(into buf: UnsafeMutableBufferPointer<Float>) -> Int { 0 }
    func handle(_ c: EmuCommand, _ ctx: CoreContext) {
        log.command()
        if case .loadFile(_, _, let done) = c { done(nil) }
    }
    func fillStatus(_ s: inout EmuStatus, force: Bool) { s.frames = UInt64(log.frames) }
    func close() { log.close() }
}

private func waitFor(_ seconds: Double, until cond: () -> Bool) {
    let end = Date().addingTimeInterval(seconds)
    while Date() < end, !cond() { Thread.sleep(forTimeInterval: 0.01) }
}

private func romData() throws -> Data {
    try Data(contentsOf: URL(fileURLWithPath: #filePath).deletingLastPathComponent().deletingLastPathComponent()
        .deletingLastPathComponent().appendingPathComponent("roms/48.rom"))
}

private func loadFile(_ e: Emulator) -> String? {
    let sem = DispatchSemaphore(value: 0)
    nonisolated(unsafe) var result: String? = "no answer"
    e.send(.loadFile(Data([1, 2, 3]), name: "x.tap") { result = $0; sem.signal() })
    XCTAssertEqual(sem.wait(timeout: .now() + 3), .success)
    return result
}

final class MachineSwitchingTests: XCTestCase {
    private func emulator(rom: Data?, mailbox: FrameMailbox = FrameMailbox(), _ logs: [(MachineKind, CoreLog)]) -> Emulator {
        Emulator(rom: rom, ring: AudioRing(), mailbox: mailbox, sampleRate: 48000, audioAvailable: false,
                 cores: logs.map { kind, log in { _ in FakeCore(kind, log) } })
    }

    func testOnlyTheActiveCoreRunsAndSwitchingShowsItsFrame() throws {
        let log = CoreLog(), mailbox = FrameMailbox()
        let e = emulator(rom: try romData(), mailbox: mailbox, [(.nes, log)])
        e.start()
        waitFor(2, until: { e.status().frames > 3 })
        XCTAssertEqual(e.status().machine, .spectrum)
        XCTAssertEqual(mailbox.latest()?.format, .spectrum)
        XCTAssertEqual(log.frames, 0)

        e.send(.setPaused(true))
        e.send(.activate(.nes))
        waitFor(2, until: { e.status().machine == .nes })
        XCTAssertEqual(e.status().machine, .nes)
        XCTAssertEqual(mailbox.latest()?.format, .nesNTSC, "published at once, even while paused")
        XCTAssertEqual(log.frames, 0)
        e.send(.setPaused(false))
        waitFor(2, until: { log.frames > 3 })
        XCTAssertGreaterThan(log.frames, 3)

        e.send(.activate(.spectrum))
        waitFor(2, until: { e.status().machine == .spectrum })
        let stopped = log.frames
        Thread.sleep(forTimeInterval: 0.1)
        XCTAssertEqual(log.frames, stopped)
        XCTAssertEqual(mailbox.latest()?.format, .spectrum)
        e.stop()
        XCTAssertTrue(log.closed)
    }

    func testCommandsReachTheirOwnCoreWhenItIsInactive() {
        let spectrum = CoreLog(), nes = CoreLog()
        let e = emulator(rom: nil, [(.spectrum, spectrum), (.nes, nes)])
        e.start(); defer { e.stop() }
        e.send(.activate(.nes))
        XCTAssertNil(loadFile(e))
        XCTAssertEqual(spectrum.commands, 1)
        XCTAssertEqual(nes.commands, 0)
        e.send(.reset)                      // goes to the active machine
        waitFor(2, until: { nes.commands == 1 })
        XCTAssertEqual(nes.commands, 1)
        XCTAssertEqual(spectrum.commands, 1)
    }

    func testRunsWithoutASpectrum() {
        let log = CoreLog()
        let e = emulator(rom: nil, [(.nes, log)])
        e.start(); defer { e.stop() }
        waitFor(2, until: { e.status().frames > 3 })
        XCTAssertEqual(e.status().machine, .nes)
        XCTAssertNotNil(loadFile(e), "a command without a machine still completes, with an error")
        e.send(.activate(.spectrum))        // ignored
        waitFor(0.1, until: { false })
        XCTAssertEqual(e.status().machine, .nes)
    }

    func testRunsWithNoCoreAtAll() {
        let e = emulator(rom: nil, [])
        e.start(); defer { e.stop() }
        XCTAssertNotNil(loadFile(e))
    }

    func testUnsavedRecordingStaysVisibleWhileAnotherMachineIsActive() throws {
        let e = emulator(rom: try romData(), [(.nes, CoreLog())])
        e.start(); defer { e.stop() }
        waitFor(2.5, until: { false })      // boot
        func chord(_ keys: [(Int, Int)]) {
            for k in keys { e.send(.key(row: k.0, bit: k.1, pressed: true)) }
            waitFor(0.12, until: { false })
            for k in keys { e.send(.key(row: k.0, bit: k.1, pressed: false)) }
            waitFor(0.2, until: { false })
        }
        let S = (1, 1), P = (5, 0), X = (0, 2), SYM = (7, 1), ENTER = (6, 0), Z = (0, 1)
        chord([S]); chord([SYM, P]); chord([X]); chord([SYM, P]); chord([ENTER])      // SAVE "x"
        waitFor(1, until: { false })
        chord([Z])
        waitFor(3, until: { e.status().recordedBlocks == 2 })
        e.send(.activate(.nes))
        waitFor(2, until: { e.status().machine == .nes })
        let s = e.status()
        XCTAssertEqual(s.machine, .nes)
        XCTAssertEqual(s.recordedBlocks, 2)
        XCTAssertEqual(s.recordedUnsaved, 2)
        XCTAssertFalse(s.tapePresent, "the rest of the status is the active machine's")
        e.send(.markRecordedSaved)          // still delivered to the Spectrum
        waitFor(2, until: { e.status().recordedUnsaved == 0 })
        XCTAssertEqual(e.status().recordedUnsaved, 0)
    }
}

final class FrameFormatMailboxTests: XCTestCase {
    func testFramesCarryTheirFormat() {
        let m = FrameMailbox()
        XCTAssertGreaterThanOrEqual(FrameMailbox.capacity, 352 * 296)
        XCTAssertGreaterThanOrEqual(FrameMailbox.capacity, 256 * 240 * 2)
        let nes = [UInt16](repeating: 0x1C5, count: 256 * 240)
        let phase = FrameSignalPhase(phase: 7, firstLineOdd: true)
        nes.withUnsafeBytes { m.publish($0.baseAddress!, format: .nesNTSC, phase: phase, timestamp: 1) }
        let a = m.latest()!
        XCTAssertEqual(a.format, .nesNTSC)
        XCTAssertEqual(a.phase, phase)
        a.data.withMemoryRebound(to: UInt16.self, capacity: 256 * 240) {
            XCTAssertEqual($0[0], 0x1C5); XCTAssertEqual($0[256 * 240 - 1], 0x1C5)
        }
        let zx = [UInt8](repeating: 5, count: FrameMailbox.size)
        zx.withUnsafeBufferPointer { m.publish($0.baseAddress!, timestamp: 2) }
        XCTAssertEqual(m.latest()!.format, .spectrum)
        XCTAssertEqual(m.latest()!.data[FrameMailbox.size - 1], 5)
    }
}

final class FrameBlendTests: XCTestCase {
    private func blend(_ display: Double, _ content: Double, _ was: Bool = true) -> Bool {
        FrameBlend.shouldBlend(displayHz: display, contentHz: content, wasBlending: was)
    }

    func testSpectrumKeepsBlendingOnCommonPanels() {
        let zx = 1 / FrameFormat.spectrum.frameSeconds
        for hz in [60.0, 120, 59.94, 144, 75] {
            XCTAssertTrue(blend(hz, zx, true), "\(hz)")
            XCTAssertTrue(blend(hz, zx, false), "\(hz)")
        }
    }

    func testNearIntegerMultiplesAreNotBlended() {
        for hz in [60.0, 120, 59.94, 180, 240] {
            XCTAssertFalse(blend(hz, 60.0988, true), "\(hz)")
            XCTAssertFalse(blend(hz, 60.0988, false), "\(hz)")
        }
        XCTAssertFalse(blend(100, 50.007))
    }

    func testHysteresis() {
        let hz = 100.0, content = 50.35     // 0.7% off: between the two thresholds
        XCTAssertTrue(blend(hz, content, true))
        XCTAssertFalse(blend(hz, content, false))
    }

    func testDegenerateRatesBlend() {
        XCTAssertTrue(blend(0, 50))
        XCTAssertTrue(blend(20, 60))
    }
}

final class PadMappingTests: XCTestCase {
    func testDirectionsAndFireButtons() {
        XCTAssertEqual(PadButtons.kempston([]), 0)
        XCTAssertEqual(PadButtons.kempston([.right]), KeyMap.kRight)
        XCTAssertEqual(PadButtons.kempston([.left]), KeyMap.kLeft)
        XCTAssertEqual(PadButtons.kempston([.down]), KeyMap.kDown)
        XCTAssertEqual(PadButtons.kempston([.up]), KeyMap.kUp)
        for b: PadButtons in [.south, .east, .west, .north, .leftShoulder, .rightShoulder, .rightTrigger] {
            XCTAssertEqual(PadButtons.kempston([b]), KeyMap.kFire)
        }
        for b: PadButtons in [.menu, .options, .leftTrigger] { XCTAssertEqual(PadButtons.kempston([b]), 0) }
    }

    func testControllersAreCombined() {
        XCTAssertEqual(PadButtons.kempston([[.up, .south], [.left], []]), KeyMap.kUp | KeyMap.kLeft | KeyMap.kFire)
    }
}
