import XCTest
import ZXTape

final class WavTests: XCTestCase {
    /// Two data blocks: 2 x ~2 s of tape.
    func makeTape() throws -> (tap: [UInt8], blocks: [[UInt8]]) {
        let b = [stdBlock(flag: 0xFF, payload: testPayload(60, seed: 21)),
                 stdBlock(flag: 0xFF, payload: testPayload(45, seed: 22))]
        return (tapFile(b), b)
    }

    func roundTrip(_ o: WavOptions, hysteresis: Float? = nil,
                   file: StaticString = #filePath, line: UInt = #line) throws {
        let (tap, blocks) = try makeTape()
        let src = try XCTUnwrap(openTape(tap, ZX_TAPE_TAP, file: file, line: line))
        let wav = renderWav(src, o)
        zx_tape_free(src)
        let t = try XCTUnwrap(openTape(wav, ZX_TAPE_AUTO, file: file, line: line))
        defer { zx_tape_free(t) }
        XCTAssertEqual(zx_tape_format(t), ZX_TAPE_WAV, file: file, line: line)
        XCTAssertEqual(zx_tape_block_count(t), 1, file: file, line: line)
        if let h = hysteresis { zx_tape_set_wav_hysteresis(t, h) }
        let iv = pulseWidths(t)
        XCTAssertEqual(decodeBlocks(iv), blocks, "rate \(o.rate) bits \(o.bits) ch \(o.channels)", file: file, line: line)
        XCTAssertEqual(zx_tape_at_end(t), 1, file: file, line: line)
    }

    func testClean44k16() throws { try roundTrip(WavOptions()) }

    func testNoiseAndDCOffset() throws {
        var o = WavOptions()
        o.noise = 0.03; o.dc = 0.2
        try roundTrip(o)
    }

    func testEightBitStereo48k() throws {
        var o = WavOptions()
        o.rate = 48000; o.bits = 8; o.channels = 2; o.noise = 0.02; o.dc = -0.1
        try roundTrip(o)
    }

    func testLowRate22k() throws {
        var o = WavOptions()
        o.rate = 22050; o.noise = 0.02
        try roundTrip(o)
    }

    func test24BitAnd32BitInt() throws {
        var o = WavOptions()
        o.bits = 24; o.noise = 0.01
        try roundTrip(o)
        o.bits = 32; o.rate = 96000
        try roundTrip(o)
    }

    func testFloat32StereoLowpassed() throws {
        var o = WavOptions()
        o.float = true; o.bits = 32; o.channels = 2; o.lowpassHz = 5000; o.noise = 0.02; o.dc = 0.05
        try roundTrip(o)
    }

    func testInvertedPolarityAndQuietSignal() throws {
        var o = WavOptions()
        o.invert = true; o.amp = 0.08; o.noise = 0.004
        try roundTrip(o)
    }

    func testCustomHysteresis() throws {
        var o = WavOptions()
        o.noise = 0.03
        try roundTrip(o, hysteresis: 0.3)
    }

    func testPilotPulseAccuracy() throws {
        let src = try XCTUnwrap(openTape(tapFile([stdBlock(flag: 0xFF, payload: [1, 2, 3, 4])])))
        var o = WavOptions()
        o.noise = 0.02; o.dc = 0.1
        let wav = renderWav(src, o)
        zx_tape_free(src)
        let t = try XCTUnwrap(openTape(wav))
        defer { zx_tape_free(t) }
        let p = pulseWidths(t)
        // find the pilot (long run of ~2168 pulses)
        let pilot = p.filter { (1900...2400).contains($0) }
        XCTAssertGreaterThan(pilot.count, 3000)
        let mean = Double(pilot.reduce(0) { $0 + Int($1) }) / Double(pilot.count)
        XCTAssertEqual(mean, 2168, accuracy: 6, "average pilot pulse must not drift")
        // long-term drift: first 100 vs last 100 pilot pulses
        let first = Double(pilot.prefix(100).reduce(0) { $0 + Int($1) }) / 100
        let last = Double(pilot.suffix(100).reduce(0) { $0 + Int($1) }) / 100
        XCTAssertEqual(first, last, accuracy: 60)
    }

    func testTotalDurationMatchesTape() throws {
        // the sum of decoded pulses must equal the sampled length (no accumulating rounding error)
        let blk = stdBlock(flag: 0xFF, payload: testPayload(20))
        let src = try XCTUnwrap(openTape(tapFile([blk])))
        var o = WavOptions()
        o.noise = 0.01
        let wav = renderWav(src, o)
        zx_tape_free(src)
        let t = try XCTUnwrap(openTape(wav))
        defer { zx_tape_free(t) }
        zx_tape_play(t)
        let expected = (wav.count - 44) / 2
        let totalT = Double(expected) * 3_500_000 / 44100
        var total = 0.0
        var steps = 0
        while zx_tape_is_playing(t) != 0 {
            _ = zx_tape_advance(t, 35_000)
            total += 35_000
            steps += 1
        }
        XCTAssertEqual(total, totalT, accuracy: 35_000 + 100)
    }

    func testRewindRestartsDecoding() throws {
        let (tap, blocks) = try makeTape()
        let src = try XCTUnwrap(openTape(tap))
        let wav = renderWav(src, WavOptions())
        zx_tape_free(src)
        let t = try XCTUnwrap(openTape(wav))
        defer { zx_tape_free(t) }
        let a = pulseWidths(t)
        zx_tape_rewind(t)
        XCTAssertEqual(zx_tape_at_end(t), 0)
        XCTAssertEqual(pulseWidths(t), a)
        XCTAssertEqual(decodeBlocks(a), blocks)
    }

    func testPollingLoaderFromWav() throws {
        let (tap, blocks) = try makeTape()
        let src = try XCTUnwrap(openTape(tap))
        var o = WavOptions()
        o.noise = 0.02; o.dc = 0.1
        let wav = renderWav(src, o)
        zx_tape_free(src)
        let t = try XCTUnwrap(openTape(wav))
        defer { zx_tape_free(t) }
        XCTAssertEqual(decodeBlocks(pollIntervals(t, step: 59)), blocks)
    }

    func testDescriptionAndErrors() throws {
        let src = try XCTUnwrap(openTape(tapFile([stdBlock(flag: 0xFF, payload: [1])])))
        let wav = renderWav(src, WavOptions())
        zx_tape_free(src)
        let t = try XCTUnwrap(openTape(wav))
        defer { zx_tape_free(t) }
        let d = String(cString: zx_tape_block_desc(t, 0))
        XCTAssertTrue(d.hasPrefix("WAV: 44100 Hz, 16-bit, mono"), d)

        // unsupported encoding (ADPCM tag 2)
        var bad = wav
        bad[20] = 2
        var err = [CChar](repeating: 0, count: 128)
        XCTAssertNil(bad.withUnsafeBufferPointer { zx_tape_open($0.baseAddress, $0.count, ZX_TAPE_AUTO, &err, 128) })
        XCTAssertTrue(String(cString: err).contains("unsupported"))
        // truncated data chunk still opens (size field is larger than the file)
        let short = Array(wav.prefix(wav.count / 2))
        let t2 = try XCTUnwrap(openTape(short))
        zx_tape_free(t2)
    }

    func testFuzzWavDoesNotCrash() throws {
        var seed: UInt32 = 7
        func rnd() -> UInt8 { seed = seed &* 1664525 &+ 1013904223; return UInt8(truncatingIfNeeded: seed >> 24) }
        for bits in [8, 16, 24, 32] {
            var o = WavOptions()
            o.bits = bits; o.channels = 2
            let pcm = (0..<5000).map { _ in Float(Int(rnd()) - 128) / 128 }
            var w = encodeWav(pcm, o)
            for _ in 0..<5 { w[44 + Int(rnd()) % (w.count - 44)] = rnd() }
            let t = try XCTUnwrap(openTape(w))
            zx_tape_play(t)
            _ = runEdges(t, limit: 100_000)
            zx_tape_free(t)
        }
    }
}
