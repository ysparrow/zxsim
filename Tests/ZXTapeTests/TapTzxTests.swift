import XCTest
import ZXTape

/// Expected pulse widths of a standard-timing block (without the pause).
func expectedStd(_ data: [UInt8], pilotN: Int? = nil) -> [UInt32] {
    var out = [UInt32](repeating: 2168, count: pilotN ?? (data[0] < 128 ? 8063 : 3223))
    out += [667, 735]
    for byte in data {
        for b in (0..<8).reversed() {
            let w: UInt32 = (byte >> UInt8(b)) & 1 == 1 ? 1710 : 855
            out += [w, w]
        }
    }
    return out
}

final class TapTests: XCTestCase {
    func testHeaderBlockTimings() throws {
        let hdr = headerBlock(type: 0, name: "TESTPROG", length: 100, p1: 10, p2: 100)
        let t = try XCTUnwrap(openTape(tapFile([hdr])))
        defer { zx_tape_free(t) }
        XCTAssertEqual(zx_tape_format(t), ZX_TAPE_TAP)
        let p = pulseWidths(t)
        let exp = expectedStd(hdr)
        XCTAssertEqual(exp.count, 8063 + 2 + 19 * 16)
        XCTAssertGreaterThanOrEqual(p.count, exp.count)
        XCTAssertEqual(Array(p.prefix(exp.count)), exp)
    }

    func testDataBlockPilotLength() throws {
        let blk = stdBlock(flag: 0xFF, payload: testPayload(40))
        let t = try XCTUnwrap(openTape(tapFile([blk])))
        defer { zx_tape_free(t) }
        let p = pulseWidths(t)
        XCTAssertEqual(p[3222], 2168)
        XCTAssertEqual(p[3223], 667)
        XCTAssertEqual(p[3224], 735)
        XCTAssertEqual(Array(p.prefix(expectedStd(blk).count)), expectedStd(blk))
    }

    func testPauseAndEndOfTape() throws {
        let blk = stdBlock(flag: 0xFF, payload: [0x55, 0xAA])
        let t = try XCTUnwrap(openTape(tapFile([blk])))
        defer { zx_tape_free(t) }
        let total = expectedStd(blk).reduce(0, { $0 + Int($1) })
        zx_tape_play(t)
        XCTAssertEqual(zx_tape_advance(t, UInt32(total)), blk.count > 0 ? zx_tape_ear(t) : 0)
        XCTAssertEqual(zx_tape_is_playing(t), 1)
        // the last pulse is #n (n odd => high); then 1 ms of the opposite level, then low
        let n = expectedStd(blk).count
        XCTAssertEqual(n % 2, 1)
        _ = zx_tape_advance(t, 1)
        XCTAssertEqual(zx_tape_ear(t), 0)
        for _ in 0..<10 { XCTAssertEqual(zx_tape_advance(t, 100_000), 0) }
        XCTAssertEqual(zx_tape_is_playing(t), 1)
        XCTAssertEqual(zx_tape_at_end(t), 0)
        // total pause = 1000 ms = 3 500 000 T; we have consumed 1 + 1_000_000
        _ = zx_tape_advance(t, 3_500_000 - 1_000_001)
        XCTAssertEqual(zx_tape_is_playing(t), 1, "pause must last exactly 1000 ms")
        _ = zx_tape_advance(t, 1)
        XCTAssertEqual(zx_tape_is_playing(t), 0)
        XCTAssertEqual(zx_tape_at_end(t), 1)
    }

    func testFinalOneMsEdgeAndLowPause() throws {
        // even number of pulses => last pulse low => the pause starts with a 1 ms HIGH level
        var z = TZXBuilder()
        z.pure(b0: 800, b1: 1600, used: 1, pause: 100, [0x80])   // one 1-bit: 2 pulses of 1600
        let t = try XCTUnwrap(openTape(z.bytes))
        defer { zx_tape_free(t) }
        zx_tape_play(t)
        XCTAssertEqual(zx_tape_advance(t, 1), 1)          // pulse 1 high
        XCTAssertEqual(zx_tape_advance(t, 1599), 1)
        XCTAssertEqual(zx_tape_advance(t, 1), 0)          // pulse 2 low
        XCTAssertEqual(zx_tape_advance(t, 1599), 0)
        XCTAssertEqual(zx_tape_advance(t, 1), 1)          // final 1 ms edge
        XCTAssertEqual(zx_tape_advance(t, 3499), 1)
        XCTAssertEqual(zx_tape_advance(t, 1), 0)          // low for the rest of the pause
        XCTAssertEqual(zx_tape_advance(t, 100 * 3500 - 3500 - 2), 0)
        XCTAssertEqual(zx_tape_is_playing(t), 1)
        _ = zx_tape_advance(t, 2)
        XCTAssertEqual(zx_tape_is_playing(t), 0)
    }

    func testRomDecodeTwoBlocks() throws {
        let hdr = headerBlock(type: 3, name: "SCREEN$", length: 6912, p1: 16384)
        let data = stdBlock(flag: 0xFF, payload: testPayload(300, seed: 7))
        let t = try XCTUnwrap(openTape(tapFile([hdr, data])))
        defer { zx_tape_free(t) }
        XCTAssertEqual(decodeBlocks(pulseWidths(t)), [hdr, data])
    }

    func testPollingLoaderMatchesEdges() throws {
        // the ROM samples EAR every ~59 T; decode through advance(59)
        let data = stdBlock(flag: 0xFF, payload: testPayload(120, seed: 3))
        let t = try XCTUnwrap(openTape(tapFile([data, data])))
        defer { zx_tape_free(t) }
        XCTAssertEqual(decodeBlocks(pollIntervals(t)), [data, data])
    }

    func testAdvanceGranularityInvariant() throws {
        var z = TZXBuilder()
        z.std(stdBlock(flag: 0xFF, payload: testPayload(8)), pause: 20)
        z.pulses([100, 3, 1000, 5000])
        z.pause(3)
        let a = try XCTUnwrap(openTape(z.bytes)), b = try XCTUnwrap(openTape(z.bytes))
        defer { zx_tape_free(a); zx_tape_free(b) }
        zx_tape_play(a); zx_tape_play(b)
        var k = 0
        while zx_tape_is_playing(a) != 0 && k < 400_000 {
            let la = zx_tape_advance(a, 1)
            var lb = zx_tape_ear(b)
            // b advances in chunks of 7 and compared on chunk boundaries
            if k % 7 == 6 { lb = zx_tape_advance(b, 7); XCTAssertEqual(la, lb, "at T=\(k + 1)") }
            k += 1
        }
        XCTAssertGreaterThan(k, 100_000)
    }

    func testStoppedTapeDoesNotAdvance() throws {
        let t = try XCTUnwrap(openTape(tapFile([stdBlock(flag: 0xFF, payload: [1, 2, 3])])))
        defer { zx_tape_free(t) }
        XCTAssertEqual(zx_tape_is_playing(t), 0)
        for _ in 0..<10 { XCTAssertEqual(zx_tape_advance(t, 10_000), 0) }
        zx_tape_play(t)
        _ = zx_tape_advance(t, 5000)
        XCTAssertEqual(zx_tape_ear(t), 1)
        zx_tape_stop(t)
        let c = zx_tape_current_block(t)
        _ = zx_tape_advance(t, 100_000_000)
        XCTAssertEqual(zx_tape_current_block(t), c)
        XCTAssertEqual(zx_tape_is_playing(t), 0)
    }

    func testTruncatedTAP() throws {
        let blk = stdBlock(flag: 0xFF, payload: testPayload(50))
        var f = tapFile([blk])
        f.removeLast(10)
        let t = try XCTUnwrap(openTape(f))
        defer { zx_tape_free(t) }
        XCTAssertEqual(zx_tape_block_count(t), 1)
        let p = pulseWidths(t)
        XCTAssertGreaterThan(p.count, 3223)
    }

    func testBlockListAndDescriptions() throws {
        let h1 = headerBlock(type: 0, name: "TESTPROG", length: 100)
        let h2 = headerBlock(type: 3, name: "SCREEN$", length: 6912)
        let d = stdBlock(flag: 0xFF, payload: [UInt8](repeating: 0, count: 6912))
        let t = try XCTUnwrap(openTape(tapFile([h1, h2, d])))
        defer { zx_tape_free(t) }
        XCTAssertEqual(zx_tape_block_count(t), 3)
        XCTAssertEqual(String(cString: zx_tape_block_desc(t, 0)), "Program: TESTPROG")
        XCTAssertEqual(String(cString: zx_tape_block_desc(t, 1)), "Bytes: SCREEN$")
        XCTAssertEqual(String(cString: zx_tape_block_desc(t, 2)), "Data 6912 bytes")
        XCTAssertEqual(String(cString: zx_tape_block_desc(t, 9)), "")
    }

    func testSeekAndRewind() throws {
        let b = (0..<3).map { stdBlock(flag: 0xFF, payload: testPayload(10, seed: UInt32($0))) }
        let t = try XCTUnwrap(openTape(tapFile(b)))
        defer { zx_tape_free(t) }
        zx_tape_seek_block(t, 1)
        XCTAssertEqual(zx_tape_current_block(t), 1)
        XCTAssertEqual(decodeBlocks(pulseWidths(t)), [b[1], b[2]])
        XCTAssertEqual(zx_tape_at_end(t), 1)
        zx_tape_play(t)
        XCTAssertEqual(zx_tape_is_playing(t), 0, "playing at end is a no-op")
        zx_tape_rewind(t)
        XCTAssertEqual(zx_tape_at_end(t), 0)
        XCTAssertEqual(zx_tape_current_block(t), 0)
        XCTAssertEqual(decodeBlocks(pulseWidths(t)), b)
    }

    func testCurrentBlockFollowsPlayback() throws {
        let b = (0..<2).map { stdBlock(flag: 0xFF, payload: testPayload(4, seed: UInt32($0))) }
        let t = try XCTUnwrap(openTape(tapFile(b)))
        defer { zx_tape_free(t) }
        zx_tape_play(t)
        _ = zx_tape_advance(t, 1000)
        XCTAssertEqual(zx_tape_current_block(t), 0)
        let one = expectedStd(b[0]).reduce(0, { $0 + Int($1) }) + 3_500_000
        _ = zx_tape_advance(t, UInt32(one))
        XCTAssertEqual(zx_tape_current_block(t), 1)
    }

    func testAutoDetectAndErrors() {
        var err = [CChar](repeating: 0, count: 128)
        let junk: [UInt8] = []
        XCTAssertNil(junk.withUnsafeBufferPointer { zx_tape_open($0.baseAddress, 0, ZX_TAPE_AUTO, &err, 128) })
        XCTAssertFalse(String(cString: err).isEmpty)
        let bad: [UInt8] = Array("ZXTape!".utf8) + [0, 1, 2]     // bad signature byte
        XCTAssertNil(bad.withUnsafeBufferPointer { zx_tape_open($0.baseAddress, $0.count, ZX_TAPE_TZX, &err, 128) })
        let riff: [UInt8] = Array("RIFF".utf8) + [0, 0, 0, 0] + Array("WAVE".utf8)
        XCTAssertNil(riff.withUnsafeBufferPointer { zx_tape_open($0.baseAddress, $0.count, ZX_TAPE_AUTO, &err, 128) })
        let tzx = TZXBuilder().bytes
        let t = tzx.withUnsafeBufferPointer { zx_tape_open($0.baseAddress, $0.count, ZX_TAPE_AUTO, nil, 0) }
        XCTAssertNotNil(t)
        if let t { XCTAssertEqual(zx_tape_format(t), ZX_TAPE_TZX); zx_tape_free(t) }
    }
}

final class TZXTests: XCTestCase {
    func opened(_ z: TZXBuilder) throws -> Tape { try XCTUnwrap(openTape(z.bytes)) }

    func testStandardBlock() throws {
        let hdr = headerBlock(type: 0, name: "ELITE", length: 1000)
        let dat = stdBlock(flag: 0xFF, payload: testPayload(200))
        var z = TZXBuilder()
        z.std(hdr, pause: 1000)
        z.std(dat, pause: 500)
        let t = try opened(z)
        defer { zx_tape_free(t) }
        XCTAssertEqual(zx_tape_block_count(t), 2)
        XCTAssertEqual(String(cString: zx_tape_block_desc(t, 0)), "Standard: Program: ELITE")
        XCTAssertEqual(String(cString: zx_tape_block_desc(t, 1)), "Standard: data 200 bytes")
        XCTAssertEqual(decodeBlocks(pulseWidths(t)), [hdr, dat])
    }

    func testPauseDurationsFollowBlocks() throws {
        var z = TZXBuilder()
        z.std(stdBlock(flag: 0xFF, payload: [1]), pause: 250)
        let t = try opened(z)
        defer { zx_tape_free(t) }
        let total = expectedStd([0xFF, 1, 0xFE]).reduce(0, { $0 + Int($1) }) + 250 * 3500
        zx_tape_play(t)
        _ = zx_tape_advance(t, UInt32(total))
        XCTAssertEqual(zx_tape_is_playing(t), 1)
        _ = zx_tape_advance(t, 1)
        XCTAssertEqual(zx_tape_is_playing(t), 0)
    }

    func testTurboBlockCustomTimings() throws {
        let data = testPayload(64, seed: 11)
        var z = TZXBuilder()
        z.turbo(pilot: 1000, s1: 300, s2: 400, b0: 400, b1: 800, pilotN: 300, data)
        let t = try opened(z)
        defer { zx_tape_free(t) }
        XCTAssertEqual(String(cString: zx_tape_block_desc(t, 0)), "Turbo data 64 bytes")
        let p = pulseWidths(t)
        XCTAssertEqual(Array(p[0..<300]), [UInt32](repeating: 1000, count: 300))
        XCTAssertEqual(p[300], 300)
        XCTAssertEqual(p[301], 400)
        var params = DecodeParams()
        params.pilot = 900...1100; params.syncMax = 500; params.bitThreshold = 1200; params.pulseMax = 1000
        XCTAssertEqual(decodeBlocks(p, params), [data])
    }

    func testTurboUsedBits() throws {
        var z = TZXBuilder()
        z.turbo(pilot: 2168, s1: 667, s2: 735, b0: 855, b1: 1710, pilotN: 300, used: 3, [0xA5, 0xE0])
        let t = try opened(z)
        defer { zx_tape_free(t) }
        let bits = decodeBits(pulseWidths(t))
        XCTAssertEqual(bits, [[1,0,1,0,0,1,0,1, 1,1,1]])
    }

    func testPureToneAndPulseSequence() throws {
        var z = TZXBuilder()
        z.tone(len: 1234, count: 5)
        z.pulses([111, 222, 333])
        z.pause(2)
        let t = try opened(z)
        defer { zx_tape_free(t) }
        let p = pulseWidths(t)
        XCTAssertEqual(Array(p.prefix(8)), [1234, 1234, 1234, 1234, 1234, 111, 222, 333])
        XCTAssertEqual(String(cString: zx_tape_block_desc(t, 0)), "Pure tone: 5 x 1234 T")
        XCTAssertEqual(String(cString: zx_tape_block_desc(t, 1)), "Pulse sequence: 3 pulses")
        XCTAssertEqual(String(cString: zx_tape_block_desc(t, 2)), "Pause 2 ms")
    }

    func testPureDataBlock() throws {
        let data = testPayload(32, seed: 5)
        var z = TZXBuilder()
        z.tone(len: 2168, count: 400)
        z.pulses([667, 735])
        z.pure(b0: 855, b1: 1710, pause: 10, data)
        let t = try opened(z)
        defer { zx_tape_free(t) }
        XCTAssertEqual(decodeBlocks(pulseWidths(t)), [data])
        XCTAssertEqual(String(cString: zx_tape_block_desc(t, 2)), "Pure data 32 bytes")
    }

    func testDirectRecording() throws {
        var z = TZXBuilder()
        z.direct(ts: 100, used: 6, pause: 2, [0b1110_0011, 0b0111_0000])   // 111 000 11 | 0 1 1 1 0 0
        let t = try opened(z)
        defer { zx_tape_free(t) }
        // levels: 111 000 11 0 111 00 -> runs of 3,3,2,1,3,2 samples
        XCTAssertEqual(Array(pulseWidths(t).prefix(6)), [300, 300, 200, 100, 300, 200])
    }

    func testCSWRunLength() throws {
        var body = le16(2) + le24(35000) + [1] + le32(4)
        body += [5, 10, 0] + le32(300) + [7]
        var z = TZXBuilder()
        z.dword(0x18, body)
        z.pause(2)
        let t = try opened(z)
        defer { zx_tape_free(t) }
        XCTAssertEqual(Array(pulseWidths(t).prefix(4)), [500, 1000, 30000, 700])
    }

    func testCSWZRLEDynamicHuffman() throws {
        let comp = CSWVectors.bytes(CSWVectors.compressedHex)
        let exp = CSWVectors.bytes(CSWVectors.expectedHex).map { UInt32($0) * 100 }
        XCTAssertEqual(exp.count, 600)
        var z = TZXBuilder()
        z.dword(0x18, le16(2) + le24(35000) + [2] + le32(exp.count) + comp)
        z.pause(2)
        let t = try opened(z)
        defer { zx_tape_free(t) }
        let p = pulseWidths(t)
        XCTAssertEqual(Array(p.prefix(exp.count)), exp)
    }

    func testCSWZRLEStoredAndFixed() throws {
        // stored block
        let stored: [UInt8] = [0x78, 0x01, 0x01] + le16(3) + le16(0xFFFC) + [3, 4, 5] + [0, 0, 0, 0]
        // fixed-Huffman block produced by zlib (Z_FIXED) for [5,10,0,0x2c,1,0,0,7,3,3,3,3,3,3]
        let fixed: [UInt8] = [0x78, 0x01, 0x63, 0xe5, 0x62, 0xd0, 0x61, 0x64, 0x60, 0x60, 0x67, 0x06, 0x03, 0x00, 0x03, 0x34, 0x00, 0x56]
        let cases: [([UInt8], [UInt32])] = [
            (stored, [300, 400, 500]),
            (fixed, [500, 1000, 30000, 700, 300, 300, 300, 300, 300, 300]),
        ]
        for (comp, exp) in cases {
            var z = TZXBuilder()
            z.dword(0x18, le16(2) + le24(35000) + [2] + le32(0) + comp)
            z.pause(2)
            let t = try opened(z)
            defer { zx_tape_free(t) }
            XCTAssertEqual(Array(pulseWidths(t).prefix(exp.count)), exp)
        }
    }

    func testGeneralizedData() throws {
        let data = testPayload(48, seed: 9)
        var body = le16(100) + le32(2) + [2, 2] + le32(data.count * 8) + [2, 2]
        // pilot/sync symbols: 0 = pilot pulse, 1 = sync pair
        body += [0] + le16(2168) + le16(0)
        body += [0] + le16(667) + le16(735)
        body += [0] + le16(3223) + [1] + le16(1)          // stream: (sym 0 x 3223), (sym 1 x 1)
        // data symbols: 0 = bit 0, 1 = bit 1
        body += [0] + le16(855) + le16(855)
        body += [0] + le16(1710) + le16(1710)
        var bits = [UInt8](repeating: 0, count: data.count)
        for (i, b) in data.enumerated() { bits[i] = b }
        body += data                                      // 1 bit per symbol, MSB first
        var z = TZXBuilder()
        z.dword(0x19, body)
        let t = try opened(z)
        defer { zx_tape_free(t) }
        XCTAssertEqual(String(cString: zx_tape_block_desc(t, 0)), "Generalized data: 384 symbols")
        XCTAssertEqual(decodeBlocks(pulseWidths(t)), [data])
    }

    func testGeneralizedLevelFlags() throws {
        // symbol with "force high" then 100 T, then "same level" 200 T, "force low" 300 T
        var body = le16(0) + le32(3) + [1, 3] + le32(0) + [0, 0]
        body += [3] + le16(100)
        body += [1] + le16(200)
        body += [2] + le16(300)
        body += [0] + le16(1) + [1] + le16(1) + [2] + le16(1)
        var z = TZXBuilder()
        z.dword(0x19, body)
        let t = try opened(z)
        defer { zx_tape_free(t) }
        zx_tape_play(t)
        _ = zx_tape_advance(t, 1)
        XCTAssertEqual(zx_tape_ear(t), 1)
        _ = zx_tape_advance(t, 100)
        XCTAssertEqual(zx_tape_ear(t), 1)       // "same level" keeps it high
        _ = zx_tape_advance(t, 200)
        XCTAssertEqual(zx_tape_ear(t), 0)       // "force low"
    }

    func testPauseAndStopTheTape() throws {
        var z = TZXBuilder()
        z.tone(len: 1000, count: 3)
        z.pause(0)
        z.tone(len: 2000, count: 3)
        z.pause(2)
        let t = try opened(z)
        defer { zx_tape_free(t) }
        zx_tape_play(t)
        let first = Array(runEdges(t).dropFirst())
        XCTAssertEqual(first, [1000, 1000])           // 3rd edge never happens: tape stops
        XCTAssertEqual(zx_tape_is_playing(t), 0)
        XCTAssertEqual(zx_tape_current_block(t), 2)
        XCTAssertEqual(zx_tape_at_end(t), 0)
        zx_tape_play(t)
        XCTAssertEqual(Array(runEdges(t).dropFirst().prefix(2)), [2000, 2000])
    }

    func testStopIfIn48K() throws {
        var z = TZXBuilder()
        z.tone(len: 1000, count: 2)
        z.dword(0x2A, [])
        z.tone(len: 3000, count: 2)
        z.pause(2)
        let t = try opened(z)
        defer { zx_tape_free(t) }
        zx_tape_play(t)
        _ = runEdges(t)
        XCTAssertEqual(zx_tape_is_playing(t), 0)
        XCTAssertEqual(zx_tape_current_block(t), 2)
        zx_tape_play(t)
        XCTAssertEqual(Array(runEdges(t).dropFirst().prefix(1)), [3000])
    }

    func testSetSignalLevel() throws {
        for lvl in 0...1 {
            var z = TZXBuilder()
            z.dword(0x2B, [UInt8(lvl)])
            z.tone(len: 1000, count: 2)
            z.pause(2)
            let t = try opened(z)
            defer { zx_tape_free(t) }
            zx_tape_play(t)
            _ = zx_tape_advance(t, 1)
            XCTAssertEqual(zx_tape_ear(t), Int32(lvl ^ 1), "first pulse toggles from the forced level")
        }
    }

    func testSimpleLoop() throws {
        var z = TZXBuilder()
        z.add(0x24, le16(3))
        z.tone(len: 1000, count: 4)
        z.add(0x25)
        z.tone(len: 77, count: 1)
        z.pause(2)
        let t = try opened(z)
        defer { zx_tape_free(t) }
        let p = pulseWidths(t)
        XCTAssertEqual(Array(p.prefix(13)), [UInt32](repeating: 1000, count: 12) + [77])
        XCTAssertEqual(String(cString: zx_tape_block_desc(t, 0)), "Loop start x3")
    }

    func testNestedLoops() throws {
        var z = TZXBuilder()
        z.add(0x24, le16(2))
        z.tone(len: 500, count: 10)
        z.add(0x24, le16(3))
        z.tone(len: 700, count: 5)
        z.add(0x25)
        z.add(0x25)
        z.tone(len: 9, count: 1)
        z.pause(2)
        let t = try opened(z)
        defer { zx_tape_free(t) }
        let p = pulseWidths(t)
        var exp = [UInt32]()
        for _ in 0..<2 { exp += [UInt32](repeating: 500, count: 10) + [UInt32](repeating: 700, count: 15) }
        exp.append(9)
        XCTAssertEqual(Array(p.prefix(exp.count)), exp)
    }

    func testJump() throws {
        var y = TZXBuilder()
        y.tone(len: 111, count: 1)
        y.add(0x23, le16(2))             // skip the next block
        y.tone(len: 222, count: 1)
        y.tone(len: 333, count: 1)
        y.pause(2)
        let t = try opened(y)
        defer { zx_tape_free(t) }
        XCTAssertEqual(Array(pulseWidths(t).prefix(2)), [111, 333])
        XCTAssertEqual(String(cString: zx_tape_block_desc(t, 1)), "Jump 2")
    }

    func testCallSequence() throws {
        var z = TZXBuilder()
        z.add(0x26, [2] + le16(3) + le16(5))   // 0: call +3, +5
        z.tone(len: 1111, count: 1)            // 1: A (after the calls)
        z.add(0x23, le16(5))                   // 2: jump to 7
        z.tone(len: 2222, count: 1)            // 3: B
        z.add(0x27)                            // 4: return
        z.tone(len: 3333, count: 1)            // 5: C
        z.add(0x27)                            // 6: return
        z.tone(len: 4444, count: 1)            // 7: D
        z.pause(2)
        let t = try opened(z)
        defer { zx_tape_free(t) }
        XCTAssertEqual(Array(pulseWidths(t).prefix(4)), [2222, 3333, 1111, 4444])
    }

    func testInfoBlocksAreSkippedAndDescribed() throws {
        let dat = stdBlock(flag: 0xFF, payload: testPayload(30, seed: 2))
        var z = TZXBuilder()
        z.add(0x21, [6] + Array("Loader".utf8))
        z.add(0x30, [5] + Array("Hello".utf8))
        z.add(0x31, [5, 3] + Array("Msg".utf8))
        let arch: [UInt8] = [0, 5] + Array("Elite".utf8) + [1, 4] + Array("Acme".utf8)
        z.add(0x32, le16(arch.count + 1) + [2] + arch)
        z.add(0x33, [1, 0, 0, 1])
        z.add(0x35, Array("Custom    ".utf8) + le32(3) + [1, 2, 3])
        z.add(0x34, [UInt8](repeating: 0, count: 8))
        z.add(0x28, le16(3) + [0, 0, 0])
        z.add(0x40, [0] + le24(2) + [9, 9])
        z.add(0x5A, Array("XTape!".utf8) + [0x1A, 1, 20])
        z.dword(0x77, [1, 2, 3, 4, 5])          // unknown block with DWORD length
        z.dword(0x16, [9, 9, 9])                // deprecated C64 ROM block
        z.add(0x22)
        z.std(dat, pause: 5)
        let t = try opened(z)
        defer { zx_tape_free(t) }
        XCTAssertEqual(zx_tape_block_count(t), 14)
        let d = (0..<14).map { String(cString: zx_tape_block_desc(t, Int32($0))) }
        XCTAssertEqual(d[0], "Group: Loader")
        XCTAssertEqual(d[1], "Text: Hello")
        XCTAssertEqual(d[2], "Message: Msg")
        XCTAssertEqual(d[3], "Archive info: Elite")
        XCTAssertEqual(d[4], "Hardware type")
        XCTAssertEqual(d[5], "Custom info: Custom")
        XCTAssertEqual(d[9], "Glue block")
        XCTAssertTrue(d[10].hasPrefix("Unknown block 0x77"))
        XCTAssertEqual(d[12], "Group end")
        XCTAssertEqual(d[13], "Standard: data 30 bytes")
        XCTAssertEqual(decodeBlocks(pulseWidths(t)), [dat])
    }

    func testTruncatedDataBlockStillPlays() throws {
        var z = TZXBuilder()
        let dat = stdBlock(flag: 0xFF, payload: testPayload(100))
        z.std(dat)
        z.bytes.removeLast(60)
        let t = try opened(z)
        defer { zx_tape_free(t) }
        XCTAssertEqual(zx_tape_block_count(t), 1)
        let p = pulseWidths(t)
        XCTAssertGreaterThan(p.count, 3223 + 2 + 16 * 30)
    }

    func testTAPVsTZXSameWaveform() throws {
        let hdr = headerBlock(type: 0, name: "X", length: 10)
        let dat = stdBlock(flag: 0xFF, payload: testPayload(40, seed: 4))
        var z = TZXBuilder()
        z.std(hdr); z.std(dat)
        let a = try XCTUnwrap(openTape(tapFile([hdr, dat]))), b = try opened(z)
        defer { zx_tape_free(a); zx_tape_free(b) }
        XCTAssertEqual(pulseWidths(a), pulseWidths(b))
    }

    func testFuzzDoesNotCrashOrHang() throws {
        var seed: UInt32 = 42
        func rnd() -> UInt32 { seed = seed &* 1664525 &+ 1013904223; return seed >> 8 }
        let ids: [UInt8] = [0x10, 0x11, 0x12, 0x13, 0x14, 0x15, 0x18, 0x19, 0x20, 0x21, 0x23, 0x24, 0x25, 0x26,
                            0x27, 0x28, 0x2A, 0x2B, 0x30, 0x31, 0x32, 0x33, 0x35, 0x77]
        for _ in 0..<300 {
            var z = TZXBuilder()
            for _ in 0..<(1 + rnd() % 6) {
                z.bytes.append(ids[Int(rnd()) % ids.count])
                for _ in 0..<(rnd() % 40) { z.bytes.append(UInt8(truncatingIfNeeded: rnd() % 5 == 0 ? rnd() : rnd() % 3)) }
            }
            var err = [CChar](repeating: 0, count: 64)
            guard let t = z.bytes.withUnsafeBufferPointer({ zx_tape_open($0.baseAddress, $0.count, ZX_TAPE_TZX, &err, 64) }) else { continue }
            zx_tape_play(t)
            var el: UInt32 = 0
            var n = 0
            while n < 2000, zx_tape_next_edge(t, 50_000_000, &el) != 0 { n += 1 }
            var p: UnsafePointer<UInt8>?
            var len = 0
            _ = zx_tape_take_data_block(t, &p, &len)
            zx_tape_rewind(t)
            zx_tape_free(t)
        }
    }
}

final class TakeDataBlockTests: XCTestCase {
    func testTAPBlocks() throws {
        let b = (0..<2).map { stdBlock(flag: $0 == 0 ? 0 : 0xFF, payload: testPayload(20, seed: UInt32($0))) }
        let t = try XCTUnwrap(openTape(tapFile(b)))
        defer { zx_tape_free(t) }
        for i in 0..<2 {
            var p: UnsafePointer<UInt8>?
            var n = 0
            XCTAssertEqual(zx_tape_take_data_block(t, &p, &n), 1)
            XCTAssertEqual(Array(UnsafeBufferPointer(start: p, count: n)), b[i])
            XCTAssertEqual(Int(zx_tape_current_block(t)), min(i + 1, 1))
        }
        var p: UnsafePointer<UInt8>?
        var n = 0
        XCTAssertEqual(zx_tape_take_data_block(t, &p, &n), 0)
        XCTAssertEqual(zx_tape_at_end(t), 1)
    }

    func testTZXStandardTurboAndMeta() throws {
        let std1 = stdBlock(flag: 0xFF, payload: [1, 2, 3])
        let std2 = stdBlock(flag: 0xFF, payload: [4, 5])
        let std3 = stdBlock(flag: 0, payload: [6])
        var z = TZXBuilder()
        z.add(0x30, [2] + Array("hi".utf8))                                  // 0
        z.std(std1)                                                          // 1
        z.turbo(pilot: 1000, s1: 300, s2: 400, b0: 400, b1: 800, pilotN: 100, [9, 9]) // 2
        z.turbo(pilot: 2168, s1: 667, s2: 735, b0: 855, b1: 1710, pilotN: 100, std2)   // 3
        z.pause(500)                                                         // 4
        z.add(0x24, le16(2))                                                 // 5
        z.std(std3)                                                          // 6
        z.add(0x25)                                                          // 7
        let t = try XCTUnwrap(openTape(z.bytes))
        defer { zx_tape_free(t) }
        func take() -> [UInt8]? {
            var p: UnsafePointer<UInt8>?
            var n = 0
            return zx_tape_take_data_block(t, &p, &n) == 1 ? Array(UnsafeBufferPointer(start: p, count: n)) : nil
        }
        XCTAssertEqual(take(), std1)
        XCTAssertNil(take(), "turbo block with custom timings cannot be trapped")
        XCTAssertEqual(zx_tape_current_block(t), 2)
        zx_tape_seek_block(t, 3)
        XCTAssertEqual(take(), std2)
        XCTAssertEqual(take(), std3)         // pause skipped, loop start passes
        XCTAssertEqual(take(), std3)         // loop repeats
        XCTAssertNil(take())
    }

    func testNotAvailableMidBlockOrWAV() throws {
        let b = stdBlock(flag: 0xFF, payload: testPayload(20))
        let t = try XCTUnwrap(openTape(tapFile([b, b])))
        defer { zx_tape_free(t) }
        zx_tape_play(t)
        _ = zx_tape_advance(t, 20_000)
        var p: UnsafePointer<UInt8>?
        var n = 0
        XCTAssertEqual(zx_tape_take_data_block(t, &p, &n), 0)
        // advance into the pause of block 0: then the next block is available
        let total = expectedStd(b).reduce(0, { $0 + Int($1) })
        _ = zx_tape_advance(t, UInt32(total - 20_000 + 100_000))
        XCTAssertEqual(zx_tape_take_data_block(t, &p, &n), 1)
        XCTAssertEqual(Array(UnsafeBufferPointer(start: p, count: n)), b)
        XCTAssertEqual(zx_tape_current_block(t), 1)

        let wav = renderWav(try XCTUnwrap(openTape(tapFile([b]))), WavOptions())
        let w = try XCTUnwrap(openTape(wav))
        defer { zx_tape_free(w) }
        XCTAssertEqual(zx_tape_take_data_block(w, &p, &n), 0)
    }
}

