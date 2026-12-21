import XCTest
import ZXBeta

/// Drives the Beta 128 through its ports with a fake T-state clock, the way
/// TR-DOS would.
final class Rig {
    let b: OpaquePointer
    var t: UInt64 = 5000
    var side0 = true
    var drive = 0

    init() {
        b = zx_beta_create()!
    }
    deinit { zx_beta_free(b) }

    @discardableResult func out(_ port: UInt16, _ v: UInt8) -> UInt8 {
        zx_beta_out(b, port, v, t); t += 11; return v
    }
    func inp(_ port: UInt16) -> UInt8 {
        let v = zx_beta_in(b, port, t); t += 11; return v
    }
    func sys() {
        out(0xFF, UInt8(0x3C | drive) & ~(side0 ? 0 : 0x10))
    }
    func power() {          // reset pulse then release, like TR-DOS
        out(0xFF, 0x38); out(0xFF, 0x3C)
        _ = waitIntrq()
        _ = inp(0x1F)
    }
    var status: UInt8 { inp(0x1F) }
    func cmd(_ c: UInt8) { out(0x1F, c) }
    var intrq: Bool { inp(0xFF) & 0x80 != 0 }
    var drq: Bool { inp(0xFF) & 0x40 != 0 }

    /// Waits for INTRQ polling port 0xFF; returns elapsed T-states.
    func waitIntrq(limit: UInt64 = 20_000_000, poll: UInt64 = 40) -> UInt64? {
        let t0 = t
        while t - t0 < limit {
            if intrq { return t - t0 }
            t += poll
        }
        return nil
    }
    /// Run a type I command to completion; returns final status.
    @discardableResult func runType1(_ c: UInt8) -> UInt8 {
        cmd(c)
        XCTAssertNotNil(waitIntrq())
        return status
    }
    func seek(_ trk: UInt8, verify: Bool = false) -> UInt8 {
        out(0x7F, trk)
        return runType1(0x10 | (verify ? 4 : 0))
    }

    /// Reads bytes via DRQ polling until INTRQ; returns data and the T-state
    /// at which each byte was first seen.
    func readStream(poll: UInt64 = 6, limit: UInt64 = 30_000_000) -> (data: [UInt8], times: [UInt64]) {
        var d = [UInt8](), ts = [UInt64]()
        let t0 = t
        while t - t0 < limit {
            let s = inp(0xFF)
            if s & 0x40 != 0 { ts.append(t); d.append(inp(0x7F)) }
            else if s & 0x80 != 0 { break }
            t += poll
        }
        return (d, ts)
    }
    func writeStream(_ bytes: [UInt8], pad: UInt8 = 0x4E, poll: UInt64 = 6, limit: UInt64 = 30_000_000) {
        var i = 0
        let t0 = t
        while t - t0 < limit {
            let s = inp(0xFF)
            if s & 0x40 != 0 { out(0x7F, i < bytes.count ? bytes[i] : pad); i += 1 }
            else if s & 0x80 != 0 { break }
            t += poll
        }
    }

    func readSector(track: UInt8, sector: UInt8, multi: Bool = false) -> (data: [UInt8], status: UInt8) {
        out(0x3F, track); out(0x5F, sector)
        cmd(multi ? 0x90 : 0x80)
        let r = readStream()
        let s = status
        return (r.data, s)
    }
    func writeSector(track: UInt8, sector: UInt8, data: [UInt8]) -> UInt8 {
        out(0x3F, track); out(0x5F, sector)
        cmd(0xA0)
        writeStream(data)
        return status
    }
}

func fillByte(_ logicalSector: Int, _ i: Int) -> UInt8 {
    UInt8(truncatingIfNeeded: logicalSector &* 13 &+ i &+ 1)
}

/// 640K TRD with recognizable sector contents and a disk-info sector.
func makeTRD(tracks logical: Int = 160) -> [UInt8] {
    var img = [UInt8](repeating: 0, count: logical * 4096)
    for l in 0..<(logical * 16) {
        for i in 0..<256 { img[l * 256 + i] = fillByte(l, i) }
    }
    if logical >= 1 {
        let info = 0x800
        img[info + 0xE1] = 0; img[info + 0xE2] = 1
        img[info + 0xE3] = logical == 160 ? 0x16 : (logical == 80 ? 0x17 : 0x19)
        img[info + 0xE7] = 0x10
    }
    return img
}

func insert(_ r: Rig, _ img: [UInt8], hint: String = "a.trd", drive: Int32 = 0) -> (ok: Bool, err: String) {
    var err = [CChar](repeating: 0, count: 128)
    let ok = img.withUnsafeBufferPointer { zx_beta_insert(r.b, drive, $0.baseAddress, $0.count, hint, &err, 128) }
    return (ok == 1, String(cString: err))
}

func crc16(_ bytes: [UInt8]) -> UInt16 {
    var crc: UInt16 = 0xFFFF
    for b in bytes {
        crc ^= UInt16(b) << 8
        for _ in 0..<8 { crc = (crc & 0x8000) != 0 ? (crc << 1) ^ 0x1021 : crc << 1 }
    }
    return crc
}
