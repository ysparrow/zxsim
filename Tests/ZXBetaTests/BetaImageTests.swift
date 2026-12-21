import XCTest
import ZXBeta

final class BetaImageTests: XCTestCase {
    func makeSCL(corruptSum: Bool = false) -> ([UInt8], [[UInt8]]) {
        var s = Array("SINCLAIR".utf8)
        s.append(2)
        func hdr(_ name: String, _ ty: UInt8, _ start: UInt16, _ len: UInt16, _ secs: UInt8) -> [UInt8] {
            var h = Array(name.utf8)
            while h.count < 8 { h.append(0x20) }
            h += [ty, UInt8(start & 0xFF), UInt8(start >> 8), UInt8(len & 0xFF), UInt8(len >> 8), secs]
            return h
        }
        s += hdr("FILE1", 0x42, 0x1234, 300, 2)
        s += hdr("CODE", 0x43, 0x8000, 600, 3)
        var files = [[UInt8]]()
        files.append((0..<512).map { UInt8(truncatingIfNeeded: $0 &+ 1) })
        files.append((0..<768).map { UInt8(truncatingIfNeeded: $0 &* 5 &+ 2) })
        for f in files { s += f }
        var sum: UInt32 = 0
        for b in s { sum = sum &+ UInt32(b) }
        if corruptSum { sum ^= 0x55 }
        s += [UInt8(sum & 0xFF), UInt8((sum >> 8) & 0xFF), UInt8((sum >> 16) & 0xFF), UInt8(sum >> 24)]
        return (s, files)
    }

    func export(_ r: Rig) -> [UInt8] {
        let n = zx_beta_export_trd(r.b, 0, nil, 0)
        var out = [UInt8](repeating: 0, count: n)
        _ = zx_beta_export_trd(r.b, 0, &out, n)
        return out
    }

    func testSCLToTRDStructure() {
        let r = Rig()
        let (scl, files) = makeSCL()
        let res = insert(r, scl, hint: "game.scl")
        XCTAssertTrue(res.ok); XCTAssertEqual(res.err, "", "good checksum gives no warning")
        let t = export(r)
        XCTAssertEqual(t.count, 655360)
        // catalog entry 0
        XCTAssertEqual(Array(t[0..<8]), Array("FILE1   ".utf8))
        XCTAssertEqual(t[8], 0x42)
        XCTAssertEqual(Int(t[9]) | Int(t[10]) << 8, 0x1234)
        XCTAssertEqual(Int(t[11]) | Int(t[12]) << 8, 300)
        XCTAssertEqual(t[13], 2); XCTAssertEqual(t[14], 0); XCTAssertEqual(t[15], 1)
        // entry 1 follows right after
        XCTAssertEqual(Array(t[16..<20]), Array("CODE".utf8))
        XCTAssertEqual(t[16 + 8], 0x43)
        XCTAssertEqual(t[16 + 13], 3); XCTAssertEqual(t[16 + 14], 2); XCTAssertEqual(t[16 + 15], 1)
        XCTAssertEqual(t[32], 0, "end of catalog")
        // file data at track 1 (logical sector 16..)
        XCTAssertEqual(Array(t[4096..<4096 + 512]), files[0])
        XCTAssertEqual(Array(t[4096 + 512..<4096 + 512 + 768]), files[1])
        // disk info sector (track 0 sector 9)
        let i = 0x800
        XCTAssertEqual(t[i + 0xE1], 5)      // first free sector (16+5 = 21 -> track 1 sector 5)
        XCTAssertEqual(t[i + 0xE2], 1)      // first free track
        XCTAssertEqual(t[i + 0xE3], 0x16)
        XCTAssertEqual(t[i + 0xE4], 2)      // files
        XCTAssertEqual(Int(t[i + 0xE5]) | Int(t[i + 0xE6]) << 8, 2560 - 21)
        XCTAssertEqual(t[i + 0xE7], 0x10)
        XCTAssertEqual(t[i + 0xEA], 0x20)
        XCTAssertEqual(t[i + 0xF4], 0)
        XCTAssertEqual(Array(t[i + 0xF5..<i + 0xFD]), Array("        ".utf8))
        // geometry
        var c: Int32 = 0, s: Int32 = 0
        _ = zx_beta_geometry(r.b, 0, &c, &s)
        XCTAssertEqual(c, 80); XCTAssertEqual(s, 2)
    }

    func testSCLChecksumWarning() {
        let r = Rig()
        let res = insert(r, makeSCL(corruptSum: true).0, hint: "x.scl")
        XCTAssertTrue(res.ok)
        XCTAssertTrue(res.err.contains("checksum"), res.err)
        XCTAssertEqual(zx_beta_has_disk(r.b, 0), 1)
    }

    func testSCLReadThroughFDC() {
        let r = Rig()
        let (scl, files) = makeSCL()
        XCTAssertTrue(insert(r, scl, hint: "g.scl").ok)
        r.power()
        _ = r.seek(0)
        // catalog sector 1
        let cat = r.readSector(track: 0, sector: 1)
        XCTAssertEqual(Array(cat.data[0..<5]), Array("FILE1".utf8))
        // info sector via TR-DOS-style read of track 0 sector 9
        let info = r.readSector(track: 0, sector: 9)
        XCTAssertEqual(info.data[0xE3], 0x16)
        XCTAssertEqual(info.data[0xE7], 0x10)
        XCTAssertEqual(info.data[0xE4], 2)
        // file 2 starts at track 1 sector index 2 -> sector number 3
        // TR-DOS logical track 1 = cylinder 0, side 1 (TRD files interleave sides)
        r.side0 = false; r.sys()
        let f = r.readSector(track: 0, sector: 3)
        XCTAssertEqual(f.data, Array(files[1][0..<256]))
    }

    func testBadSCL() {
        let r = Rig()
        var s = Array("SINCLAIR".utf8); s.append(3)   // header says 3 files, no headers present
        XCTAssertFalse(insert(r, s, hint: "x.scl").ok)
        XCTAssertFalse(insert(r, Array("SINCLAIR".utf8), hint: "x.scl").ok)
        XCTAssertTrue(insert(r, Array("SINCLAIR".utf8) + [0], hint: "x.scl").ok, "empty SCL is valid")
    }

    func testTRDExportRoundTrip() {
        let r = Rig()
        let img = makeTRD()
        XCTAssertTrue(insert(r, img).ok)
        XCTAssertEqual(export(r), img)
        zx_beta_eject(r.b, 0)
        XCTAssertEqual(zx_beta_has_disk(r.b, 0), 0)
        // 40-track SS image
        let ss = makeTRD(tracks: 40)
        XCTAssertTrue(insert(r, ss).ok)
        XCTAssertEqual(export(r), ss)
    }

    func testInterleaveOption() {
        let r = Rig()
        XCTAssertTrue(insert(r, makeTRD()).ok)      // default interleave 2
        r.power()
        r.cmd(0xC0)
        // Collect physical order via repeated read address
        func order(_ r: Rig) -> [UInt8] {
            var o = [UInt8]()
            var t0 = r.t
            for _ in 0..<16 {
                r.cmd(0xC0); let d = r.readStream().data
                o.append(d[2]); _ = t0; t0 = r.t
                r.t += 112 * 360 - 1500     // skip roughly one sector
            }
            return o
        }
        let o2 = order(r)
        XCTAssertFalse(o2.isEmpty)
        zx_beta_set_interleave(r.b, 1)
        XCTAssertTrue(insert(r, makeTRD()).ok)
        let o1 = order(r)
        XCTAssertFalse(o1.isEmpty)
        // With interleave 1 consecutive IDs ascend by one (mod 16).
        var asc = 0
        for i in 1..<o1.count where Int(o1[i]) == Int(o1[i - 1]) % 16 + 1 { asc += 1 }
        XCTAssertGreaterThan(asc, 8)
        var asc2 = 0
        for i in 1..<o2.count where Int(o2[i]) == Int(o2[i - 1]) % 16 + 1 { asc2 += 1 }
        XCTAssertLessThan(asc2, asc)
    }
}
