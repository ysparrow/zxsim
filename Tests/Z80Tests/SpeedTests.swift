import XCTest
import Z80

/// Throughput check: a mixed instruction loop on a raw-memory bus with a
/// 48K-style contention callback installed. The CPU must run well above real
/// time (3.5 MHz); the bound asserted here is loose (10x) so unoptimised debug
/// builds (Swift callbacks at -Onone) on a busy machine do not flake. The measured figure is printed.
final class SpeedTests: XCTestCase {
    func testThroughput() {
        let mem = UnsafeMutablePointer<UInt8>.allocate(capacity: 65536)
        mem.initialize(repeating: 0, count: 65536)
        defer { mem.deallocate() }
        // org 0x8000:
        //  LD HL,9000 ; LD DE,A000 ; LD BC,0100 ; LDIR ; LD B,0 ; l2: ADD A,B ; INC HL ; DJNZ l2
        //  PUSH AF ; POP AF ; XOR C ; LD (9000),A ; LD A,(9001) ; CALL sub ; JP 8000 ; sub: RET
        let prog: [UInt8] = [0x21, 0x00, 0x90, 0x11, 0x00, 0xA0, 0x01, 0x00, 0x01, 0xED, 0xB0,
                             0x06, 0x00, 0x80, 0x23, 0x10, 0xFC,
                             0xF5, 0xF1, 0xA9, 0x32, 0x00, 0x90, 0x3A, 0x01, 0x90,
                             0xCD, 0x20, 0x80, 0xC3, 0x00, 0x80]
        for (i, b) in prog.enumerated() { mem[0x8000 + i] = b }
        mem[0x8020] = 0xC9

        var bus = Z80Bus()
        bus.ctx = UnsafeMutableRawPointer(mem)
        bus.fetch = { ctx, a in ctx!.assumingMemoryBound(to: UInt8.self)[Int(a)] }
        bus.read = { ctx, a in ctx!.assumingMemoryBound(to: UInt8.self)[Int(a)] }
        bus.write = { ctx, a, v in ctx!.assumingMemoryBound(to: UInt8.self)[Int(a)] = v }
        bus.in = { _, _ in 0xFF }
        bus.out = { _, _, _ in }
        bus.mem_delay = { _, a, t in
            // classic 6,5,4,3,2,1,0,0 pattern for 0x4000-0x7FFF during the 192 display lines
            if (a & 0xC000) != 0x4000 { return 0 }
            let f = t % 69888
            if f < 14335 || f >= 14335 + 192 * 224 { return 0 }
            let x = (f - 14335) % 224
            return x < 128 ? UInt32(6 - min(x % 8, 6)) : 0
        }
        let cpu = UnsafeMutablePointer<Z80>.allocate(capacity: 1)
        cpu.initialize(to: Z80())
        defer { cpu.deallocate() }
        z80_init(cpu, &bus)
        cpu.pointee.pc = 0x8000
        cpu.pointee.sp = 0xF000

        let frames: UInt32 = 5000                         // 100 emulated seconds
        let start = Date()
        var total: UInt64 = 0
        for _ in 0..<frames {
            cpu.pointee.tstates = 0
            _ = z80_run(cpu, 69888)
            total += UInt64(cpu.pointee.tstates)
        }
        let secs = Date().timeIntervalSince(start)
        let mts = Double(total) / secs / 1e6
        print(String(format: "Z80 speed: %.1f MT/s = %.0fx real time (%d frames in %.2f s)", mts, mts / 3.5, frames, secs))
        XCTAssertGreaterThan(mts / 3.5, 10)
    }
}
