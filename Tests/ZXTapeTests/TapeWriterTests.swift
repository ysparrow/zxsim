import XCTest
import ZXTape

func cstr(_ a: [CChar]) -> String { String(decoding: a.prefix { $0 != 0 }.map { UInt8(bitPattern: $0) }, as: UTF8.self) }

/// Wrapper that owns a ZXTapeWriter.
final class Writer {
    let w: OpaquePointer
    init() { w = zx_tapew_create()! }
    deinit { zx_tapew_free(w) }

    @discardableResult
    func data(_ b: [UInt8], pause: Int = 1000) -> Bool {
        b.withUnsafeBufferPointer { zx_tapew_append_data(w, $0.baseAddress, b.count, UInt32(pause)) } != 0
    }
    func pulses(_ p: [UInt32], pause: Int = 1000) -> Bool {
        p.withUnsafeBufferPointer { zx_tapew_append_pulses(w, $0.baseAddress, p.count, UInt32(pause)) } != 0
    }
    /// 1 = stored as standard block, 2 = as pulses, 0 = error
    func recording(_ p: [UInt32], pause: Int = 1000) -> Int {
        Int(p.withUnsafeBufferPointer { zx_tapew_append_recording(w, $0.baseAddress, p.count, UInt32(pause)) })
    }
    var count: Int { Int(zx_tapew_block_count(w)) }
    func desc(_ i: Int) -> String { String(cString: zx_tapew_block_desc(w, Int32(i))) }
    func export(_ fmt: ZXTapeFormat) -> (bytes: [UInt8], err: String) {
        var err = [CChar](repeating: 0, count: 256)
        let need = zx_tapew_serialize(w, fmt, nil, 0, &err, 256)
        if need == 0 { return ([], cstr(err)) }
        var buf = [UInt8](repeating: 0, count: need)
        let got = zx_tapew_serialize(w, fmt, &buf, need, &err, 256)
        XCTAssertEqual(got, need)
        return (buf, "")
    }
    func tape() -> Tape? {
        var err = [CChar](repeating: 0, count: 256)
        let t = zx_tapew_to_tape(w, &err, 256)
        if t == nil { XCTFail("to_tape: \(cstr(err))") }
        return t
    }
}

final class TapeWriterTests: XCTestCase {
    let hdr = headerBlock(type: 3, name: "code", length: 100, p1: 32768, p2: 32768)
    let body = stdBlock(flag: 0xFF, payload: testPayload(100, seed: 7))

    func testStandardBlocksExportAsTapAndTzx() throws {
        let w = Writer()
        XCTAssertTrue(w.data(hdr)); XCTAssertTrue(w.data(body))
        XCTAssertEqual(w.count, 2)
        XCTAssertEqual(w.desc(0), "Standard: Bytes: code")
        XCTAssertEqual(w.desc(1), "Standard: data 100 bytes")
        XCTAssertEqual(zx_tapew_is_tap_compatible(w.w), 1)

        let tap = w.export(ZX_TAPE_TAP)
        XCTAssertEqual(tap.bytes, tapFile([hdr, body]))

        let tzx = w.export(ZX_TAPE_TZX)
        XCTAssertEqual(Array(tzx.bytes.prefix(10)), Array("ZXTape!".utf8) + [0x1A, 1, 20])
        var expect = TZXBuilder(); expect.std(hdr); expect.std(body)
        XCTAssertEqual(tzx.bytes, expect.bytes)

        // the tape handed back plays exactly like the TAP of the same blocks
        let a = try XCTUnwrap(openTape(tap.bytes)); defer { zx_tape_free(a) }
        let b = try XCTUnwrap(w.tape()); defer { zx_tape_free(b) }
        XCTAssertEqual(zx_tape_block_count(b), 2)
        XCTAssertEqual(pulseWidths(a), pulseWidths(b))
    }

    func testSizeQueryAndShortBuffer() {
        let w = Writer(); w.data(hdr)
        var err = [CChar](repeating: 0, count: 64)
        let need = zx_tapew_serialize(w.w, ZX_TAPE_TAP, nil, 0, &err, 64)
        XCTAssertEqual(need, hdr.count + 2)
        var small = [UInt8](repeating: 0xEE, count: need - 1)
        XCTAssertEqual(zx_tapew_serialize(w.w, ZX_TAPE_TAP, &small, small.count, &err, 64), need)
        XCTAssertEqual(Set(small), [0xEE], "nothing is written when the buffer is too small")
    }

    func testEmptyTapeAndClear() {
        let w = Writer()
        XCTAssertEqual(w.export(ZX_TAPE_TAP).bytes.count, 0)
        XCTAssertTrue(w.export(ZX_TAPE_TZX).err.contains("nothing"))
        w.data(hdr)
        XCTAssertEqual(w.count, 1)
        zx_tapew_clear(w.w)
        XCTAssertEqual(w.count, 0)
        XCTAssertEqual(w.export(ZX_TAPE_TZX).bytes.count, 0)
        w.data(body)                      // usable again after clear
        XCTAssertEqual(w.export(ZX_TAPE_TAP).bytes, tapFile([body]))
    }

    func testPauseCanBeChangedAfterwards() throws {
        let w = Writer(); w.data(hdr, pause: 1000)
        XCTAssertEqual(zx_tapew_set_last_pause(w.w, 2500), 1)
        var expect = TZXBuilder(); expect.std(hdr, pause: 2500)
        XCTAssertEqual(w.export(ZX_TAPE_TZX).bytes, expect.bytes)
        XCTAssertTrue(w.pulses([1000, 2000, 3000], pause: 400))
        XCTAssertEqual(zx_tapew_set_last_pause(w.w, 777), 1)
        let t = try XCTUnwrap(w.tape()); defer { zx_tape_free(t) }
        // blocks: std, pulse sequence (0x13), pause (0x20)
        XCTAssertEqual(String(cString: zx_tape_block_desc(t, 2)), "Pause 777 ms")
    }

    // MARK: detection of standard blocks

    private func jitter(_ p: [UInt32], pct: Double, seed: UInt64) -> [UInt32] {
        var s = seed
        return p.map { v in
            s = s &* 6364136223846793005 &+ 1442695040888963407
            let r = Double(s >> 33) / Double(1 << 31) * 2 - 1
            return UInt32(Double(v) * (1 + r * pct))
        }
    }

    func testDetectsStandardRecordings() {
        let pulses = expectedStd(hdr)
        let variants: [(String, [UInt32])] = [
            ("exact", pulses),
            ("closing pulse after the data (level change after the block)", pulses + [945]),
            ("last half-pulse has no closing edge", Array(pulses.dropLast())),
            ("first pilot pulse not seen", Array(pulses.dropFirst())),
            ("+-8% jitter", jitter(pulses, pct: 0.08, seed: 3)),
            ("short pilot", Array(pulses.dropFirst(7000))),
        ]
        for (name, p) in variants {
            let w = Writer()
            XCTAssertEqual(w.recording(p), 1, name)
            XCTAssertEqual(w.export(ZX_TAPE_TAP).bytes, tapFile([hdr]), name)
        }
        // a data block as well, with a long payload
        let big = stdBlock(flag: 0xFF, payload: testPayload(5000, seed: 9))
        let w = Writer()
        XCTAssertEqual(w.recording(expectedStd(big) + [900]), 1)
        XCTAssertEqual(w.export(ZX_TAPE_TAP).bytes, tapFile([big]))
    }

    func testNonStandardRecordingKeptAsExactPulses() throws {
        // a turbo block: short pilot of 1000 T, bits of 400 / 800 T
        var p = [UInt32](repeating: 1000, count: 1500) + [350, 380]
        for byte in testPayload(200, seed: 5) + [0] {
            for b in (0..<8).reversed() { let v: UInt32 = (byte >> UInt8(b)) & 1 == 1 ? 800 : 400; p += [v, v] }
        }
        let w = Writer()
        XCTAssertEqual(w.recording(p, pause: 300), 2)
        XCTAssertEqual(zx_tapew_is_tap_compatible(w.w), 0)
        XCTAssertTrue(w.desc(0).hasPrefix("Non-standard: \(p.count) pulses"), w.desc(0))
        let tap = w.export(ZX_TAPE_TAP)
        XCTAssertEqual(tap.bytes.count, 0)
        XCTAssertTrue(tap.err.contains(".tzx"), tap.err)
        let tzx = w.export(ZX_TAPE_TZX).bytes
        let t = try XCTUnwrap(openTape(tzx)); defer { zx_tape_free(t) }
        XCTAssertEqual(Array(pulseWidths(t).prefix(p.count)), p, "the pulses play back exactly")
    }

    func testIrregularPulsesAndRuns() throws {
        // runs of equal pulses become pure tones, the rest sequences of at most 255 pulses
        var p: [UInt32] = []
        for i in 0..<700 { p.append(UInt32(500 + (i * 37) % 900)) }
        p += [Int](repeating: 1234, count: 300).map { UInt32($0) }
        p += [10, 20, 30]
        let w = Writer()
        XCTAssertTrue(w.pulses(p))
        XCTAssertEqual(w.count, 1)
        let t = try XCTUnwrap(w.tape()); defer { zx_tape_free(t) }
        XCTAssertGreaterThan(zx_tape_block_count(t), 3)
        XCTAssertEqual(Array(pulseWidths(t).prefix(p.count)), p)
    }

    func testLongPulsesBecomeDirectRecording() throws {
        let p: [UInt32] = [2000, 90000, 855, 855, 70000, 1710, 123456, 700]
        let w = Writer()
        XCTAssertTrue(w.pulses(p))
        XCTAssertTrue(w.desc(0).hasPrefix("Non-standard (direct recording)"), w.desc(0))
        let t = try XCTUnwrap(w.tape()); defer { zx_tape_free(t) }
        XCTAssertEqual(String(cString: zx_tape_block_desc(t, 0)).prefix(16), "Direct recording")
        let got = pulseWidths(t).prefix(p.count)
        for (a, b) in zip(got, p) { XCTAssertLessThanOrEqual(abs(Int(a) - Int(b)), 41, "\(a) vs \(b)") }
    }

    func testBlocksOver64KUseTurboBlockAndCannotBeTap() throws {
        let big = stdBlock(flag: 0xFF, payload: testPayload(65535, seed: 2))   // 65537 bytes
        let w = Writer()
        XCTAssertTrue(w.data(big))
        let tap = w.export(ZX_TAPE_TAP)
        XCTAssertEqual(tap.bytes.count, 0)
        XCTAssertFalse(tap.err.isEmpty)
        let tzx = w.export(ZX_TAPE_TZX).bytes
        XCTAssertEqual(tzx[10], 0x11)
        let t = try XCTUnwrap(openTape(tzx)); defer { zx_tape_free(t) }
        var data: UnsafePointer<UInt8>?; var len = 0
        XCTAssertEqual(zx_tape_take_data_block(t, &data, &len), 1, "ROM-timed, so it fast-loads")
        XCTAssertEqual(len, big.count)
        XCTAssertEqual(Array(UnsafeBufferPointer(start: data, count: len)), big)
    }
}
