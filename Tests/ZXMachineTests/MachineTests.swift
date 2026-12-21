import XCTest
import ZXMachine

final class MachineBasicTests: XCTestCase {
    func testBootsToCopyrightScreen() throws {
        let s = try Spec()
        s.run(100)
        let t = s.screenText()
        XCTAssertTrue(t[23].contains("1982 Sinclair Research Ltd"), "\(t[23])")
        XCTAssertEqual(zx_machine_frame_count(s.m), 100)
    }

    func testFramebufferGeometryAndColours() throws {
        let s = try Spec()
        // ink red (2), paper blue (1), bright off -> attr 0x0A; cell (0,0) row 0 = 0x80
        var snap = makeSna(code: [0xF3, 0x18, 0xFE], border: 2)
        snap[27 + 0] = 0x80
        snap[27 + 0x1800] = 0x0A
        snap[27 + 0x1800 + 767] = 0x43
        XCTAssertTrue(s.load(snap, "t.sna").0)
        s.run(2)
        XCTAssertEqual(s.px(48, 48), 2, "ink")
        XCTAssertEqual(s.px(49, 48), 1, "paper")
        XCTAssertEqual(s.px(47, 48), 2, "left border")
        XCTAssertEqual(s.px(304, 48), 2, "right border")
        XCTAssertEqual(s.px(0, 0), 2)
        XCTAssertEqual(s.px(351, 295), 2)
        XCTAssertEqual(s.px(100, 47), 2, "top border row 47")
        XCTAssertEqual(s.px(100, 240), 2, "bottom border starts at row 240")
        XCTAssertEqual(s.px(303, 239), 8, "last cell: bright black paper (attr 0x43)")
        XCTAssertEqual(zx_machine_border(s.m), 2)
        // bright attribute: index bit 3
        var snap2 = makeSna(code: [0xF3, 0x18, 0xFE], border: 0)
        snap2[27] = 0x80; snap2[27 + 0x1800] = 0x42
        XCTAssertTrue(s.load(snap2, "t.sna").0)
        s.run(2)
        XCTAssertEqual(s.px(48, 48), 10)
        XCTAssertEqual(s.px(49, 48), 8, "bright applies to the paper too")
    }

    func testFlashSwapsEvery16Frames() throws {
        let s = try Spec()
        var snap = makeSna(code: [0xF3, 0x18, 0xFE])
        snap[27] = 0x80; snap[27 + 0x1800] = 0x80 | 0x0A    // flash, ink 2 paper 1
        XCTAssertTrue(s.load(snap, "f.sna").0)
        var seen: [UInt8] = []
        for _ in 0..<40 { s.run(1); seen.append(s.px(48, 48)) }
        XCTAssertEqual(Set(seen), [1, 2])
        // phase changes exactly every 16 frames
        let changes = zip(seen, seen.dropFirst()).enumerated().filter { $0.element.0 != $0.element.1 }.map { $0.offset }
        XCTAssertEqual(changes.count, 2)
        XCTAssertEqual(changes[1] - changes[0], 16)
    }

    func testKeyboardPortAndEar() throws {
        let s = try Spec()
        // LD BC,0xFEFE ; loop: IN A,(C) ; LD (0x9000),A ; JR loop
        let code: [UInt8] = [0xF3, 0x01, 0xFE, 0xFE, 0xED, 0x78, 0x32, 0x00, 0x90, 0x18, 0xF9]
        XCTAssertTrue(s.load(makeSna(code: code), "k.sna").0)
        s.run(2)
        XCTAssertEqual(s.peek(0x9000), 0xBF)            // issue 3, EAR low, no keys
        zx_machine_key(s.m, 0, 1, 1)                    // Z
        s.run(1)
        XCTAssertEqual(s.peek(0x9000), 0xBD)
        zx_machine_key(s.m, 1, 0, 1)                    // A is on another half-row: ignored
        s.run(1)
        XCTAssertEqual(s.peek(0x9000), 0xBD)
        zx_machine_release_all_keys(s.m)
        s.run(1)
        XCTAssertEqual(s.peek(0x9000), 0xBF)
        // several half-rows ANDed: B=0xFC selects rows 0 and 1
        let code2: [UInt8] = [0xF3, 0x01, 0xFE, 0xFC, 0xED, 0x78, 0x32, 0x00, 0x90, 0x18, 0xF9]
        XCTAssertTrue(s.load(makeSna(code: code2), "k.sna").0)
        zx_machine_key(s.m, 0, 1, 1); zx_machine_key(s.m, 1, 4, 1)
        s.run(2)
        XCTAssertEqual(s.peek(0x9000), 0xBF & ~0x02 & ~0x10)
        zx_machine_release_all_keys(s.m)
    }

    func testIssue3VersusIssue2EarFollowsOut() throws {
        let s = try Spec()
        // OUT (0xFE),0x08 ; IN A,(0xFE) ; store ; then OUT 0x10 ; IN ; store
        let code: [UInt8] = [0xF3, 0x3E, 0x08, 0xD3, 0xFE, 0xDB, 0xFE, 0x32, 0x00, 0x90,
                             0x3E, 0x10, 0xD3, 0xFE, 0xDB, 0xFE, 0x32, 0x01, 0x90, 0x18, 0xFE]
        zx_machine_set_issue3(s.m, 1)
        XCTAssertTrue(s.load(makeSna(code: code), "e.sna").0)
        s.run(1)
        XCTAssertEqual(s.peek(0x9000) & 0x40, 0, "issue 3: MIC bit does not reach EAR")
        XCTAssertEqual(s.peek(0x9001) & 0x40, 0x40, "issue 3: EAR bit follows bit 4")
        zx_machine_set_issue3(s.m, 0)
        XCTAssertTrue(s.load(makeSna(code: code), "e.sna").0)
        s.run(1)
        XCTAssertEqual(s.peek(0x9000) & 0x40, 0x40, "issue 2: bit 3 also read back")
        XCTAssertEqual(s.peek(0x9001) & 0x40, 0x40)
        XCTAssertEqual(s.peek(0x9000) & 0xA0, 0xA0, "bits 5 and 7 read as 1")
    }

    func testKempstonPort() throws {
        let s = try Spec(kempston: true)
        // IN A,(0x1F) -> 0x9000; IN A,(0x3F) (A5 set: not decoded -> floating bus) -> 0x9001
        let code: [UInt8] = [0xF3, 0xDB, 0x1F, 0x32, 0x00, 0x90, 0xDB, 0x3F, 0x32, 0x01, 0x90, 0x18, 0xFE]
        XCTAssertTrue(s.load(makeSna(code: code), "c.sna").0)
        zx_machine_kempston(s.m, 0x15)
        s.run(1)
        XCTAssertEqual(s.peek(0x9000), 0x15, "kempston")
        XCTAssertEqual(s.peek(0x9001), 0xFF, "port 0x3F is not Kempston")
        zx_machine_set_kempston_enabled(s.m, 0)
        XCTAssertTrue(s.load(makeSna(code: code), "c.sna").0)
        s.run(1)
        XCTAssertEqual(s.peek(0x9000), 0xFF, "kempston disabled: floating bus")
    }

    func testFloatingBusReturnsScreenBytesDuringPaper() throws {
        let s = try Spec()
        // wait ~15000 T (into paper line 0), then 256 x IN A,(0xFF) storing the values
        // LD BC,1150 ; wait: DEC BC ; LD A,B ; OR C ; JR NZ,wait  (26 T per iteration, ~29900 T)  -> a bit later: use 560
        var code: [UInt8] = [0xF3, 0x01, 0x30, 0x02, 0x0B, 0x78, 0xB1, 0x20, 0xFB]   // BC = 560 -> ~14.5k T
        code += [0x21, 0x00, 0x91]                                                      // LD HL,0x9100
        code += [0xDB, 0xFF, 0x77, 0x2C, 0x20, 0xFA, 0x18, 0xFE]                        // loop 256 times
        var snap = makeSna(code: code)
        for i in 0..<6144 { snap[27 + i] = 0xAA }
        for i in 0..<768 { snap[27 + 0x1800 + i] = 0x47 }
        XCTAssertTrue(s.load(snap, "c.sna").0)
        s.run(1)
        let vals = Set(s.bytes(0x9100, 256))
        XCTAssertTrue(vals.contains(0xAA), "bitmap byte seen on the bus: \(vals)")
        XCTAssertTrue(vals.contains(0x47), "attribute byte seen on the bus: \(vals)")
        XCTAssertTrue(vals.contains(0xFF), "idle ULA cycles read 0xFF")
        XCTAssertTrue(vals.isSubset(of: [0xAA, 0x47, 0xFF]), "\(vals)")
    }

    /// Multicolour: the attribute of cell 0 is rewritten once per scan line (in the
    /// uncontended part of the line); the first column then steps through a colour
    /// sequence line by line, the neighbouring cell stays untouched, and every frame is the same.
    func testMulticolourAttributeChangesPerScanLine() throws {
        let s = try Spec()
        let code: [UInt8] = [
            0xF3, 0x21, 0x00, 0x58, 0xAF,       // DI; LD HL,5800; XOR A
            0x06, 0x0B, 0x10, 0xFE,             // initial delay: LD B,11; DJNZ $   (aligns the writes into the right border)
            0x77, 0x3C, 0xE6, 0x07,             // loop: LD (HL),A; INC A; AND 7
            0x06, 0x0C, 0x10, 0xFE,             // LD B,12 ; DJNZ $
            0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,   // 9 x NOP -> 224 T per line
            0x18, 0xED,                         // JR loop
        ]
        var snap = makeSna(code: code, border: 0)
        for y in 0..<192 { snap[27 + (((y & 0xC0) << 5) | ((y & 7) << 8) | ((y & 0x38) << 2))] = 0xFF }   // first cell solid ink
        XCTAssertTrue(s.load(snap, "m.sna").0)
        s.run(3)
        var col0: [UInt8] = [], col1: [UInt8] = []
        for y in 0..<192 { col0.append(s.px(48 + 3, 48 + y)); col1.append(s.px(56 + 3, 48 + y)) }
        XCTAssertEqual(Set(col1), [0], "cell 1 untouched")
        // only the 8 pixel rows of the first character row use attribute cell 0
        var steps = 0
        for y in 1..<8 where (Int(col0[y]) - Int(col0[y - 1]) + 8) % 8 == 1 { steps += 1 }
        XCTAssertEqual(steps, 7, "a new colour on every scan line: \(col0.prefix(10))")
        XCTAssertEqual(Set(col0[8...]), [0], "other attribute rows untouched")
        // the same picture one frame later (stable timing, no rolling)
        s.run(1)
        var again: [UInt8] = []
        for y in 0..<192 { again.append(s.px(48 + 3, 48 + y)) }
        XCTAssertEqual(again, col0)
    }

    func testBeeperFrequencyAndAmplitude() throws {
        let s = try Spec()
        s.recordAudio = true
        // 2 x (59 + 2*D) T-state period loop, B=100: half period = 1321 T -> 1321 Hz overall
        let code: [UInt8] = [0xF3,
            0x3E, 0x10, 0xD3, 0xFE, 0x06, 100, 0x10, 0xFE,       // LD A,16; OUT; LD B,100; DJNZ $
            0xAF, 0xD3, 0xFE, 0x06, 100, 0x10, 0xFE, 0x18, 0xEF] // XOR A; OUT; LD B,100; DJNZ $; JR start
        XCTAssertTrue(s.load(makeSna(code: code), "b.sna").0)
        s.run(50)
        let period = 7 + 11 + 7 + (13 * 99 + 8) + 4 + 11 + 7 + (13 * 99 + 8) + 12
        let expected = 3_500_000.0 / Double(period)
        let a = Array(s.audio.suffix(40000))
        XCTAssertEqual(a.count, 40000)
        var crossings = 0
        for i in 1..<a.count where a[i - 1] < 0 && a[i] >= 0 { crossings += 1 }
        XCTAssertEqual(Double(crossings), expected * 40000.0 / 48000.0, accuracy: expected * 0.01)
        XCTAssertGreaterThan(a.max()!, 0.15)
        XCTAssertLessThanOrEqual(a.max()!, 1.0)
        XCTAssertLessThan(abs(Double(a.reduce(0, +))) / Double(a.count), 0.01, "DC blocked")
        // ~958 samples per frame at 48 kHz
        XCTAssertEqual(Double(s.audio.count) / 50.0, 958.4, accuracy: 3)
    }

    func testAudioBufferIsBounded() throws {
        let s = try Spec()
        for _ in 0..<2000 { zx_machine_run_frame(s.m) }   // never read: drops the oldest
        var buf = [Float](repeating: 0, count: 200_000)
        let n = zx_machine_audio_read(s.m, &buf, buf.count)
        XCTAssertGreaterThan(n, 0)
        XCTAssertLessThanOrEqual(n, 65536)
        XCTAssertEqual(zx_machine_audio_read(s.m, &buf, buf.count), 0)
    }

    func testSnapshotZ80RoundTrip() throws {
        let a = try Spec()
        a.run(120)
        var n = zx_machine_save_z80(a.m, nil, 0)
        var z = [UInt8](repeating: 0, count: n)
        n = zx_machine_save_z80(a.m, &z, z.count)
        XCTAssertEqual(n, z.count)
        let b = try Spec()
        let r = b.load(z, "x.z80")
        XCTAssertTrue(r.0, r.1)
        XCTAssertEqual(b.bytes(0x4000, 0xC000), a.bytes(0x4000, 0xC000))
        a.run(10); b.run(10)
        XCTAssertEqual(a.bytes(0x4000, 0xC000), b.bytes(0x4000, 0xC000))
        XCTAssertEqual(zx_machine_pc(a.m), zx_machine_pc(b.m))
        XCTAssertEqual(zx_machine_frame_tstate(a.m), zx_machine_frame_tstate(b.m))
        XCTAssertTrue(a.screenText()[23].contains("1982") && b.screenText()[23].contains("1982"))
    }

    func testSnapshotRejects128K() throws {
        let s = try Spec()
        var z = [UInt8](repeating: 0, count: 86 + 100)
        z[30] = 54; z[34] = 4          // v3, hardware mode 4 = 128K
        let r = s.load(z, "x.z80")
        XCTAssertFalse(r.0)
        XCTAssertTrue(r.1.contains("48K"), r.1)
        let big = [UInt8](repeating: 0, count: 27 + 131072 + 4)
        let r2 = s.load(big, "x.sna")
        XCTAssertFalse(r2.0)
        XCTAssertTrue(r2.1.contains("128K"), r2.1)
    }

    func testZ80V1Uncompressed() throws {
        // v1 header (PC != 0) with 49152 uncompressed bytes: JR $ at 0x8000
        var z = [UInt8](repeating: 0, count: 30 + 49152)
        z[6] = 0x00; z[7] = 0x80; z[8] = 0x00; z[9] = 0x70; z[12] = 0x0A  // border 5, uncompressed
        z[29] = 1
        z[30 + 0x4000] = 0x18; z[30 + 0x4001] = 0xFE
        let s = try Spec()
        let r = s.load(z, "v1.z80")
        XCTAssertTrue(r.0, r.1)
        s.run(1)
        XCTAssertEqual(zx_machine_pc(s.m) & 0xFFFE, 0x8000)
        XCTAssertEqual(zx_machine_border(s.m), 5)
    }

    func testTimingTestSnapshotLoads() throws {
        let s = try Spec()
        let r = try s.loadFile("testdata/tests/timing_tests_48k_v1.0.z80")
        XCTAssertTrue(r.0, r.1)
        s.run(300)
        XCTAssertTrue(s.screenContains("TYPE1 (Early) timings detected"), s.screenText().joined(separator: "\n"))
    }
}
