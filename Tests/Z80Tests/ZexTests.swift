import XCTest
import Z80

/// zexdoc / zexall (Frank Cringle / Yaze) run under a minimal CP/M shim.
/// They take a minute or two each in a release build, so they are opt-in:
///
///     ZEXALL=1 swift test -c release --filter Z80Tests.ZexTests
///
/// The .com binaries come from https://github.com/anotherlin/z80emu (testfiles/).
final class ZexTests: XCTestCase {

    private func runZex(_ name: String) throws {
        guard ProcessInfo.processInfo.environment["ZEXALL"] != nil else {
            throw XCTSkip("set ZEXALL=1 to run the (long) zexdoc/zexall exercisers; use -c release")
        }
        let program = try Data(contentsOf: resourceURL(name))
        let mem = UnsafeMutablePointer<UInt8>.allocate(capacity: 65536)
        mem.initialize(repeating: 0, count: 65536)
        defer { mem.deallocate() }
        program.withUnsafeBytes { raw in
            for (i, b) in raw.enumerated() { mem[0x100 + i] = b }
        }
        mem[5] = 0xC9   // RET: BDOS entry (calls are trapped before they execute)
        mem[0] = 0x76   // warm boot (program end) is detected via PC == 0

        var bus = Z80Bus()
        bus.ctx = UnsafeMutableRawPointer(mem)
        bus.fetch = { ctx, a in ctx!.assumingMemoryBound(to: UInt8.self)[Int(a)] }
        bus.read = { ctx, a in ctx!.assumingMemoryBound(to: UInt8.self)[Int(a)] }
        bus.write = { ctx, a, v in ctx!.assumingMemoryBound(to: UInt8.self)[Int(a)] = v }
        bus.in = { _, _ in 0xFF }
        bus.out = { _, _, _ in }
        let cpu = UnsafeMutablePointer<Z80>.allocate(capacity: 1)
        cpu.initialize(to: Z80())
        defer { cpu.deallocate() }
        z80_init(cpu, &bus)
        cpu.pointee.pc = 0x100
        cpu.pointee.sp = 0xFFF0

        var output = [UInt8]()
        var steps: UInt64 = 0
        let start = Date()
        while true {
            let pc = cpu.pointee.pc
            if pc == 5 {
                let fn = UInt8(cpu.pointee.bc & 0xFF)
                if fn == 2 {
                    output.append(UInt8(cpu.pointee.de & 0xFF))
                } else if fn == 9 {
                    var a = Int(cpu.pointee.de)
                    while mem[a & 0xFFFF] != 0x24 { output.append(mem[a & 0xFFFF]); a += 1 }
                }
            } else if pc == 0 {
                break
            }
            _ = z80_step(cpu)
            steps += 1
        }
        let text = String(decoding: output, as: UTF8.self)
        print(text)
        print(String(format: "%@: %llu instructions in %.1f s", name, steps, Date().timeIntervalSince(start)))
        XCTAssertFalse(text.contains("ERROR"), "\(name) reported errors")
        XCTAssertTrue(text.contains("Tests complete"))
        let ok = text.components(separatedBy: "OK\r\n").count - 1 + text.components(separatedBy: "OK\n").count - 1
        XCTAssertEqual(ok, 67, "\(name): expected 67 passing test groups")
    }

    func testZexdoc() throws { try runZex("zexdoc.com") }
    func testZexall() throws { try runZex("zexall.com") }
}
