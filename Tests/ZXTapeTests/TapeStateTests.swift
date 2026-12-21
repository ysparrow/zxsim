import XCTest
import ZXTape

final class TapeStateTests: XCTestCase {
    func save(_ t: Tape) -> [UInt8] {
        let n = zx_tape_save_state(t, nil, 0)
        XCTAssertGreaterThan(n, 0)
        var b = [UInt8](repeating: 0, count: n)
        XCTAssertEqual(zx_tape_save_state(t, &b, n), n)
        return b
    }
    func restore(_ b: [UInt8]) -> Tape? {
        var err = [CChar](repeating: 0, count: 128)
        let t = b.withUnsafeBufferPointer { zx_tape_load_state($0.baseAddress, b.count, &err, 128) }
        if t == nil { XCTFail("restore failed: \(String(decoding: err.prefix { $0 != 0 }.map { UInt8(bitPattern: $0) }, as: UTF8.self))") }
        return t
    }

    /// Plays `bytes`, cuts at each point, restores into a second tape and checks that both produce
    /// the same pulses from there to the end of the tape.
    func checkCuts(_ bytes: [UInt8], _ fmt: ZXTapeFormat, cuts: [UInt32], limit: Int = 400_000,
                   file: StaticString = #filePath, line: UInt = #line) throws {
        for cut in cuts {
            let a = try XCTUnwrap(openTape(bytes, fmt, file: file, line: line))
            defer { zx_tape_free(a) }
            zx_tape_play(a)
            _ = zx_tape_advance(a, cut)
            let blob = save(a)
            let b = try XCTUnwrap(restore(blob))
            defer { zx_tape_free(b) }
            XCTAssertEqual(zx_tape_is_playing(b), zx_tape_is_playing(a), file: file, line: line)
            XCTAssertEqual(zx_tape_ear(b), zx_tape_ear(a), file: file, line: line)
            XCTAssertEqual(zx_tape_current_block(b), zx_tape_current_block(a), file: file, line: line)
            XCTAssertEqual(save(b), blob, "re-saving a restored tape gives the same bytes (cut \(cut))", file: file, line: line)
            let ea = runEdges(a, limit: limit), eb = runEdges(b, limit: limit)
            XCTAssertEqual(ea, eb, "cut \(cut)", file: file, line: line)
            XCTAssertEqual(zx_tape_at_end(a), zx_tape_at_end(b), file: file, line: line)
        }
    }

    func testTapMidPilotMidDataAndBetweenBlocks() throws {
        let tap = tapFile([headerBlock(type: 3, name: "state", length: 40), stdBlock(flag: 0xFF, payload: testPayload(40, seed: 5)),
                           stdBlock(flag: 0xFF, payload: testPayload(30, seed: 6))])
        try checkCuts(tap, ZX_TAPE_TAP, cuts: [0, 1, 1000, 70_000, 5_000_000, 9_000_000, 20_000_000, 27_000_000, 60_000_000])
    }

    func testTzxWithTurboPulsesLoopsAndPauses() throws {
        var z = TZXBuilder()
        z.std(stdBlock(flag: 0xFF, payload: testPayload(20, seed: 9)), pause: 300)
        z.add(0x24, le16(3))                                  // loop start x3
        z.tone(len: 2000, count: 30)
        z.pulses([700, 800, 900])
        z.add(0x25)                                           // loop end
        z.turbo(pilot: 1500, s1: 400, s2: 500, b0: 500, b1: 1000, pilotN: 200, used: 5, pause: 50, testPayload(25, seed: 3))
        z.pure(b0: 600, b1: 1200, pause: 20, testPayload(10, seed: 4))
        z.direct(ts: 80, used: 3, pause: 5, testPayload(12, seed: 7))
        z.pause(40)
        z.add(0x20, le16(0))                                  // stop the tape
        z.std(stdBlock(flag: 0xFF, payload: [1, 2, 3]))
        try checkCuts(z.bytes, ZX_TAPE_TZX, cuts: [100, 500_000, 2_000_000, 3_000_000, 5_500_000, 7_000_000, 9_000_000, 12_000_000])
    }

    func testTzxCSWZRLEBlockKeepsItsInflatedBufferAcrossRestore() throws {
        let comp = CSWVectors.bytes(CSWVectors.compressedHex)
        let exp = CSWVectors.bytes(CSWVectors.expectedHex)
        var z = TZXBuilder()
        z.std(stdBlock(flag: 0xFF, payload: [9, 9]), pause: 10)
        z.dword(0x18, le16(2) + le24(35000) + [2] + le32(exp.count) + comp)
        z.std(stdBlock(flag: 0xFF, payload: [7]))
        try checkCuts(z.bytes, ZX_TAPE_TZX, cuts: [300_000, 400_000, 2_000_000, 8_000_000, 20_000_000, 100_000_000])
    }

    func testWavDecoderStateIsRestoredExactly() throws {
        let src = try XCTUnwrap(openTape(tapFile([stdBlock(flag: 0xFF, payload: testPayload(30, seed: 21))]), ZX_TAPE_TAP))
        var o = WavOptions()
        o.noise = 0.02; o.dc = 0.1
        let wav = renderWav(src, o)
        zx_tape_free(src)
        try checkCuts(wav, ZX_TAPE_WAV, cuts: [10, 1_000_000, 8_000_000, 30_000_000], limit: 100_000)
    }

    func testSeekedAndStoppedTapeRestoresStopped() throws {
        let tap = tapFile([stdBlock(flag: 0xFF, payload: testPayload(8, seed: 1)), stdBlock(flag: 0xFF, payload: testPayload(8, seed: 2))])
        let a = try XCTUnwrap(openTape(tap, ZX_TAPE_TAP))
        defer { zx_tape_free(a) }
        zx_tape_seek_block(a, 1)
        let b = try XCTUnwrap(restore(save(a)))
        defer { zx_tape_free(b) }
        XCTAssertEqual(zx_tape_is_playing(b), 0)
        XCTAssertEqual(zx_tape_current_block(b), 1)
        XCTAssertEqual(zx_tape_block_count(b), 2)
        XCTAssertEqual(String(cString: zx_tape_block_desc(b, 1)), String(cString: zx_tape_block_desc(a, 1)))
    }

    func testBadBlobsAreRejected() throws {
        let a = try XCTUnwrap(openTape(tapFile([stdBlock(flag: 0xFF, payload: [1, 2, 3])]), ZX_TAPE_TAP))
        defer { zx_tape_free(a) }
        let good = save(a)
        var err = [CChar](repeating: 0, count: 128)
        for bad in [Array(good.prefix(good.count - 9)), Array(good.prefix(7)), [], Array("ZXTS".utf8) + [9] + good.dropFirst(5)] {
            let t = bad.withUnsafeBufferPointer { zx_tape_load_state($0.baseAddress, bad.count, &err, 128) }
            XCTAssertNil(t)
            XCTAssertNotEqual(err[0], 0)
        }
    }
}
