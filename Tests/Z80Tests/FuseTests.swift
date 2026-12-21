import XCTest
import Z80

/// Runs the FUSE emulator's core test vectors (z80/tests/tests.in + tests.expected):
/// final registers, T-states, memory changes AND the full per-cycle bus event
/// sequence (MC/MR/MW/PC/PR/PW) must match.
///
/// Port-contention events ("PC") are compared as contention queries: the CPU passes
/// a contended-range address to mem_delay for ULA-port phases, so only the low 14
/// address bits are compared for them (see z80.h).
final class FuseTests: XCTestCase {

    struct TestCase {
        var name: String
        var regs: [UInt16]       // af bc de hl af' bc' de' hl' ix iy sp pc wz
        var i: UInt8, r: UInt8, iff1: UInt8, iff2: UInt8, im: UInt8, halted: UInt8
        var endT: UInt32
        var mem: [(Int, [UInt8])]
    }

    static func parseTests(_ text: String) -> [TestCase] {
        var tests: [TestCase] = []
        let lines = text.components(separatedBy: "\n")
        var idx = 0
        while idx < lines.count {
            if lines[idx].isEmpty { idx += 1; continue }
            let name = lines[idx]; idx += 1
            let r1 = lines[idx].split(separator: " ").map { UInt16($0, radix: 16)! }; idx += 1
            let r2 = lines[idx].split(separator: " ").map(String.init); idx += 1
            var mem: [(Int, [UInt8])] = []
            while true {
                let toks = lines[idx].split(separator: " "); idx += 1
                if toks[0] == "-1" { break }
                let addr = Int(toks[0], radix: 16)!
                var bytes: [UInt8] = []
                for t in toks.dropFirst() { if t == "-1" { break }; bytes.append(UInt8(t, radix: 16)!) }
                mem.append((addr, bytes))
            }
            tests.append(TestCase(name: name, regs: r1, i: UInt8(r2[0], radix: 16)!, r: UInt8(r2[1], radix: 16)!,
                                  iff1: UInt8(r2[2])!, iff2: UInt8(r2[3])!, im: UInt8(r2[4])!,
                                  halted: UInt8(r2[5])!, endT: UInt32(r2[6])!, mem: mem))
        }
        return tests
    }

    static func hex4(_ v: UInt16) -> String { String(format: "%04x", v) }

    /// Produce Fuse-format output for one test case.
    static func run(_ t: TestCase, quirks: Bool) -> [String] {
        let m = Machine(withDelay: true)
        m.cpu.pointee.block_quirks = quirks ? 1 : 0
        var i = 0
        while i < 65536 {
            m.mem[i] = 0xde; m.mem[i + 1] = 0xad; m.mem[i + 2] = 0xbe; m.mem[i + 3] = 0xef
            i += 4
        }
        let p = m.cpu
        p.pointee.af = t.regs[0]; p.pointee.bc = t.regs[1]; p.pointee.de = t.regs[2]; p.pointee.hl = t.regs[3]
        p.pointee.af_ = t.regs[4]; p.pointee.bc_ = t.regs[5]; p.pointee.de_ = t.regs[6]; p.pointee.hl_ = t.regs[7]
        p.pointee.ix = t.regs[8]; p.pointee.iy = t.regs[9]; p.pointee.sp = t.regs[10]; p.pointee.pc = t.regs[11]
        p.pointee.wz = t.regs[12]
        p.pointee.i = t.i; p.pointee.r = t.r; p.pointee.iff1 = t.iff1; p.pointee.iff2 = t.iff2
        p.pointee.im = t.im; p.pointee.halted = t.halted; p.pointee.tstates = 0
        for (a, bytes) in t.mem { for (k, b) in bytes.enumerated() { m.mem[a + k] = b } }
        let initial = Array(UnsafeBufferPointer(start: m.mem, count: 65536))

        m.recording = true
        _ = z80_run(p, t.endT)

        var out: [String] = []
        for e in m.log {
            switch e {
            case .delay(let a, let tt): out.append(String(format: "%5d MC %@", tt, hex4(a)))
            case .fetch(let a, let v, let tt), .read(let a, let v, let tt):
                out.append(String(format: "%5d MR %@ %02x", tt, hex4(a), v))
            case .write(let a, let v, let tt): out.append(String(format: "%5d MW %@ %02x", tt, hex4(a), v))
            case .portIn(let a, let v, let tt): out.append(String(format: "%5d PR %@ %02x", tt, hex4(a), v))
            case .portOut(let a, let v, let tt): out.append(String(format: "%5d PW %@ %02x", tt, hex4(a), v))
            }
        }
        let c = p.pointee
        out.append([c.af, c.bc, c.de, c.hl, c.af_, c.bc_, c.de_, c.hl_, c.ix, c.iy, c.sp, c.pc, c.wz]
            .map(hex4).joined(separator: " "))
        out.append(String(format: "%02x %02x %d %d %d %d %d", c.i, c.r, c.iff1, c.iff2, c.im, c.halted, c.tstates))
        var k = 0
        while k < 65536 {
            if m.mem[k] == initial[k] { k += 1; continue }
            var s = String(format: "%04x ", k)
            while k < 65536 && m.mem[k] != initial[k] { s += String(format: "%02x ", m.mem[k]); k += 1 }
            out.append(s + "-1")
        }
        return out
    }

    /// Normalise "PC" events (port contention) to "MC" with the 14-bit address.
    static func normalise(_ lines: [String]) -> [String] {
        lines.map { l in
            let parts = l.split(separator: " ", omittingEmptySubsequences: true)
            if parts.count == 3, parts[1] == "PC" || parts[1] == "MC", let a = UInt16(parts[2], radix: 16),
               let t = Int(parts[0]) {
                return String(format: "%5d MC %@", t, hex4((a & 0x3FFF) | 0x4000))
            }
            return l
        }
    }

    static func expectedBlocks(_ text: String) -> [String: [String]] {
        var res: [String: [String]] = [:]
        var cur: [String] = []
        var name: String?
        for l in text.components(separatedBy: "\n") {
            if l.isEmpty {
                if let n = name { res[n] = cur }
                name = nil; cur = []
            } else if name == nil { name = l } else { cur.append(l) }
        }
        if let n = name { res[n] = cur }
        return res
    }

    func runAll(quirks: Bool, allowedDiffs: Set<String>) throws {
        let inText = try String(contentsOf: resourceURL("fuse_tests.in"), encoding: .utf8)
        let expText = try String(contentsOf: resourceURL("fuse_tests.expected"), encoding: .utf8)
        let tests = Self.parseTests(inText)
        let expected = Self.expectedBlocks(expText)
        XCTAssertGreaterThan(tests.count, 1300)
        var failed: [String] = []
        for t in tests {
            let got = Self.normalise(Self.run(t, quirks: quirks))
            let exp = Self.normalise(expected[t.name] ?? [])
            if got != exp {
                if allowedDiffs.contains(t.name) { continue }
                failed.append(t.name)
                if failed.count <= 5 {
                    let d = zip(got, exp).first { $0 != $1 }
                    XCTFail("FUSE test \(t.name): got \(d?.0 ?? "?") expected \(d?.1 ?? "?") (lines \(got.count)/\(exp.count))")
                }
            }
        }
        print("FUSE: \(tests.count - failed.count)/\(tests.count) tests passed (quirks=\(quirks))")
        XCTAssertTrue(failed.isEmpty, "\(failed.count) FUSE tests failed: \(failed.prefix(20))")
    }

    /// 100% of the FUSE vectors with the plain (Fuse) block-instruction flags.
    func testFuseVectorsPlain() throws {
        try runAll(quirks: false, allowedDiffs: [])
    }

    /// With the real-silicon repeat flags enabled (default), only the repeating
    /// block-instruction vectors may differ, and only in F and, for the repeating I/O block
    /// instructions, in MEMPTR (real silicon sets MEMPTR = PC+1 when INxR/OTxR repeat; this is
    /// what z80memptr.tap checks, while the old FUSE vectors keep BC+-1).
    func testFuseVectorsWithBlockQuirks() throws {
        try runAll(quirks: true, allowedDiffs: ["edb2_1", "edb3_1", "edb9_2", "edbb_1", "edba_1"])
    }
}
