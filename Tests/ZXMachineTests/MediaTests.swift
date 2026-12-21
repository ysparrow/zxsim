import XCTest
import ZXMachine

private func wavFile(_ samples: [Float], rate: Int) -> [UInt8] {
    var d = [UInt8]()
    func u32(_ v: Int) { for i in 0..<4 { d.append(UInt8((v >> (8 * i)) & 255)) } }
    func u16(_ v: Int) { for i in 0..<2 { d.append(UInt8((v >> (8 * i)) & 255)) } }
    d += Array("RIFF".utf8); u32(36 + samples.count * 2); d += Array("WAVEfmt ".utf8)
    u32(16); u16(1); u16(1); u32(rate); u32(rate * 2); u16(2); u16(16)
    d += Array("data".utf8); u32(samples.count * 2)
    for s in samples { u16(Int(Int16(max(-1, min(1, s)) * 30000)) & 0xFFFF) }
    return d
}

final class TapeLoadingTests: XCTestCase {
    let payload: [UInt8] = (0..<150).map { UInt8(truncatingIfNeeded: $0 &* 37 &+ 11) }

    func loadCodeTap(_ tap: [UInt8], fast: Bool, frames: Int, name: String = "t.tap") throws -> Spec {
        let s = try Spec()
        zx_machine_set_fast_load(s.m, fast ? 1 : 0)
        s.run(100)
        XCTAssertTrue(s.load(tap, name).0)
        s.type("J \"\" CAPS+SYMBOL I ENTER")
        s.run(frames)
        return s
    }

    func testFastLoadCodeBlock() throws {
        let s = try loadCodeTap(makeCodeTap(name: "test", start: 40000, payload), fast: true, frames: 250)
        XCTAssertEqual(s.bytes(40000, payload.count), payload)
        XCTAssertTrue(s.screenContains("0 OK"), s.screenText().joined(separator: "\n"))
        // the whole load took far less than a real-time load (no pilot tone played)
        XCTAssertEqual(zx_tape_is_playing(zx_machine_tape(s.m)), 0)
        XCTAssertEqual(zx_tape_at_end(zx_machine_tape(s.m)), 1)
    }

    func testFastLoadChecksumErrorReportsTapeLoadingError() throws {
        var tap = makeCodeTap(name: "test", start: 40000, payload)
        tap[tap.count - 1] ^= 0x55      // corrupt the data block checksum
        let s = try loadCodeTap(tap, fast: true, frames: 250)
        XCTAssertTrue(s.screenContains("R Tape loading error"), s.screenText().joined(separator: "\n"))
    }

    func testRealTimeLoadWithAutoTape() throws {
        let s = try loadCodeTap(makeCodeTap(name: "test", start: 40000, payload), fast: false, frames: 900)
        XCTAssertEqual(s.bytes(40000, payload.count), payload)
        XCTAssertTrue(s.screenContains("0 OK"), s.screenText().joined(separator: "\n"))
    }

    func testRealTimeLoadWithoutAutoTapeNeedsPlay() throws {
        let s = try Spec()
        zx_machine_set_fast_load(s.m, 0); zx_machine_set_auto_tape(s.m, 0)
        s.run(100)
        XCTAssertTrue(s.load(makeCodeTap(name: "test", start: 40000, payload), "t.tap").0)
        s.type("J \"\" CAPS+SYMBOL I ENTER")
        s.run(300)
        XCTAssertEqual(zx_tape_is_playing(zx_machine_tape(s.m)), 0)
        XCTAssertNotEqual(s.bytes(40000, 10), Array(payload.prefix(10)))
        zx_tape_play(zx_machine_tape(s.m))
        s.run(900)
        XCTAssertEqual(s.bytes(40000, payload.count), payload)
    }

    func testBorderStripesDuringRealTimeLoad() throws {
        let s = try Spec()
        zx_machine_set_fast_load(s.m, 0)
        s.run(100)
        XCTAssertTrue(s.load(makeCodeTap(name: "test", start: 40000, payload), "t.tap").0)
        s.type("J \"\" CAPS+SYMBOL I ENTER")
        s.run(200)
        // pilot tone: alternating red / cyan stripes down the border
        var colours = Set<UInt8>()
        for y in 0..<48 { colours.insert(s.px(10, y)) }
        XCTAssertTrue(colours.isSuperset(of: [2, 5]), "\(colours)")
        var changes = 0
        for y in 1..<48 where s.px(10, y) != s.px(10, y - 1) { changes += 1 }
        XCTAssertGreaterThanOrEqual(changes, 4)
    }

    func testWavFromRecordedTapeSound() throws {
        // Record the audio of a real-time load with the tape sound on, then load it as a WAV.
        let a = try Spec()
        zx_machine_set_fast_load(a.m, 0)
        zx_machine_set_tape_sound(a.m, 1)
        a.recordAudio = true
        a.run(100)
        XCTAssertTrue(a.load(makeCodeTap(name: "test", start: 40000, payload), "t.tap").0)
        a.type("J \"\" CAPS+SYMBOL I ENTER")
        a.run(900)
        XCTAssertEqual(a.bytes(40000, payload.count), payload)
        let wav = wavFile(a.audio, rate: 48000)

        let b = try Spec()
        zx_machine_set_fast_load(b.m, 0)
        b.run(100)
        let r = b.load(wav, "recorded.WAV")
        XCTAssertTrue(r.0, r.1)
        XCTAssertEqual(zx_tape_format(zx_machine_tape(b.m)), ZX_TAPE_WAV)
        b.type("J \"\" CAPS+SYMBOL I ENTER")
        b.run(1000)
        XCTAssertEqual(b.bytes(40000, payload.count), payload)
    }

    func testTapeSoundOffByDefaultIsSilentDuringLoad() throws {
        let s = try Spec()
        zx_machine_set_fast_load(s.m, 0)
        s.recordAudio = true
        s.run(100)
        XCTAssertTrue(s.load(makeCodeTap(name: "test", start: 40000, payload), "t.tap").0)
        s.type("J \"\" CAPS+SYMBOL I ENTER")
        s.run(300)
        XCTAssertLessThan(s.audio.suffix(20000).map { abs($0) }.max() ?? 0, 0.01)
    }
}

final class ZipTests: XCTestCase {
    func data(_ b64: String) -> [UInt8] { [UInt8](Data(base64Encoded: b64)!) }

    func testDeflatedZipWithTap() throws {
        let s = try Spec()
        let r = s.load(data(fixtureDeflateZip), "Demo.TAP.ZIP")
        XCTAssertTrue(r.0, r.1)
        let t = zx_machine_tape(s.m)
        XCTAssertNotNil(t)
        XCTAssertEqual(zx_tape_block_count(t), 4)
        XCTAssertEqual(zx_tape_format(t), ZX_TAPE_TAP)
    }

    func testStoredZipPicksBestType() throws {
        let s = try Spec()
        let r = s.load(data(fixtureStoredZip), "x.zip")
        XCTAssertTrue(r.0, "tap is preferred over the (invalid) sna: \(r.1)")
        XCTAssertNotNil(zx_machine_tape(s.m))
    }

    func testZipWithoutMediaAndGarbage() throws {
        let s = try Spec()
        let r = s.load(data(fixtureNoMediaZip), "x.zip")
        XCTAssertFalse(r.0)
        XCTAssertTrue(r.1.contains("No supported file"), r.1)
        let g = s.load([UInt8](repeating: 7, count: 100), "x.zip")
        XCTAssertFalse(g.0)
        XCTAssertTrue(g.1.contains("ZIP"), g.1)
        XCTAssertFalse(s.load([1, 2, 3], "x.xyz").0)
    }

    func testZippedTapeLoadsAndRuns() throws {
        let s = try Spec()
        s.run(100)
        XCTAssertTrue(s.load(data(fixtureDeflateZip), "demo.tap.zip").0)
        s.type("J \"\" ENTER")
        s.run(500)
        XCTAssertTrue(s.screenContains("COLOR MESH 256B"), s.screenText().joined(separator: "\n"))
    }

    func testAutoLoadTypesLoadOnTapeOpen() throws {
        let s = try Spec()
        s.run(100)
        zx_machine_set_auto_load(s.m, 1)
        // Opening the tape resets the machine and types LOAD "" by itself.
        XCTAssertTrue(s.load(data(fixtureDeflateZip), "demo.tap.zip").0)
        s.run(500)
        XCTAssertTrue(s.screenContains("COLOR MESH 256B"), s.screenText().joined(separator: "\n"))
    }

    func testAutoLoadOffOnlyInsertsTape() throws {
        let s = try Spec()
        s.run(100)
        XCTAssertTrue(s.load(data(fixtureDeflateZip), "demo.tap.zip").0)
        s.run(300)
        XCTAssertTrue(s.screenContains("1982 Sinclair Research Ltd"), s.screenText().joined(separator: "\n"))
        XCTAssertFalse(s.screenContains("COLOR MESH 256B"))
    }

    func testGamesFolderZipsIfPresent() throws {
        let path = repoFile("games/Exolon.tap.zip")
        try XCTSkipUnless(FileManager.default.fileExists(atPath: path.path), "games/ not present")
        let s = try Spec()
        s.run(100)
        XCTAssertTrue(try s.loadFile("games/Exolon.tap.zip").0)
        s.type("J \"\" ENTER")
        s.run(900)
        XCTAssertGreaterThan(Set((0..<6144).map { s.peek(0x4000 + $0) }).count, 20, "the loading screen is on display")
        let t = try Spec()
        let r = try t.loadFile("games/Exolon(ErbeSoftwareS.A.).tzx.zip")
        XCTAssertTrue(r.0, r.1)
        XCTAssertEqual(zx_tape_format(zx_machine_tape(t.m)), ZX_TAPE_TZX)
    }
}

final class MachineTimingSuiteTests: XCTestCase {
    /// The 48K timing test suite (real-hardware reference results): instruction timing
    /// uncontended and contended, I/O contention and floating bus groups.
    func testTimingSuite48K() throws {
        let s = try Spec()   // Kempston off: the suite expects a bare 48K
        XCTAssertTrue(try s.loadFile("testdata/tests/timing_tests_48k_v1.0.z80").0)
        s.type("ENTER", after: 250)
        var results = Set<String>()
        var finished = false
        var frames = 0
        while frames < 9000 && !finished {
            s.run(8); frames += 8
            for l in s.screenText() {
                if l.hasPrefix("R=") && (l.contains("Pass") || l.contains("Fail")) {
                    results.insert(l.trimmingCharacters(in: .whitespaces))
                }
                if l.contains("Press any Key") { finished = true }
            }
        }
        XCTAssertTrue(finished, "suite did not complete")
        let failed = results.filter { $0.contains("Fail") }
        XCTAssertTrue(failed.isEmpty, "failed: \(failed)")
        XCTAssertGreaterThan(results.filter { $0.contains("Pass") }.count, 60, "\(results.count) distinct results")
    }
}

final class TRDOSTests: XCTestCase {
    func trdosSpec() throws -> Spec {
        try XCTSkipUnless(FileManager.default.fileExists(atPath: repoFile("roms/trdos.rom").path), "no TR-DOS ROM")
        return try Spec(trdos: true)
    }

    func testResetIntoTRDOSAndCatalogue() throws {
        let s = try trdosSpec()
        XCTAssertEqual(zx_machine_has_trdos(s.m), 1)
        zx_machine_set_auto_trdos(s.m, 0)
        let r = try s.loadFile("testdata/trd/TR-DOSNavigatorV0.73b.trd")
        XCTAssertTrue(r.0, r.1)
        XCTAssertEqual(zx_machine_trdos_paged(s.m), 0)
        zx_machine_reset_trdos(s.m)
        XCTAssertEqual(zx_machine_trdos_paged(s.m), 1)
        XCTAssertTrue(s.run(until: "TR-DOS Ver 5.03", maxFrames: 200))
        XCTAssertTrue(s.run(until: "A>", maxFrames: 400), s.screenText().joined(separator: "\n"))
        s.type("CAPS+SYMBOL SYMBOL+9 ENTER")
        s.run(120)
        XCTAssertTrue(s.screenContains("TRDN073b"), s.screenText().joined(separator: "\n"))
        XCTAssertTrue(s.screenContains("File(s)"))
    }

    func testInsertingDiskBootsTRDOSAutomaticallyAndCanBeDisabled() throws {
        let a = try trdosSpec()
        a.run(100)
        XCTAssertTrue(try a.loadFile("testdata/trd/RED_SECT.TRD").0)
        a.run(100)
        XCTAssertTrue(a.screenContains("TR-DOS Ver 5.03"))
        let b = try trdosSpec()
        zx_machine_set_auto_trdos(b.m, 0)
        b.run(100)
        XCTAssertTrue(try b.loadFile("testdata/trd/RED_SECT.TRD").0)
        b.run(20)
        XCTAssertFalse(b.screenContains("TR-DOS Ver 5.03"))
        XCTAssertEqual(zx_beta_has_disk(zx_machine_beta(b.m), 0), 1)
    }

    func testRunBootFileStartsRedSectorDemo() throws {
        let s = try trdosSpec()
        XCTAssertTrue(try s.loadFile("testdata/trd/RED_SECT.TRD").0)
        s.run(300)
        s.type("R ENTER")
        s.run(1500)
        // the demo's menu uses a custom font: check that something was drawn and the disk was read
        XCTAssertGreaterThan(Set((0..<6144).map { s.peek(0x4000 + $0) }).count, 10)
        XCTAssertFalse(s.screenContains("A>"))
    }

    func testDiskWriteAndReadBack() throws {
        let s = try trdosSpec()
        XCTAssertTrue(try s.loadFile("testdata/trd/TR-DOSNavigatorV0.73b.trd").0)
        s.run(300)
        let data: [UInt8] = (0..<256).map { UInt8($0) }
        for (i, b) in data.enumerated() { s.poke(32768 + i, b) }
        s.type("S \" t 1 \" CAPS+SYMBOL I 3 2 7 6 8 , 2 5 6 ENTER")
        s.run(500)
        XCTAssertEqual(zx_beta_is_dirty(zx_machine_beta(s.m), 0), 1)
        for i in 0..<256 { s.poke(40000 + i, 0) }
        s.type("J \" t 1 \" CAPS+SYMBOL I 4 0 0 0 0 ENTER")
        s.run(500)
        XCTAssertEqual(s.bytes(40000, 256), data)
        s.type("CAPS+SYMBOL SYMBOL+9 ENTER")
        s.run(150)
        XCTAssertTrue(s.screenContains("t1"), s.screenText().joined(separator: "\n"))
        // the exported image carries the file
        let b = zx_machine_beta(s.m)
        let n = zx_beta_export_trd(b, 0, nil, 0)
        var img = [UInt8](repeating: 0, count: n)
        _ = zx_beta_export_trd(b, 0, &img, n)
        XCTAssertTrue(img.indices.contains { i in i + 256 <= img.count && img[i] == 0 && img[i + 1] == 1 && Array(img[i..<i + 256]) == data },
                      "written sector found in the exported image")
    }
}

/// Long-running verification (several minutes): ZXSLOW=1 swift test -c release --filter SlowTests
final class SlowTests: XCTestCase {
    func runSuite(_ path: String, key: String? = nil, expect: String, maxFrames: Int = 80000) throws {
        try XCTSkipUnless(slowTests, "set ZXSLOW=1")
        let s = try Spec()
        XCTAssertTrue(try s.loadFile(path).0)
        s.run(100)
        s.type("J \"\" ENTER")
        s.run(60)
        if let key { s.type(key, after: 400) }
        var frames = 0
        var lastKey = -1
        while frames < maxFrames {
            s.run(10); frames += 10
            let t = s.screenText()
            if t.joined(separator: "\n").contains(expect) { return }
            // answer the ROM's "scroll?" prompt
            if t[23].contains("scroll?") && frames - lastKey > 20 {
                lastKey = frames
                zx_machine_key(s.m, 5, 4, 1); s.run(4); frames += 4; zx_machine_key(s.m, 5, 4, 0)
            }
        }
        XCTFail("did not reach '\(expect)':\n" + s.screenText().joined(separator: "\n"))
    }

    func testZ80Full() throws { try runSuite("testdata/tests/z80test-1.2a/z80full.tap", expect: "Result: all tests passed") }
    func testZ80Doc() throws { try runSuite("testdata/tests/z80test-1.2a/z80doc.tap", expect: "Result: all tests passed") }
    func testZ80Flags() throws { try runSuite("testdata/tests/z80test-1.2a/z80flags.tap", expect: "Result: all tests passed") }
    func testZ80DocFlags() throws { try runSuite("testdata/tests/z80test-1.2a/z80docflags.tap", expect: "Result: all tests passed") }
    func testZ80Ccf() throws { try runSuite("testdata/tests/z80test-1.2a/z80ccf.tap", expect: "Result: all tests passed") }
    func testZ80Memptr() throws { try runSuite("testdata/tests/z80test-1.2a/z80memptr.tap", expect: "Result: all tests passed") }
    func testWoodmassFlags() throws { try runSuite("testdata/tests/z80tests-woodmass.tap", key: "1", expect: "All tests finished") }
    func testWoodmassMemptr() throws { try runSuite("testdata/tests/z80tests-woodmass.tap", key: "2", expect: "All tests finished") }

    /// Real-time (fast load off) load of a real game with auto tape: ~4 minutes of emulated time.
    func testExolonRealTimeLoad() throws {
        try XCTSkipUnless(slowTests, "set ZXSLOW=1")
        try XCTSkipUnless(FileManager.default.fileExists(atPath: repoFile("games/Exolon.tap.zip").path), "games/ not present")
        let s = try Spec()
        zx_machine_set_fast_load(s.m, 0)
        s.run(100)
        XCTAssertTrue(try s.loadFile("games/Exolon.tap.zip").0)
        s.type("J \"\" ENTER")
        var frames = 0
        while frames < 30000, zx_tape_at_end(zx_machine_tape(s.m)) == 0 || frames < 12000 { s.run(100); frames += 100 }
        s.run(500)
        // game running: the tape is finished and the title screen is on display
        XCTAssertEqual(zx_tape_at_end(zx_machine_tape(s.m)), 1)
        XCTAssertGreaterThan(Set((0..<6144).map { s.peek(0x4000 + $0) }).count, 100)
    }
}
