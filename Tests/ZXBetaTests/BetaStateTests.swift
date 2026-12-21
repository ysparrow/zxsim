import XCTest
import ZXBeta

final class BetaStateTests: XCTestCase {
    func save(_ b: OpaquePointer) -> [UInt8] {
        let n = zx_beta_save_state(b, nil, 0)
        XCTAssertGreaterThan(n, 0)
        var out = [UInt8](repeating: 0, count: n)
        XCTAssertEqual(zx_beta_save_state(b, &out, n), n)
        return out
    }
    @discardableResult
    func load(_ b: OpaquePointer, _ d: [UInt8]) -> (Bool, String) {
        var err = [CChar](repeating: 0, count: 128)
        let ok = d.withUnsafeBufferPointer { zx_beta_load_state(b, $0.baseAddress, d.count, &err, 128) }
        return (ok == 1, String(decoding: err.prefix { $0 != 0 }.map { UInt8(bitPattern: $0) }, as: UTF8.self))
    }
    func trd(_ b: OpaquePointer, drive: Int32 = 0) -> [UInt8] {
        let n = zx_beta_export_trd(b, drive, nil, 0)
        var img = [UInt8](repeating: 0, count: n)
        _ = zx_beta_export_trd(b, drive, &img, n)
        return img
    }
    /// A second rig with the same state and clock.
    func clone(_ r: Rig) -> Rig {
        let c = Rig()
        XCTAssertTrue(load(c.b, save(r.b)).0)
        c.t = r.t; c.side0 = r.side0; c.drive = r.drive
        return c
    }
    func ready() -> Rig {
        let r = Rig()
        XCTAssertTrue(insert(r, makeTRD()).ok)
        r.power()
        r.sys()
        _ = r.seek(5)
        return r
    }

    func testSaveLoadSaveIsIdentical() {
        let r = ready()
        zx_beta_set_write_protect(r.b, 1, 1)
        let s1 = save(r.b)
        let c = Rig()
        XCTAssertTrue(load(c.b, s1).0)
        XCTAssertEqual(save(c.b), s1)
        XCTAssertEqual(zx_beta_get_write_protect(c.b, 1), 1)
        XCTAssertEqual(zx_beta_has_disk(c.b, 0), 1)
        XCTAssertEqual(zx_beta_has_disk(c.b, 1), 0)
        XCTAssertEqual(trd(c.b), trd(r.b))
    }

    func testReadInProgressContinuesWithIdenticalByteTimes() {
        let r = ready()
        r.out(0x3F, 5); r.out(0x5F, 3)
        r.cmd(0x80)
        // take some of the bytes, then save with the transfer under way
        var got = 0
        while got < 100 {
            if r.drq { _ = r.inp(0x7F); got += 1 }
            r.t += 6
        }
        let c = clone(r)
        let ra = r.readStream(), rc = c.readStream()
        XCTAssertEqual(ra.data.count, 156)
        XCTAssertEqual(ra.data, rc.data)
        XCTAssertEqual(ra.times, rc.times)
        XCTAssertEqual(r.status, c.status)
    }

    func testWriteInProgressFinishesOnTheCopyAndDirtyFlagsMatch() {
        let r = ready()
        let payload = (0..<256).map { UInt8(truncatingIfNeeded: $0 &* 5 &+ 3) }
        r.out(0x3F, 5); r.out(0x5F, 7)
        r.cmd(0xA0)
        var i = 0
        while i < 120 {
            if r.drq { r.out(0x7F, payload[i]); i += 1 }
            r.t += 6
        }
        XCTAssertEqual(zx_beta_is_dirty(r.b, 0), 1)
        let c = clone(r)
        for rig in [r, c] {
            var k = i
            let t0 = rig.t
            while rig.t - t0 < 30_000_000 {
                let s = rig.inp(0xFF)
                if s & 0x40 != 0 { rig.out(0x7F, k < 256 ? payload[k] : 0x4E); k += 1 }
                else if s & 0x80 != 0 { break }
                rig.t += 6
            }
        }
        XCTAssertEqual(r.status, c.status)
        XCTAssertEqual(trd(r.b), trd(c.b))
        XCTAssertEqual(zx_beta_is_dirty(c.b, 0), 1)
        XCTAssertEqual(zx_beta_track_dirty(c.b, 0, 5, 0), 1)
        XCTAssertEqual(c.readSector(track: 5, sector: 7).data, payload)
    }

    func testBadStatesAreRejectedAndLeaveTheInterfaceUnchanged() {
        let r = ready()
        let good = save(r.b)
        let before = good
        for bad in [Array(good.prefix(good.count / 2)), Array(good.prefix(3)), [], Array("ZXBS".utf8) + [7]] {
            XCTAssertFalse(load(r.b, bad).0)
            XCTAssertEqual(save(r.b), before)
        }
        var corrupt = good
        corrupt[5] = 0xFF; corrupt[6] = 0xFF; corrupt[7] = 0xFF; corrupt[8] = 0xFF   // interleave out of range
        XCTAssertFalse(load(r.b, corrupt).0)
        XCTAssertEqual(save(r.b), before)
    }
}
