import XCTest
import ZXMachine

// MARK: helpers

private func fnv(_ h: inout UInt64, _ b: UInt8) { h = (h ^ UInt64(b)) &* 0x100000001B3 }
private func fnv(_ h: inout UInt64, _ v: UInt64) { h = (h ^ v) &* 0x100000001B3; h ^= h >> 29 }
/// Fast hash of a block of memory, a word at a time (these run in debug builds too).
private func hashBlock(_ h: inout UInt64, _ p: UnsafeRawBufferPointer) {
    var i = 0
    while i + 8 <= p.count { fnv(&h, p.loadUnaligned(fromByteOffset: i, as: UInt64.self)); i += 8 }
    while i < p.count { fnv(&h, p[i]); i += 1 }
}

/// Hash of everything observable about a machine after a frame: the framebuffer, the memory as the
/// CPU sees it, all CPU registers, the beam position, the border, the tape and the audio it made.
private func digest(_ s: Spec) -> UInt64 {
    var h: UInt64 = 0xCBF29CE484222325
    hashBlock(&h, UnsafeRawBufferPointer(start: s.fb, count: Int(ZX_SCREEN_W) * Int(ZX_SCREEN_H)))
    // RAM, registers, flags, IFF, IM and the beam position, through the .z80 exporter
    let zn = zx_machine_save_z80(s.m, nil, 0)
    var z = [UInt8](repeating: 0, count: zn)
    _ = zx_machine_save_z80(s.m, &z, zn)
    z.withUnsafeBytes { hashBlock(&h, $0) }          // includes the 48K of RAM
    fnv(&h, UInt64(zx_machine_pc(s.m))); fnv(&h, UInt64(zx_machine_frame_tstate(s.m)))
    fnv(&h, UInt64(zx_machine_border(s.m))); fnv(&h, zx_machine_frame_count(s.m))
    if let t = zx_machine_tape(s.m) {
        fnv(&h, UInt64(zx_tape_current_block(t))); fnv(&h, UInt64(zx_tape_is_playing(t))); fnv(&h, UInt64(zx_tape_ear(t)))
    }
    s.audio.withUnsafeBytes { hashBlock(&h, $0) }
    return h
}

/// Runs n frames one at a time (draining and hashing the audio of each) and returns one digest per frame.
private func digests(_ s: Spec, frames n: Int) -> (hashes: [UInt64], audioPeak: Float) {
    s.recordAudio = true
    var out: [UInt64] = []
    var peak: Float = 0
    for _ in 0..<n {
        s.audio.removeAll(keepingCapacity: true)
        s.run(1)
        peak = max(peak, s.audio.map { abs($0) }.max() ?? 0)
        out.append(digest(s))
    }
    return (out, peak)
}

private func saveState(_ s: Spec, title: String? = nil, thumb: [UInt8]? = nil) -> [UInt8] {
    var meta = ZXStateMeta()
    var out: [UInt8] = []
    let titleC = title.map { strdup($0) } ?? nil
    defer { free(titleC) }
    meta.title = titleC.map { UnsafePointer($0) }
    meta.created = 1_700_000_000
    let n: Int = withUnsafePointer(to: &meta) { mp in
        if let thumb {
            return thumb.withUnsafeBufferPointer { tb -> Int in
                var m2 = mp.pointee
                m2.thumb = tb.baseAddress; m2.thumb_len = tb.count; m2.thumb_format = UInt32(ZX_THUMB_PNG)
                return withUnsafePointer(to: &m2) { zx_machine_save_state(s.m, $0, nil, 0) }
            }
        }
        return zx_machine_save_state(s.m, mp, nil, 0)
    }
    XCTAssertGreaterThan(n, 0)
    out = [UInt8](repeating: 0, count: n)
    let got: Int = withUnsafePointer(to: &meta) { mp in
        if let thumb {
            return thumb.withUnsafeBufferPointer { tb -> Int in
                var m2 = mp.pointee
                m2.thumb = tb.baseAddress; m2.thumb_len = tb.count; m2.thumb_format = UInt32(ZX_THUMB_PNG)
                return withUnsafePointer(to: &m2) { zx_machine_save_state(s.m, $0, &out, n) }
            }
        }
        return zx_machine_save_state(s.m, mp, &out, n)
    }
    XCTAssertEqual(got, n)
    return out
}

@discardableResult
private func loadState(_ s: Spec, _ d: [UInt8], flags: UInt32 = 0) -> (Bool, String) {
    var err = [CChar](repeating: 0, count: 256)
    let ok = d.withUnsafeBufferPointer { zx_machine_load_state_ex(s.m, $0.baseAddress, d.count, flags, &err, 256) }
    return (ok != 0, String(decoding: err.prefix { $0 != 0 }.map { UInt8(bitPattern: $0) }, as: UTF8.self))
}

private func trdosSpec() throws -> Spec {
    try XCTSkipUnless(FileManager.default.fileExists(atPath: repoFile("roms/trdos.rom").path), "no TR-DOS ROM")
    return try Spec(trdos: true)
}

private func exportTRD(_ s: Spec, drive: Int32 = 0) -> [UInt8] {
    let b = zx_machine_beta(s.m)
    let n = zx_beta_export_trd(b, drive, nil, 0)
    var img = [UInt8](repeating: 0, count: n)
    _ = zx_beta_export_trd(b, drive, &img, n)
    return img
}

// MARK: tests

final class SaveStateTests: XCTestCase {
    /// A big code block so that the real-time load is still running after hundreds of frames.
    private let payload: [UInt8] = (0..<2400).map { UInt8(truncatingIfNeeded: $0 &* 131 &+ ($0 >> 3)) }

    func testSaveLoadSaveGivesIdenticalBytes() throws {
        let a = try Spec()
        a.run(120)
        let s1 = saveState(a, title: "boot")
        let b = try Spec()
        let r = loadState(b, s1)
        XCTAssertTrue(r.0, r.1)
        XCTAssertEqual(saveState(b, title: "boot"), s1, "a restored machine saves the same file")
        XCTAssertEqual(Array(s1.prefix(4)), Array("ZXST".utf8))
    }

    func testBootedMachineContinuesIdentically() throws {
        let a = try Spec()
        a.run(120)
        let typed = a.type("P \"HELLO\" ENTER")
        a.run(typed - a.frame + 3)        // typing finished (no key events pending), output on screen
        let st = saveState(a)
        let da = digests(a, frames: 200)
        let b = try Spec()
        XCTAssertTrue(loadState(b, st).0)
        let db = digests(b, frames: 200)
        XCTAssertEqual(da.hashes, db.hashes)
    }

    func testRealTimeTapeLoadContinuesIdenticallyMidBlock() throws {
        func make() throws -> Spec {
            let s = try Spec()
            zx_machine_set_fast_load(s.m, 0)
            zx_machine_set_tape_sound(s.m, 1)
            s.run(100)
            XCTAssertTrue(s.load(makeCodeTap(name: "big", start: 40000, payload), "big.tap").0)
            s.type("J \"\" CAPS+SYMBOL I ENTER")
            return s
        }
        let a = try make()
        a.run(900)                         // typing + ~2 s pilot + header + into the data block
        let tape = zx_machine_tape(a.m)!
        XCTAssertEqual(zx_tape_is_playing(tape), 1, "the tape is playing when saved")
        let blockAtSave = zx_tape_current_block(tape)
        XCTAssertGreaterThanOrEqual(blockAtSave, 1)
        let st = saveState(a)
        let da = digests(a, frames: 700)
        XCTAssertEqual(a.bytes(40000, payload.count), payload, "the load completed in the original")
        XCTAssertGreaterThan(da.audioPeak, 0.01, "tape sound was audible")

        // 1. settings restored from the state
        let b = try Spec()
        let r = loadState(b, st, flags: UInt32(ZX_STATE_APPLY_SETTINGS))
        XCTAssertTrue(r.0, r.1)
        XCTAssertEqual(zx_tape_current_block(zx_machine_tape(b.m)), blockAtSave)
        XCTAssertEqual(zx_tape_is_playing(zx_machine_tape(b.m)), 1)
        let db = digests(b, frames: 700)
        XCTAssertEqual(da.hashes, db.hashes, "cycle-for-cycle identical after restore")
        XCTAssertEqual(b.bytes(40000, payload.count), payload)

        // 2. settings kept by the loading machine (the app's mode): same result when they match
        let c = try Spec()
        zx_machine_set_fast_load(c.m, 0); zx_machine_set_tape_sound(c.m, 1)
        XCTAssertTrue(loadState(c, st).0)
        XCTAssertEqual(da.hashes, digests(c, frames: 700).hashes)

        // 3. a machine with other settings really keeps them (no silent override)
        let d = try Spec()
        XCTAssertTrue(loadState(d, st).0)
        let dd = digests(d, frames: 300)
        XCTAssertNotEqual(Array(da.hashes.prefix(300)), dd.hashes, "fast-load/tape-sound settings of the loader differ")
    }

    func testBeeperKeepsSoundingIdentically() throws {
        let code: [UInt8] = [0xF3,
            0x3E, 0x10, 0xD3, 0xFE, 0x06, 100, 0x10, 0xFE,
            0xAF, 0xD3, 0xFE, 0x06, 100, 0x10, 0xFE, 0x18, 0xEF]
        let a = try Spec()
        XCTAssertTrue(a.load(makeSna(code: code, border: 2), "b.sna").0)
        a.run(37)
        let st = saveState(a)
        let da = digests(a, frames: 150)
        XCTAssertGreaterThan(da.audioPeak, 0.15, "the beeper is active")
        let b = try Spec()
        XCTAssertTrue(loadState(b, st).0)
        let db = digests(b, frames: 150)
        XCTAssertEqual(da.hashes, db.hashes, "audio samples and video identical")
        // the same state loaded into a machine with a different audio rate still runs (audio restarts cleanly)
        let c = try Spec()
        zx_machine_set_audio_rate(c.m, 44100)
        XCTAssertTrue(loadState(c, st).0)
        c.run(5)
        XCTAssertTrue((0x8000...0x8012).contains(Int(zx_machine_pc(c.m))), "still running the beeper loop")
    }

    func testStateSavedWhileTRDOSReadsADisk() throws {
        let a = try trdosSpec()
        XCTAssertTrue(try a.loadFile("testdata/trd/TR-DOSNavigatorV0.73b.trd").0)
        XCTAssertTrue(a.run(until: "A>", maxFrames: 900), a.screenText().joined(separator: "\n"))
        a.run(10)
        a.type("CAPS+SYMBOL SYMBOL+9 ENTER")      // CAT
        // run until the FDC is busy at a frame boundary
        var found = false
        for _ in 0..<300 {
            a.run(1)
            var drv: Int32 = 0
            if zx_beta_activity(zx_machine_beta(a.m), &drv) != 0 { found = true; break }
        }
        XCTAssertTrue(found, "caught the disk mid-command")
        XCTAssertEqual(zx_machine_trdos_paged(a.m), 1)
        let st = saveState(a)
        let da = digests(a, frames: 400)
        XCTAssertTrue(a.screenContains("File(s)"), a.screenText().joined(separator: "\n"))

        let b = try trdosSpec()
        let r = loadState(b, st)
        XCTAssertTrue(r.0, r.1)
        XCTAssertEqual(zx_beta_has_disk(zx_machine_beta(b.m), 0), 1)
        XCTAssertEqual(zx_machine_trdos_paged(b.m), 1)
        let db = digests(b, frames: 400)
        XCTAssertEqual(da.hashes, db.hashes, "TR-DOS and the WD1793 continue cycle-for-cycle")
        XCTAssertTrue(b.screenContains("File(s)"))
        XCTAssertEqual(exportTRD(a), exportTRD(b))
    }

    func testModifiedDiskAndTRDOSPagingSurviveAndCanBeReadBack() throws {
        let a = try trdosSpec()
        XCTAssertTrue(try a.loadFile("testdata/trd/TR-DOSNavigatorV0.73b.trd").0)
        a.run(300)
        let data: [UInt8] = (0..<256).map { UInt8(($0 * 7) & 255) }
        for (i, v) in data.enumerated() { a.poke(32768 + i, v) }
        a.type("S \" t 1 \" CAPS+SYMBOL I 3 2 7 6 8 , 2 5 6 ENTER")
        a.run(500)
        XCTAssertEqual(zx_beta_is_dirty(zx_machine_beta(a.m), 0), 1)
        let st = saveState(a)

        let b = try trdosSpec()        // no disk in this one
        XCTAssertEqual(zx_beta_has_disk(zx_machine_beta(b.m), 0), 0)
        XCTAssertTrue(loadState(b, st).0)
        XCTAssertEqual(zx_beta_is_dirty(zx_machine_beta(b.m), 0), 1, "unsaved changes are still flagged")
        XCTAssertEqual(exportTRD(a), exportTRD(b), "modified disk contents restored")
        for i in 0..<256 { b.poke(40000 + i, 0) }
        b.type("J \" t 1 \" CAPS+SYMBOL I 4 0 0 0 0 ENTER")
        b.run(500)
        XCTAssertEqual(b.bytes(40000, 256), data, "the file written before the save loads back from the restored disk")
    }

    func testRestoringIntoABusyMachineReplacesTapeAndDisks() throws {
        let a = try Spec()
        a.run(50)
        let st = saveState(a)                     // no tape, no disk
        let b = try Spec()
        XCTAssertTrue(b.load(makeCodeTap(name: "x", start: 40000, [1, 2, 3]), "x.tap").0)
        XCTAssertNotNil(zx_machine_tape(b.m))
        XCTAssertTrue(loadState(b, st).0)
        XCTAssertNil(zx_machine_tape(b.m), "the tape in the state (none) replaces the current one")
    }

    func testLoadFileByExtensionAndZ80ExportOfARestoredState() throws {
        let a = try Spec()
        a.run(100)
        a.type("P \"ZX\" ENTER")
        a.run(30)
        let st = saveState(a)
        let b = try Spec()
        let r = b.load(st, "game.zxstate")
        XCTAssertTrue(r.0, r.1)
        XCTAssertEqual(b.bytes(0x4000, 0xC000), a.bytes(0x4000, 0xC000))
        // the standard snapshot exporter still works from the restored machine
        var n = zx_machine_save_z80(b.m, nil, 0)
        var z = [UInt8](repeating: 0, count: n)
        n = zx_machine_save_z80(b.m, &z, z.count)
        XCTAssertEqual(n, z.count)
        let c = try Spec()
        XCTAssertTrue(c.load(z, "x.z80").0)
        XCTAssertEqual(c.bytes(0x4000, 0xC000), a.bytes(0x4000, 0xC000))
    }

    func testInfoTitleThumbnailAndDescription() throws {
        let a = try Spec()
        a.run(33)
        let png: [UInt8] = [0x89, 0x50, 0x4E, 0x47, 1, 2, 3, 4, 5]
        let st = saveState(a, title: "Exolon — level 2", thumb: png)
        var info = ZXStateInfo()
        var err = [CChar](repeating: 0, count: 128)
        XCTAssertEqual(st.withUnsafeBufferPointer { zx_state_read_info($0.baseAddress, st.count, &info, &err, 128) }, 1)
        XCTAssertEqual(info.version, 1)
        XCTAssertEqual(info.created, 1_700_000_000)
        XCTAssertEqual(info.frames, 33)
        XCTAssertEqual(info.has_tape, 0)
        XCTAssertEqual(info.drive_mask, 0)
        XCTAssertEqual(info.thumb_format, UInt32(ZX_THUMB_PNG))
        XCTAssertEqual(Array(UnsafeBufferPointer(start: info.thumb, count: info.thumb_len)), png)
        let title = String(decoding: UnsafeRawBufferPointer(start: info.title, count: info.title_len), as: UTF8.self)
        XCTAssertEqual(title, "Exolon — level 2")
        // the thumbnail does not disturb loading
        XCTAssertTrue(loadState(try Spec(), st).0)
    }

    func testCorruptTruncatedAndForeignFilesAreRejectedAndLeaveTheMachineAlone() throws {
        let a = try Spec()
        a.run(60)
        let st = saveState(a)
        let b = try Spec()
        b.run(10)
        let before = b.bytes(0x4000, 0xC000)
        let frames = zx_machine_frame_count(b.m)
        var bad: [[UInt8]] = []
        bad.append(Array(st.prefix(st.count - 5)))                         // truncated
        var flipped = st; flipped[st.count / 2] ^= 0x40; bad.append(flipped) // bit flip: checksum
        var newer = st; newer[4] = 99; bad.append(newer)                   // future version
        bad.append(Array("not a state".utf8))
        bad.append([])
        for (i, d) in bad.enumerated() {
            let r = loadState(b, d)
            XCTAssertFalse(r.0, "case \(i)")
            XCTAssertFalse(r.1.isEmpty, "case \(i) explains itself")
        }
        XCTAssertEqual(b.bytes(0x4000, 0xC000), before)
        XCTAssertEqual(zx_machine_frame_count(b.m), frames)
        XCTAssertTrue(loadState(b, st).0, "and the good file still loads")
    }

    func testStateInsideTRDOSNeedsTheTRDOSROM() throws {
        let a = try trdosSpec()
        XCTAssertTrue(try a.loadFile("testdata/trd/TR-DOSNavigatorV0.73b.trd").0)
        a.run(100)
        zx_machine_reset_trdos(a.m)
        a.run(30)
        XCTAssertEqual(zx_machine_trdos_paged(a.m), 1)
        let st = saveState(a)
        let plain = try Spec()                    // no TR-DOS ROM
        let r = loadState(plain, st)
        XCTAssertFalse(r.0)
        XCTAssertTrue(r.1.contains("TR-DOS"), r.1)
    }

    func testRLEHandlesIncompressibleAndSparseData() throws {
        // pseudo-random RAM (does not compress) and all-zero RAM both round-trip
        let a = try Spec()
        var x: UInt32 = 12345
        for addr in 0x4000..<0x10000 { x = x &* 1664525 &+ 1013904223; a.poke(addr, UInt8(x >> 24)) }
        let st = saveState(a)
        let b = try Spec()
        XCTAssertTrue(loadState(b, st).0)
        XCTAssertEqual(b.bytes(0x5B00, 0xA500), a.bytes(0x5B00, 0xA500))
        for addr in 0x4000..<0x10000 { a.poke(addr, 0) }
        let st2 = saveState(a)
        XCTAssertLessThan(st2.count, 20_000, "sparse states are small")
        XCTAssertTrue(loadState(b, st2).0)
        XCTAssertEqual(b.bytes(0x5B00, 100), [UInt8](repeating: 0, count: 100))
    }
}
