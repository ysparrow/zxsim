import XCTest
import Z80

/// Bus event recorded by `Machine` when `recording` is on.
enum Ev: Equatable {
    case delay(UInt16, UInt32)          // mem_delay(addr, tstate)
    case fetch(UInt16, UInt8, UInt32)   // addr, value, tstates at callback
    case read(UInt16, UInt8, UInt32)
    case write(UInt16, UInt8, UInt32)
    case portIn(UInt16, UInt8, UInt32)
    case portOut(UInt16, UInt8, UInt32)
}

/// A flat 64K machine around one Z80 instance. All callbacks go through `ctx`
/// (no globals), so several machines can coexist.
final class Machine {
    let cpu = UnsafeMutablePointer<Z80>.allocate(capacity: 1)
    let mem = UnsafeMutablePointer<UInt8>.allocate(capacity: 65536)
    var recording = false
    var log: [Ev] = []
    /// value returned by IN; default: high byte of the port (like the Fuse harness)
    var portIn: (UInt16) -> UInt8 = { UInt8($0 >> 8) }
    var delayFn: ((UInt16, UInt32) -> UInt32)?
    var outs: [(UInt16, UInt8)] = []

    init(withDelay: Bool = false) {
        mem.initialize(repeating: 0, count: 65536)
        cpu.initialize(to: Z80())
        var bus = Z80Bus()
        bus.ctx = Unmanaged.passUnretained(self).toOpaque()
        bus.fetch = { ctx, a in
            let m = Unmanaged<Machine>.fromOpaque(ctx!).takeUnretainedValue()
            let v = m.mem[Int(a)]
            if m.recording { m.log.append(.fetch(a, v, m.cpu.pointee.tstates)) }
            return v
        }
        bus.read = { ctx, a in
            let m = Unmanaged<Machine>.fromOpaque(ctx!).takeUnretainedValue()
            let v = m.mem[Int(a)]
            if m.recording { m.log.append(.read(a, v, m.cpu.pointee.tstates)) }
            return v
        }
        bus.write = { ctx, a, v in
            let m = Unmanaged<Machine>.fromOpaque(ctx!).takeUnretainedValue()
            if m.recording { m.log.append(.write(a, v, m.cpu.pointee.tstates)) }
            m.mem[Int(a)] = v
        }
        bus.in = { ctx, p in
            let m = Unmanaged<Machine>.fromOpaque(ctx!).takeUnretainedValue()
            let v = m.portIn(p)
            if m.recording { m.log.append(.portIn(p, v, m.cpu.pointee.tstates)) }
            return v
        }
        bus.out = { ctx, p, v in
            let m = Unmanaged<Machine>.fromOpaque(ctx!).takeUnretainedValue()
            m.outs.append((p, v))
            if m.recording { m.log.append(.portOut(p, v, m.cpu.pointee.tstates)) }
        }
        if withDelay {
            bus.mem_delay = { ctx, a, t in
                let m = Unmanaged<Machine>.fromOpaque(ctx!).takeUnretainedValue()
                if m.recording { m.log.append(.delay(a, t)) }
                return m.delayFn?(a, t) ?? 0
            }
        }
        z80_init(cpu, &bus)
    }

    deinit {
        cpu.deallocate()
        mem.deallocate()
    }

    var c: Z80 {
        get { cpu.pointee }
        set { cpu.pointee = newValue }
    }

    func load(_ bytes: [UInt8], at addr: Int = 0) {
        for (i, b) in bytes.enumerated() { mem[(addr + i) & 0xFFFF] = b }
    }

    /// Execute `n` instructions; returns the total T-states.
    @discardableResult
    func step(_ n: Int = 1) -> UInt32 {
        var t: UInt32 = 0
        for _ in 0..<n { t += z80_step(cpu) }
        return t
    }

    /// Run a program at `org` until PC reaches `org + bytes.count` (or maxSteps).
    func run(_ bytes: [UInt8], at org: Int = 0x8000, maxSteps: Int = 100_000) {
        load(bytes, at: org)
        cpu.pointee.pc = UInt16(org)
        var n = 0
        while Int(cpu.pointee.pc) != org + bytes.count && n < maxSteps {
            _ = z80_step(cpu)
            n += 1
        }
    }

    // register helpers
    var a: UInt8 { get { UInt8(cpu.pointee.af >> 8) } set { cpu.pointee.af = (cpu.pointee.af & 0xFF) | UInt16(newValue) << 8 } }
    var f: UInt8 { get { UInt8(cpu.pointee.af & 0xFF) } set { cpu.pointee.af = (cpu.pointee.af & 0xFF00) | UInt16(newValue) } }
    var b: UInt8 { get { UInt8(cpu.pointee.bc >> 8) } set { cpu.pointee.bc = (cpu.pointee.bc & 0xFF) | UInt16(newValue) << 8 } }
    var cc: UInt8 { get { UInt8(cpu.pointee.bc & 0xFF) } set { cpu.pointee.bc = (cpu.pointee.bc & 0xFF00) | UInt16(newValue) } }
}

/// Flag bit masks
enum Fl {
    static let c: UInt8 = 0x01, n: UInt8 = 0x02, p: UInt8 = 0x04, x: UInt8 = 0x08
    static let h: UInt8 = 0x10, y: UInt8 = 0x20, z: UInt8 = 0x40, s: UInt8 = 0x80
}

func resourceURL(_ name: String, file: StaticString = #filePath) -> URL {
    URL(fileURLWithPath: "\(file)").deletingLastPathComponent()
        .appendingPathComponent("Resources").appendingPathComponent(name)
}
