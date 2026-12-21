import XCTest
import ZXMachine

// MARK: - helpers

private func cstr(_ a: [CChar]) -> String { String(decoding: a.prefix { $0 != 0 }.map { UInt8(bitPattern: $0) }, as: UTF8.self) }

private func le16(_ v: Int) -> [UInt8] { [UInt8(v & 255), UInt8((v >> 8) & 255)] }

extension Spec {
    /// Types the text and runs until it has been typed (plus a few frames).
    func typeAndRun(_ text: String, extra: Int = 30) {
        let end = type(text)
        run(end - frame + extra)
    }

    /// SAVE with the given (already typed) rest of the command line: waits for the ROM prompt,
    /// presses a key, and waits until the save is over ("0 OK" again).
    func save(_ command: String, maxFrames: Int = 4000) {
        typeAndRun("S " + command + " ENTER", extra: 10)
        XCTAssertTrue(run(until: "Start tape", maxFrames: 100), "no 'Start tape' prompt\n" + screenText().joined(separator: "\n"))
        typeAndRun("Z", extra: 0)
        var n = 0
        while n < maxFrames, !(screenContains("0 OK") && !screenContains("Start tape")) { run(5); n += 5 }
        XCTAssertLessThan(n, maxFrames, "SAVE did not finish\n" + screenText().joined(separator: "\n"))
    }

    func recordedCount() -> Int { Int(zx_machine_recorded_block_count(m)) }
    func recordedDesc(_ i: Int) -> String { String(cString: zx_machine_recorded_block_desc(m, Int32(i))) }

    func export(_ fmt: ZXTapeFormat) -> (bytes: [UInt8], err: String) {
        var err = [CChar](repeating: 0, count: 256)
        let need = zx_machine_export_recorded(m, fmt, nil, 0, &err, 256)
        if need == 0 { return ([], cstr(err)) }
        var buf = [UInt8](repeating: 0, count: need)
        XCTAssertEqual(zx_machine_export_recorded(m, fmt, &buf, need, &err, 256), need)
        return (buf, "")
    }

    func poke(_ a: Int, _ bytes: [UInt8]) { for (i, b) in bytes.enumerated() { poke(a + i, b) } }
}

/// Splits a .tap into its blocks (flag + data + checksum).
private func tapBlocks(_ tap: [UInt8]) -> [[UInt8]] {
    var out: [[UInt8]] = []; var p = 0
    while p + 2 <= tap.count {
        let l = Int(tap[p]) | Int(tap[p + 1]) << 8
        out.append(Array(tap[(p + 2)..<(p + 2 + l)])); p += 2 + l
    }
    return out
}

/// (pause, data) of each ID 0x10 block of a .tzx; fails the test on any other block.
private func tzxStdBlocks(_ tzx: [UInt8]) -> [(pause: Int, data: [UInt8])] {
    XCTAssertEqual(Array(tzx.prefix(8)), Array("ZXTape!".utf8) + [0x1A])
    var out: [(Int, [UInt8])] = []; var p = 10
    while p < tzx.count {
        XCTAssertEqual(tzx[p], 0x10, "block at \(p)")
        guard tzx[p] == 0x10 else { break }
        let pause = Int(tzx[p + 1]) | Int(tzx[p + 2]) << 8, l = Int(tzx[p + 3]) | Int(tzx[p + 4]) << 8
        out.append((pause, Array(tzx[(p + 5)..<(p + 5 + l)]))); p += 5 + l
    }
    return out
}

/// The program typed in the tests: 10 PRINT "HI" / 20 BORDER 2 (tokenised, with the hidden number of BORDER's 2).
private let programBytes: [UInt8] = [0x00, 0x0A, 0x06, 0x00, 0xF5, 0x22, 0x48, 0x49, 0x22, 0x0D,
                                     0x00, 0x14, 0x09, 0x00, 0xE7, 0x32, 0x0E, 0, 0, 2, 0, 0, 0x0D]
private let codeBytes: [UInt8] = (0..<100).map { UInt8(truncatingIfNeeded: $0 &* 53 &+ 7) }
private let screenBitmap: [UInt8] = (0..<4096).map { UInt8(truncatingIfNeeded: ($0 &* 31) ^ ($0 >> 5)) }   // rows 0-127
private let screenAttrs: [UInt8] = (0..<512).map { UInt8(truncatingIfNeeded: $0 &* 5 &+ 1) & 0x7F }       // attribute rows 0-15

private func nameField(_ n: String) -> [UInt8] { var b = Array(n.utf8); while b.count < 10 { b.append(32) }; return b }

/// Expected tape for the session below: three header + data pairs.
private func expectedBlocks(screen: [UInt8]) -> [[UInt8]] {
    func blk(_ flag: UInt8, _ payload: [UInt8]) -> [UInt8] { let b = [flag] + payload; return b + [b.reduce(0, ^)] }
    return [
        blk(0, [0] + nameField("test") + le16(programBytes.count) + le16(32768) + le16(programBytes.count)),
        blk(0xFF, programBytes),
        blk(0, [3] + nameField("scr") + le16(6912) + le16(16384) + le16(32768)),
        blk(0xFF, screen),
        blk(0, [3] + nameField("code") + le16(100) + le16(32768) + le16(32768)),
        blk(0xFF, codeBytes),
    ]
}

private let saveScreen = "\"scr\" CAPS+SYMBOL SYMBOL+K"            // "scr" SCREEN$
private let saveCode = "\"code\" CAPS+SYMBOL I 32768 , 100"         // "code" CODE 32768,100

/// Boots, types the program, and SAVEs it, the screen and 100 bytes of code.
private func saveSession(fast: Bool, autoRecord: Bool = true) throws -> Spec {
    let s = try Spec()
    zx_machine_set_fast_save(s.m, fast ? 1 : 0)
    zx_machine_set_auto_record(s.m, autoRecord ? 1 : 0)
    s.run(120)
    s.typeAndRun("10 P \" CAPS+H CAPS+I \" ENTER")
    s.typeAndRun("20 B 2 ENTER")
    s.save("\"test\"")
    s.poke(0x4000, screenBitmap)
    s.poke(0x5800, screenAttrs)
    s.poke(32768, codeBytes)
    s.save(saveScreen)
    s.save(saveCode)
    return s
}

private func screenDataSaved(_ block: [UInt8]) -> [UInt8] {
    // the top two thirds of the bitmap and the first 16 attribute rows are what the test poked;
    // the lower part holds whatever the ROM had on screen
    Array(block[1..<(1 + 4096)]) + Array(block[(1 + 6144)..<(1 + 6144 + 512)])
}

// MARK: - tests

final class TapeRecordTests: XCTestCase {

    func testFastSaveRecordsHeaderAndDataBlocks() throws {
        let s = try saveSession(fast: true)
        XCTAssertEqual(s.recordedCount(), 6)
        XCTAssertEqual((0..<6).map { s.recordedDesc($0) },
                       ["Standard: Program: test", "Standard: data 23 bytes",
                        "Standard: Bytes: scr", "Standard: data 6912 bytes",
                        "Standard: Bytes: code", "Standard: data 100 bytes"])
        let blocks = tapBlocks(s.export(ZX_TAPE_TAP).bytes)
        XCTAssertEqual(blocks.count, 6)
        let exp = expectedBlocks(screen: Array(blocks[3][1..<6913]))
        for i in [0, 1, 4, 5] { XCTAssertEqual(blocks[i], exp[i], "block \(i)") }
        // SCREEN$ header: the ROM decides the unused second parameter, the rest is fixed
        XCTAssertEqual(Array(blocks[2].prefix(16)), Array(exp[2].prefix(16)))
        XCTAssertEqual(screenDataSaved(blocks[3]), screenBitmap + screenAttrs)
        for b in blocks { XCTAssertEqual(b.reduce(0, ^), 0, "checksum") }
        XCTAssertEqual(zx_machine_recorded_unsaved(s.m), 6)
        zx_machine_recorded_mark_saved(s.m)
        XCTAssertEqual(zx_machine_recorded_unsaved(s.m), 0)
    }

    func testRealTimeSaveGivesTheSameBlocksAsFastSave() throws {
        let fast = try saveSession(fast: true)
        let slow = try saveSession(fast: false)
        XCTAssertEqual(slow.recordedCount(), 6)
        // every block of the real-time recording was recognised as a standard-speed block
        XCTAssertEqual((0..<6).map { slow.recordedDesc($0) }, (0..<6).map { fast.recordedDesc($0) })
        let a = tapBlocks(fast.export(ZX_TAPE_TAP).bytes), b = tapBlocks(slow.export(ZX_TAPE_TAP).bytes)
        XCTAssertEqual(a.count, b.count)
        for i in 0..<min(a.count, b.count) {
            if i == 3 { XCTAssertEqual(screenDataSaved(a[i]), screenDataSaved(b[i])) } else { XCTAssertEqual(a[i], b[i], "block \(i)") }
        }
        // .tzx: standard blocks; the pause after a header is the BASIC one-second wait
        let tzx = tzxStdBlocks(slow.export(ZX_TAPE_TZX).bytes)
        XCTAssertEqual(tzx.count, 6)
        for i in [0, 2, 4] { XCTAssertTrue((900...1300).contains(tzx[i].pause), "pause after header \(i): \(tzx[i].pause) ms") }
        XCTAssertEqual(tzx[5].pause, 1000, "the last block has the default pause")
    }

    func testRealTimeSaveNeedsNoArming_andCanBeSwitchedOff() throws {
        let off = try saveSession(fast: false, autoRecord: false)
        XCTAssertEqual(off.recordedCount(), 0, "not armed and auto-record off: nothing is recorded")
        XCTAssertEqual(zx_machine_tape_recording(off.m), 0)
        let on = try Spec()
        XCTAssertEqual(zx_machine_tape_recording(on.m), 0)
    }

    func testSavedTapAndTzxLoadIntoAFreshMachine() throws {
        let s = try saveSession(fast: true)
        for (fmt, name) in [(ZX_TAPE_TAP, "saved.tap"), (ZX_TAPE_TZX, "saved.tzx")] {
            let file = s.export(fmt).bytes
            let f = try Spec()
            f.run(120)
            XCTAssertTrue(f.load(file, name).0)
            // LOAD "" loads the program; RUN prints HI and sets the border
            f.typeAndRun("J \"\" ENTER", extra: 60)
            XCTAssertTrue(f.screenContains("0 OK"), "\(name)\n" + f.screenText().joined(separator: "\n"))
            let prog = Int(f.peek(23635)) | Int(f.peek(23636)) << 8, vars = Int(f.peek(23627)) | Int(f.peek(23628)) << 8
            XCTAssertEqual(f.bytes(prog, vars - prog), programBytes, name)
            f.typeAndRun("R ENTER", extra: 30)
            XCTAssertTrue(f.screenContains("HI"), "\(name)\n" + f.screenText().joined(separator: "\n"))
            XCTAssertEqual(zx_machine_border(f.m), 2)
            // LOAD "" SCREEN$ and LOAD "" CODE
            f.typeAndRun("J \"\" CAPS+SYMBOL SYMBOL+K ENTER", extra: 60)
            XCTAssertEqual(f.bytes(0x4000, 4096), screenBitmap, name)
            XCTAssertEqual(f.bytes(0x5800, 512), screenAttrs, name)
            f.typeAndRun("J \"\" CAPS+SYMBOL I ENTER", extra: 60)
            XCTAssertEqual(f.bytes(32768, 100), codeBytes, name)
            XCTAssertTrue(f.screenContains("0 OK"), name)
        }
    }

    func testRealTimeRecordingReloadsInRealTime() throws {
        // the recording of a real-time SAVE, played back in real time, loads the program
        let s = try saveSession(fast: false)
        let file = s.export(ZX_TAPE_TZX).bytes
        let f = try Spec()
        zx_machine_set_fast_load(f.m, 0)
        f.run(120)
        XCTAssertTrue(f.load(file, "rt.tzx").0)
        f.typeAndRun("J \"\" ENTER", extra: 0)
        f.run(1500)
        let prog = Int(f.peek(23635)) | Int(f.peek(23636)) << 8, vars = Int(f.peek(23627)) | Int(f.peek(23628)) << 8
        XCTAssertEqual(f.bytes(prog, vars - prog), programBytes)
    }

    func testInsertRecordedTapeLoadsInTheSameMachine() throws {
        let s = try saveSession(fast: true)
        s.typeAndRun("A ENTER", extra: 100)           // NEW
        XCTAssertEqual(s.bytes(Int(s.peek(23635)) | Int(s.peek(23636)) << 8, 1), [0x80], "no program")
        XCTAssertNil(zx_machine_tape(s.m))
        var err = [CChar](repeating: 0, count: 256)
        XCTAssertEqual(zx_machine_insert_recorded_tape(s.m, &err, 256), 1, cstr(err))
        XCTAssertNotNil(zx_machine_tape(s.m))
        XCTAssertEqual(zx_tape_block_count(zx_machine_tape(s.m)), 6)
        XCTAssertEqual(zx_tape_is_playing(zx_machine_tape(s.m)), 0)
        s.typeAndRun("J \"\" ENTER", extra: 60)
        s.typeAndRun("R ENTER", extra: 30)
        XCTAssertTrue(s.screenContains("HI"), s.screenText().joined(separator: "\n"))
        XCTAssertEqual(s.recordedCount(), 6, "the recorder keeps its blocks")
    }

    func testFastSaveLeavesTheRegistersTheRomDoes() throws {
        // CALL SA-BYTES from machine code (A = flag, IX = start, DE = length) and store the registers
        let code: [UInt8] = [
            0xDD, 0x21, 0x00, 0x90,          // LD IX,0x9000
            0x11, 0x0A, 0x00,                // LD DE,10
            0x3E, 0xFF,                      // LD A,0xFF
            0xCD, 0xC2, 0x04,               // CALL 0x04C2
            0xDD, 0x22, 0x00, 0x91,          // LD (0x9100),IX
            0xED, 0x53, 0x02, 0x91,          // LD (0x9102),DE
            0x22, 0x04, 0x91,                // LD (0x9104),HL
            0xED, 0x43, 0x06, 0x91,          // LD (0x9106),BC
            0xF5, 0xE1, 0x22, 0x08, 0x91,    // PUSH AF; POP HL; LD (0x9108),HL
            0x08, 0xF5, 0xE1, 0x08,          // EX AF,AF'; PUSH AF; POP HL; EX AF,AF'
            0x22, 0x0A, 0x91,                // LD (0x910A),HL
            0x3E, 0x01, 0x32, 0x0C, 0x91,    // LD A,1; LD (0x910C),A   (reached)
            0xC9,                            // RET
        ]
        var results: [[UInt8]] = []
        for fast in [true, false] {
            let s = try Spec()
            zx_machine_set_fast_save(s.m, fast ? 1 : 0)
            s.run(120)
            s.poke(32768, code)
            s.poke(0x9000, Array(0..<10))
            s.typeAndRun("T CAPS+SYMBOL L 32768 ENTER", extra: 0)          // RANDOMIZE USR 32768
            var n = 0
            while s.peek(0x910C) != 1 && n < 3000 { s.run(5); n += 5 }
            XCTAssertEqual(s.peek(0x910C), 1, "fast=\(fast): the call returned")
            results.append(s.bytes(0x9100, 12))
            s.run(30)                                   // let a real-time capture see its silence
            XCTAssertEqual(s.recordedCount(), 1)
            XCTAssertEqual(tapBlocks(s.export(ZX_TAPE_TAP).bytes).first, [0xFF] + Array(0..<10) + [(Array(0..<10) as [UInt8]).reduce(0xFF, ^)], "fast=\(fast)")
        }
        XCTAssertEqual(results[0], results[1], "registers after SA-BYTES: trap \(results[0]) vs ROM \(results[1])")
    }

    func testResetKeepsRecordedBlocksAndClearEmptiesThem() throws {
        let s = try saveSession(fast: true)
        zx_machine_reset(s.m)
        XCTAssertEqual(s.recordedCount(), 6)
        zx_machine_clear_recorded(s.m)
        XCTAssertEqual(s.recordedCount(), 0)
        XCTAssertEqual(zx_machine_recorded_unsaved(s.m), 0)
        XCTAssertTrue(s.export(ZX_TAPE_TAP).err.contains("nothing"))
        var err = [CChar](repeating: 0, count: 64)
        XCTAssertEqual(zx_machine_insert_recorded_tape(s.m, &err, 64), 0)
    }

    func testInsertTapeWithoutReset() throws {
        let s = try Spec()
        s.run(120)
        s.typeAndRun("10 P \"X\" ENTER")
        var err = [CChar](repeating: 0, count: 64)
        let tap = makeCodeTap(name: "x", start: 40000, [1, 2, 3])
        XCTAssertEqual(tap.withUnsafeBufferPointer { zx_machine_insert_tape(s.m, $0.baseAddress, tap.count, ZX_TAPE_AUTO, &err, 64) }, 1)
        XCTAssertEqual(zx_tape_block_count(zx_machine_tape(s.m)), 2)
        s.run(5)
        XCTAssertTrue(s.screenContains("PRINT \"x\""), "the machine was not reset\n" + s.screenText().joined(separator: "\n"))
        XCTAssertEqual(tap.withUnsafeBufferPointer { zx_machine_insert_tape(s.m, $0.baseAddress, 3, ZX_TAPE_TZX, &err, 64) }, 0, "bad data is refused")
    }
}

/// Pulse widths (ID 0x12 / 0x13 blocks) and pauses (ID 0x20) of a .tzx made of those blocks.
private func tzxPulses(_ tzx: [UInt8]) -> (pulses: [UInt32], pauses: [Int]) {
    var pulses: [UInt32] = [], pauses: [Int] = []; var p = 10
    while p < tzx.count {
        switch tzx[p] {
        case 0x12:
            let len = UInt32(tzx[p + 1]) | UInt32(tzx[p + 2]) << 8, n = Int(tzx[p + 3]) | Int(tzx[p + 4]) << 8
            pulses += [UInt32](repeating: len, count: n); p += 5
        case 0x13:
            let n = Int(tzx[p + 1])
            for i in 0..<n { pulses.append(UInt32(tzx[p + 2 + 2 * i]) | UInt32(tzx[p + 3 + 2 * i]) << 8) }
            p += 2 + 2 * n
        case 0x20: pauses.append(Int(tzx[p + 1]) | Int(tzx[p + 2]) << 8); p += 3
        default: XCTFail("unexpected block \(tzx[p])"); return (pulses, pauses)
        }
    }
    return (pulses, pauses)
}

// MARK: - custom savers (edge recording)

/// A saver of our own: plays a table of delays through OUT (0xFE) with MIC toggling. One pulse lasts 13*b + 60 T.
private func pulseCode(count: Int) -> [UInt8] {
    var c: [UInt8] = [0xF3]                                       // DI
    c += [0x21, 0x00, 0x90, 0x11] + le16(count) + [0x0E, 0x00]    // LD HL,0x9000 ; LD DE,count ; LD C,0
    let loop = c.count
    c += [0x79, 0xEE, 0x08, 0x4F, 0xD3, 0xFE, 0x46, 0x23, 0x10, 0xFE, 0x1B, 0x7A, 0xB3]
    c += [0x20, UInt8(truncatingIfNeeded: loop - (c.count + 2))]  // JR NZ,loop
    c += [0xAF, 0xD3, 0xFE]                                       // XOR A ; OUT (0xFE),A   (MIC low again)
    return c
}
private func pulseDuration(_ b: UInt8) -> UInt32 { 13 * UInt32(b) + 60 }

final class CustomSaverRecordingTests: XCTestCase {
    func run(_ s: Spec, table: [UInt8], tail: [UInt8] = [0x18, 0xFE], frames: Int) {
        var snap = makeSna(code: pulseCode(count: table.count) + tail)
        for (i, b) in table.enumerated() { snap[27 + 0x5000 + i] = b }     // 0x9000
        XCTAssertTrue(s.load(snap, "saver.sna").0)
        s.run(frames)
    }

    func testManualRecordingKeepsExactPulsesAndTheTapeReplaysThem() throws {
        let s = try Spec()
        let table: [UInt8] = (0..<301).map { UInt8(20 + ($0 * 7) % 150) }       // odd count: ends with MIC high
        zx_machine_tape_record(s.m, 1)
        XCTAssertEqual(zx_machine_tape_recording(s.m), 1)
        run(s, table: table, frames: 40)                                         // 0.8 s: the silence closes the block
        XCTAssertEqual(s.recordedCount(), 1)
        XCTAssertTrue(s.recordedDesc(0).hasPrefix("Non-standard: 301 pulses"), s.recordedDesc(0))
        // a custom saver is recorded as pulses and cannot go in a .tap
        let tap = s.export(ZX_TAPE_TAP)
        XCTAssertEqual(tap.bytes.count, 0)
        XCTAssertTrue(tap.err.contains(".tzx"), tap.err)
        // the saver's OUT instructions are delayed by ULA contention (up to 6 T), so allow for it
        let tzx = s.export(ZX_TAPE_TZX).bytes
        let (recorded, _) = tzxPulses(tzx)
        XCTAssertEqual(recorded.count, 301)
        for (i, b) in table.enumerated().prefix(300) {
            XCTAssertLessThanOrEqual(abs(Int(recorded[i]) - Int(pulseDuration(b))), 8, "pulse \(i)")
        }
        // insert it and play it: the pulses come back exactly as recorded
        XCTAssertEqual(zx_machine_insert_recorded_tape(s.m, nil, 0), 1)
        let t = try XCTUnwrap(zx_machine_tape(s.m))
        zx_tape_play(t)
        var widths: [UInt32] = []
        var el: UInt32 = 0
        _ = zx_tape_next_edge(t, 0x7fff_ffff, &el)                                // skip the leading low level
        while widths.count < 301, zx_tape_next_edge(t, 0x7fff_ffff, &el) != 0 { widths.append(el) }
        XCTAssertEqual(widths, recorded, "exact pulse widths")
    }

    func testStandardTimedBlockFromACustomSaverIsStoredAsAStandardBlock() throws {
        // pilot, sync and bits generated by our own code with timings close to the ROM's
        let payload: [UInt8] = [0xFF] + (0..<20).map { UInt8(truncatingIfNeeded: $0 &* 29 &+ 3) }
        let data = payload + [payload.reduce(0, ^)]
        var table = [UInt8](repeating: 162, count: 3223) + [47, 52]
        for byte in data { for k in (0..<8).reversed() { let b: UInt8 = (byte >> UInt8(k)) & 1 == 1 ? 127 : 61; table += [b, b] } }
        let s = try Spec()
        zx_machine_tape_record(s.m, 1)
        run(s, table: table, frames: 220)
        XCTAssertEqual(s.recordedCount(), 1)
        XCTAssertEqual(s.recordedDesc(0), "Standard: data 20 bytes")
        let blocks = tapBlocks(s.export(ZX_TAPE_TAP).bytes)
        XCTAssertEqual(blocks, [data])
    }

    func testSilenceSplitsBlocksAndTheMeasuredPauseIsStored() throws {
        // burst, ~0.97 s of silence, burst again
        var code = pulseCode(count: 301)
        let burst = code
        code = [0xCD, 0x10, 0x80] + [0xCD, 0x30, 0x80] + [0xCD, 0x10, 0x80, 0x18, 0xFE]     // CALL burst; CALL wait; CALL burst; JR $
        while code.count < 0x10 { code.append(0) }
        code += Array(burst.dropLast(0)) + [0xC9]                                            // at 0x8010: burst ; RET
        while code.count < 0x30 { code.append(0) }
        // wait: two rounds of LD BC,0xFFFF ; DEC BC ; LD A,B ; OR C ; JR NZ  (26 T per step)
        code += [0x16, 0x02, 0x01, 0xFF, 0xFF, 0x0B, 0x78, 0xB1, 0x20, 0xFB, 0x15, 0x20, 0xF5, 0xC9]
        var snap = makeSna(code: code)
        let table: [UInt8] = (0..<301).map { UInt8(30 + ($0 * 11) % 100) }
        for (i, b) in table.enumerated() { snap[27 + 0x5000 + i] = b }
        let s = try Spec()
        zx_machine_tape_record(s.m, 1)
        XCTAssertTrue(s.load(snap, "two.sna").0)
        s.run(25)
        XCTAssertEqual(s.recordedCount(), 1, "the first burst is closed after the silence, the second is still being recorded")
        s.run(60)
        XCTAssertEqual(s.recordedCount(), 2)
        // pauses: the first block's pause is the measured silence (2 x 65535 x 26 T = 0.97 s), the last is 1 s
        let tzx = s.export(ZX_TAPE_TZX).bytes
        let pauses = tzxPulses(tzx).pauses
        XCTAssertEqual(pauses.count, 2)
        XCTAssertTrue((940...1000).contains(pauses[0]), "\(pauses)")
        XCTAssertEqual(pauses[1], 1000)
    }

    func testCustomSaverIsNotTrappedAndStopRecordingClosesTheBlock() throws {
        let s = try Spec()                                              // fast save is on (default)
        let table = [UInt8](repeating: 100, count: 101)
        zx_machine_tape_record(s.m, 1)
        run(s, table: table, frames: 3)                                 // 3 frames: shorter than the silence limit
        XCTAssertEqual(s.recordedCount(), 0, "the block is still open")
        zx_machine_tape_record(s.m, 0)
        XCTAssertEqual(zx_machine_tape_recording(s.m), 0)
        XCTAssertEqual(s.recordedCount(), 1)
        // not armed: a second run records nothing
        run(s, table: table, frames: 40)
        XCTAssertEqual(s.recordedCount(), 1)
    }

    func testShortBurstsAreIgnoredAsNoise() throws {
        let s = try Spec()
        zx_machine_tape_record(s.m, 1)
        run(s, table: [60, 60, 60, 60, 60], frames: 40)
        XCTAssertEqual(s.recordedCount(), 0)
    }
}
