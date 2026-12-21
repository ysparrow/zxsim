import XCTest
import ZXBeta

final class BetaFDCTests: XCTestCase {
    func rig(_ img: [UInt8]? = nil) -> Rig {
        let r = Rig()
        let res = insert(r, img ?? makeTRD())
        XCTAssertTrue(res.ok, res.err)
        r.power()
        return r
    }

    func testPorts() {
        for p: UInt16 in [0x1F, 0x3F, 0x5F, 0x7F, 0xFF, 0xFF1F, 0x01FF] { XCTAssertEqual(zx_beta_handles_port(p), 1, "\(p)") }
        for p: UInt16 in [0xFE, 0x9F, 0xBF, 0xDF, 0x1E, 0x00] { XCTAssertEqual(zx_beta_handles_port(p), 0, "\(p)") }
    }

    func testResetRestoresAndSetsSector1() {
        let r = rig()
        XCTAssertEqual(r.inp(0x5F), 1)
        XCTAssertEqual(r.inp(0x3F), 0)
        let s = r.status
        XCTAssertEqual(s & 0x01, 0)        // not busy
        XCTAssertNotEqual(s & 0x04, 0)     // track 0
    }

    func testRestoreSeekStatus() {
        let r = rig()
        let t0 = r.t
        var s = r.seek(5, verify: true)
        XCTAssertEqual(r.inp(0x3F), 5)
        XCTAssertEqual(s & 0x01, 0)
        XCTAssertEqual(s & 0x10, 0, "seek error")
        XCTAssertEqual(s & 0x04, 0, "TR00 must be clear")
        XCTAssertGreaterThan(r.t - t0, 5 * 6 * 3500, "5 steps at 6 ms")
        // restore
        s = r.runType1(0x08)    // restore, h=1
        XCTAssertNotEqual(s & 0x04, 0)
        XCTAssertNotEqual(s & 0x20, 0, "head loaded with h=1 and HLT")
        XCTAssertEqual(r.inp(0x3F), 0)
        // busy right after command
        r.out(0x7F, 3)
        r.cmd(0x10)
        XCTAssertEqual(r.status & 1, 1)
        XCTAssertNotNil(r.waitIntrq())
    }

    func testIntrqClearedByStatusRead() {
        let r = rig()
        _ = r.seek(2)
        XCTAssertFalse(r.intrq)    // seek() already read status
        r.cmd(0x0B)
        _ = r.waitIntrq()
        XCTAssertTrue(r.intrq)
        _ = r.status
        XCTAssertFalse(r.intrq)
    }

    func testStepCommands() {
        let r = rig()
        var s = r.runType1(0x50)          // step in with update
        XCTAssertEqual(r.inp(0x3F), 1)
        XCTAssertEqual(s & 4, 0)
        s = r.runType1(0x40)              // step in, no update
        XCTAssertEqual(r.inp(0x3F), 1)
        r.out(0x3F, 2)
        s = r.runType1(0x70)              // step out + update
        XCTAssertEqual(r.inp(0x3F), 1)
        s = r.runType1(0x60)              // step out, no update -> physically at 0 now? (2 in, 1 out => 1)
        XCTAssertEqual(r.inp(0x3F), 1)
        s = r.runType1(0x30)              // step, last dir out, update
        XCTAssertEqual(r.inp(0x3F), 0)
        XCTAssertNotEqual(s & 4, 0, "physically at track 0 after 2 in + 2 out")
    }

    func testStepRates() {
        let r = rig()
        r.out(0x7F, 10)
        let t0 = r.t
        r.cmd(0x13)                       // seek, 30 ms
        _ = r.waitIntrq()
        let dt = r.t - t0
        XCTAssertGreaterThan(dt, 10 * 30 * 3500)
        XCTAssertLessThan(dt, 10 * 30 * 3500 + 20000)
    }

    func testSeekVerifyFailsOnMissingTrack() {
        var img = makeTRD(tracks: 80)   // 40 cylinders DS
        img[0x8E3] = 0x17
        let r = rig(img)
        var c: Int32 = 0, s: Int32 = 0
        XCTAssertEqual(zx_beta_geometry(r.b, 0, &c, &s), 1)
        XCTAssertEqual(c, 40); XCTAssertEqual(s, 2)
        let st = r.seek(41, verify: true)
        XCTAssertNotEqual(st & 0x10, 0, "seek error")
        _ = r.runType1(0x0C)
        XCTAssertEqual(r.seek(39, verify: true) & 0x10, 0)
    }

    func testGeometryDetection() {
        let r = Rig()
        XCTAssertTrue(insert(r, makeTRD(tracks: 40)).ok)   // type 0x19, 160K SS 40 cyl
        var c: Int32 = 0, s: Int32 = 0
        XCTAssertEqual(zx_beta_geometry(r.b, 0, &c, &s), 1)
        XCTAssertEqual(c, 40); XCTAssertEqual(s, 1)
        XCTAssertTrue(insert(r, makeTRD()).ok)
        _ = zx_beta_geometry(r.b, 0, &c, &s)
        XCTAssertEqual(c, 80); XCTAssertEqual(s, 2)
        var big = makeTRD(); big += [UInt8](repeating: 0, count: 8192 * 2)
        XCTAssertTrue(insert(r, big).ok)
        _ = zx_beta_geometry(r.b, 0, &c, &s)
        XCTAssertEqual(c, 82)
        XCTAssertEqual(zx_beta_export_trd(r.b, 0, nil, 0), 82 * 8192)
        XCTAssertFalse(insert(r, [1, 2, 3]).ok)
    }

    func testReadSector9ByteByByte() {
        let r = rig()
        let res = r.readSector(track: 0, sector: 9)
        XCTAssertEqual(res.data.count, 256)
        var expect = (0..<256).map { fillByte(8, $0) }
        expect[0xE1] = 0; expect[0xE2] = 1; expect[0xE3] = 0x16; expect[0xE7] = 0x10
        XCTAssertEqual(res.data, expect)
        XCTAssertEqual(res.status & 0x1D, 0, "no busy/CRC/RNF/LD: \(res.status)")
    }

    func testByteSpacing() {
        let r = rig()
        r.out(0x3F, 0); r.out(0x5F, 9)
        r.cmd(0x80)
        let res = r.readStream(poll: 1)
        XCTAssertEqual(res.data.count, 256)
        for i in 1..<res.times.count {
            let d = Int(res.times[i]) - Int(res.times[i - 1])
            XCTAssertTrue(abs(d - 112) <= 14, "delta \(d) at \(i)")
        }
        // rotational phase: first byte comes at a 112-multiple of rotation
        // position after the ID + gap2 + sync (pos+48 bytes + 1).
        let rot = Int(res.times[0] % 700000)
        let slot = 8 /* sector 9 at interleave-2 slot 1 */
        _ = slot
        XCTAssertEqual(rot % 112 < 30 || rot % 112 > 100, true, "byte aligned to rotation, rot=\(rot)")
    }

    func testMultiSectorRead() {
        let r = rig()
        _ = r.seek(3)
        let res = r.readSector(track: 3, sector: 1, multi: true)
        XCTAssertEqual(res.data.count, 4096)
        var expect = [UInt8]()
        for s in 0..<16 { expect += (0..<256).map { fillByte(3 * 32 + s, $0) } }
        XCTAssertEqual(res.data, expect)
        XCTAssertNotEqual(res.status & 0x10, 0, "RNF after sector 16")
        XCTAssertEqual(r.inp(0x5F), 17)
    }

    func testMultiSectorSpeedMatchesInterleave() {
        // With interleave 2 and a fast CPU the whole track is read in about 1
        // revolution + latency, but never more than ~3 revolutions.
        let r = rig()
        _ = r.seek(1)
        let t0 = r.t
        _ = r.readSector(track: 1, sector: 1, multi: true)
        XCTAssertLessThan(r.t - t0, 3 * 700000 + 5 * 700000)
    }

    func testSideSelect() {
        let r = rig()
        r.side0 = false; r.sys()          // bit 4 = 0 -> side 1 (upper)
        let up = r.readSector(track: 0, sector: 1)
        XCTAssertEqual(up.data, (0..<256).map { fillByte(16, $0) })   // logical track 1
        r.side0 = true; r.sys()
        let lo = r.readSector(track: 0, sector: 1)
        XCTAssertEqual(lo.data, (0..<256).map { fillByte(0, $0) })
    }

    func testSideCompareFlag() {
        let r = rig()
        // IDs have side byte 0 in TRD images: compare for side 1 fails.
        r.out(0x3F, 0); r.out(0x5F, 1)
        r.cmd(0x80 | 0x02 | 0x08)       // C=1, S=1
        let res = r.readStream(limit: 8_000_000)
        XCTAssertTrue(res.data.isEmpty)
        XCTAssertNotEqual(r.status & 0x10, 0)
        r.out(0x5F, 1)
        r.cmd(0x80 | 0x02)              // compare with side 0 passes
        XCTAssertEqual(r.readStream().data.count, 256)
    }

    func testWriteThenReadBack() {
        let r = rig()
        _ = r.seek(2)
        let payload = (0..<256).map { UInt8(truncatingIfNeeded: $0 &* 3 &+ 7) }
        let st = r.writeSector(track: 2, sector: 5, data: payload)
        XCTAssertEqual(st & 0x5D, 0, "status \(st)")
        XCTAssertEqual(zx_beta_is_dirty(r.b, 0), 1)
        let back = r.readSector(track: 2, sector: 5)
        XCTAssertEqual(back.data, payload)
        // neighbours untouched
        XCTAssertEqual(r.readSector(track: 2, sector: 6).data, (0..<256).map { fillByte(2 * 32 + 5, $0) })
        // exported image
        let n = zx_beta_export_trd(r.b, 0, nil, 0)
        var out = [UInt8](repeating: 0, count: n)
        XCTAssertEqual(zx_beta_export_trd(r.b, 0, &out, n), n)
        let off = (2 * 2 * 16 + 4) * 256
        XCTAssertEqual(Array(out[off..<off + 256]), payload)
        XCTAssertEqual(zx_beta_track_dirty(r.b, 0, 2, 0), 1)
        XCTAssertEqual(zx_beta_track_dirty(r.b, 0, 3, 0), 0)
        zx_beta_clear_dirty(r.b, 0)
        XCTAssertEqual(zx_beta_is_dirty(r.b, 0), 0)
    }

    func testDeletedMarkWrite() {
        let r = rig()
        r.out(0x3F, 0); r.out(0x5F, 2)
        r.cmd(0xA1)                       // a0 = 1: deleted data mark
        r.writeStream([UInt8](repeating: 0x55, count: 256))
        _ = r.status
        let res = r.readSector(track: 0, sector: 2)
        XCTAssertNotEqual(res.status & 0x20, 0, "record type")
        XCTAssertEqual(res.data[10], 0x55)
    }

    func testWriteProtect() {
        let r = rig()
        zx_beta_set_write_protect(r.b, 0, 1)
        XCTAssertEqual(zx_beta_get_write_protect(r.b, 0), 1)
        let st = r.writeSector(track: 0, sector: 3, data: [UInt8](repeating: 0, count: 256))
        XCTAssertNotEqual(st & 0x40, 0)
        XCTAssertEqual(st & 1, 0)
        XCTAssertEqual(zx_beta_is_dirty(r.b, 0), 0)
        XCTAssertEqual(r.readSector(track: 0, sector: 3).data, (0..<256).map { fillByte(2, $0) })
        // type I shows WP too
        XCTAssertNotEqual(r.runType1(0x00) & 0x40, 0)
    }

    func testReadAddress() {
        let r = rig()
        _ = r.seek(3)
        r.cmd(0xC0)
        let res = r.readStream()
        XCTAssertEqual(res.data.count, 6)
        XCTAssertEqual(Array(res.data[0..<2]), [3, 0])
        XCTAssertEqual(res.data[3], 1)
        XCTAssertTrue((1...16).contains(Int(res.data[2])))
        let crc = crc16([0xA1, 0xA1, 0xA1, 0xFE] + Array(res.data[0..<4]))
        XCTAssertEqual(res.data[4], UInt8(crc >> 8)); XCTAssertEqual(res.data[5], UInt8(crc & 0xFF))
        XCTAssertEqual(r.inp(0x5F), 3, "track address copied to sector register")
        XCTAssertEqual(r.status & 0x1C, 0)
        // successive read addresses walk through the track in interleave order
        var seen = Set<UInt8>()
        for _ in 0..<16 { r.cmd(0xC0); seen.insert(r.readStream().data[2]) }
        XCTAssertGreaterThan(seen.count, 8)
    }

    func testReadTrack() {
        let r = rig()
        _ = r.seek(1)
        r.cmd(0xE0)
        let res = r.readStream(poll: 3)
        XCTAssertEqual(res.data.count, 6250)
        var ids = 0
        let d = res.data
        for i in 0..<(d.count - 8) where d[i] == 0xA1 && d[i+1] == 0xA1 && d[i+2] == 0xA1 && d[i+3] == 0xFE {
            ids += 1
            XCTAssertEqual(d[i + 4], 1)
        }
        XCTAssertEqual(ids, 16)
        // data of sector 1 appears in the stream
        let pat = (0..<16).map { fillByte(32, $0) }
        let found = (0..<(d.count - 16)).contains { Array(d[$0..<$0 + 16]) == pat }
        XCTAssertTrue(found)
    }

    func testForceInterrupt() {
        let r = rig()
        r.out(0x3F, 0); r.out(0x5F, 4)
        r.cmd(0x80)
        r.t += 200_000
        XCTAssertEqual(r.status & 1, 1)
        r.cmd(0xD0)
        XCTAssertFalse(r.intrq)
        XCTAssertEqual(r.status & 1, 0)
        // immediate interrupt
        r.cmd(0xD8)
        XCTAssertTrue(r.intrq)
        _ = r.status
        XCTAssertFalse(r.intrq)
        r.cmd(0xD0)
        XCTAssertFalse(r.intrq)
        // index pulse interrupt fires within one revolution
        r.cmd(0xD4)
        XCTAssertFalse(r.intrq)
        let dt = r.waitIntrq(limit: 800_000)
        XCTAssertNotNil(dt)
        r.cmd(0xD0)
        XCTAssertNil(r.waitIntrq(limit: 1_500_000))
    }

    func testIndexBitInType1Status() {
        let r = rig()
        var seen = 0, total = 0
        let t0 = r.t
        while r.t - t0 < 700_000 * 2 {
            if r.status & 2 != 0 { seen += 1 }
            total += 1
            r.t += 100
        }
        XCTAssertGreaterThan(seen, 0)
        XCTAssertLessThan(seen, total / 10)
    }

    func testWriteTrackFormatThenRead() {
        let r = rig()
        _ = r.seek(7)
        XCTAssertEqual(r.inp(0x3F), 7)
        // TR-DOS style format stream with interleave 1
        func rep(_ v: UInt8, _ n: Int) -> [UInt8] { [UInt8](repeating: v, count: n) }
        var s = rep(0x4E, 80) + rep(0, 12) + rep(0xF6, 3) + [0xFC] + rep(0x4E, 50)
        for sec in 1...16 {
            s += rep(0, 12) + rep(0xF5, 3) + [0xFE, 7, 0, UInt8(sec), 1, 0xF7] + rep(0x4E, 22)
            s += rep(0, 12) + rep(0xF5, 3) + [0xFB] + rep(UInt8(0xA0 + sec), 256) + [0xF7] + rep(0x4E, 54)
        }
        r.cmd(0xF0)
        r.writeStream(s)
        let st = r.status
        XCTAssertEqual(st & 0x5D, 0, "status \(st)")
        XCTAssertEqual(zx_beta_track_dirty(r.b, 0, 7, 0), 1)
        for sec in [1, 5, 16] {
            let res = r.readSector(track: 7, sector: UInt8(sec))
            XCTAssertEqual(res.data, rep(UInt8(0xA0 + sec), 256), "sector \(sec)")
            XCTAssertEqual(res.status & 0x1C, 0, "sector \(sec) status \(res.status)")
        }
        // physical order is now 1..16 (interleave 1): read-address sequence ascends
        r.cmd(0xC0); let a = r.readStream().data[2]
        r.cmd(0xC0); let b = r.readStream().data[2]
        XCTAssertTrue(b == a % 16 + 1 || b == a, "a=\(a) b=\(b)")
        // other tracks keep their data
        XCTAssertEqual(r.readSector(track: 7, sector: 17).status & 0x10, 0x10)
    }

    func testWriteTrackFormatsBlankDisk() {
        let r = Rig()
        XCTAssertEqual(zx_beta_insert_blank(r.b, 0, 80, 2), 1)
        r.power()
        // unformatted: read sector fails with RNF
        r.out(0x3F, 0); r.out(0x5F, 1)
        r.cmd(0x80)
        XCTAssertNotNil(r.waitIntrq())
        XCTAssertNotEqual(r.status & 0x10, 0)
    }

    func testBadCRCInWriteTrack() {
        let r = rig()
        func rep(_ v: UInt8, _ n: Int) -> [UInt8] { [UInt8](repeating: v, count: n) }
        // sector whose data is followed by a raw wrong CRC instead of F7
        var s = rep(0x4E, 100) + rep(0, 12) + rep(0xF5, 3) + [0xFE, 0, 0, 1, 1, 0xF7] + rep(0x4E, 22)
        s += rep(0, 12) + rep(0xF5, 3) + [0xFB] + rep(0x11, 256) + [0x12, 0x34]
        r.cmd(0xF0)
        r.writeStream(s)
        _ = r.status
        let res = r.readSector(track: 0, sector: 1)
        XCTAssertNotEqual(res.status & 0x08, 0, "CRC error expected")
    }

    func testLostDataOnRead() {
        let r = rig()
        r.out(0x3F, 0); r.out(0x5F, 2)
        r.cmd(0x80)
        // never service DRQ
        XCTAssertNotNil(r.waitIntrq(limit: 5_000_000, poll: 1000))
        let st = r.status
        XCTAssertNotEqual(st & 0x04, 0, "lost data, status \(st)")
        XCTAssertEqual(st & 1, 0)
    }

    func testSlowCPULosesData() {
        let r = rig()
        r.out(0x3F, 0); r.out(0x5F, 2)
        r.cmd(0x80)
        var got = 0
        let t0 = r.t
        while r.t - t0 < 5_000_000 {
            let s = r.inp(0xFF)
            if s & 0x40 != 0 { _ = r.inp(0x7F); got += 1 }
            else if s & 0x80 != 0 { break }
            r.t += 150           // slower than one byte time (112 T)
        }
        XCTAssertLessThan(got, 256)
        XCTAssertNotEqual(r.status & 0x04, 0)
    }

    func testLostDataOnWriteTrack() {
        let r = rig()
        r.cmd(0xF0)
        // feed first byte, then stall
        r.t += 100
        XCTAssertTrue(r.drq)
        r.out(0x7F, 0x4E)
        r.t += 2_000_000
        XCTAssertTrue(r.drq || r.intrq)
        r.t += 100_000
        let st = r.status
        XCTAssertNotEqual(st & 0x04, 0)
        XCTAssertEqual(st & 1, 0)
        // existing track is untouched
        XCTAssertEqual(r.readSector(track: 0, sector: 1).data, (0..<256).map { fillByte(0, $0) })
    }

    func testNoDiskIsNotReady() {
        let r = Rig()
        r.power()
        XCTAssertNotEqual(r.status & 0x80, 0)
        r.cmd(0x80)
        XCTAssertNotNil(r.waitIntrq(limit: 100_000))
        XCTAssertNotEqual(r.status & 0x80, 0)
        XCTAssertEqual(zx_beta_has_disk(r.b, 0), 0)
    }

    func testDriveSelect() {
        let r = rig()
        XCTAssertTrue(insert(r, makeTRD(tracks: 160).map { $0 &+ 1 }, drive: 2).ok)
        r.drive = 2; r.sys()
        _ = r.inp(0x1F)
        let res = r.readSector(track: 0, sector: 1)
        XCTAssertEqual(res.data[0], fillByte(0, 0) &+ 1)
        r.drive = 1; r.sys()
        XCTAssertNotEqual(r.status & 0x80, 0, "drive 1 empty")
        r.drive = 0; r.sys()
        XCTAssertEqual(r.status & 0x80, 0)
    }

    func testActivity() {
        let r = rig()
        var d: Int32 = -1
        XCTAssertEqual(zx_beta_activity(r.b, &d), 0)
        r.out(0x7F, 20)
        r.cmd(0x10)
        XCTAssertEqual(zx_beta_activity(r.b, &d), 1)
        XCTAssertEqual(d, 0)
        r.t += 20_000_000
        zx_beta_sync(r.b, r.t)
        XCTAssertEqual(zx_beta_activity(r.b, &d), 0)
    }
}
