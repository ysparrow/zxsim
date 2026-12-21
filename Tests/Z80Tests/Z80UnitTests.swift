import XCTest
import Z80

/// Focused unit tests: flags, DAA, block ops, interrupts, HALT, EI delay, R, MEMPTR,
/// prefixes and bus timing/callback conventions.
final class Z80UnitTests: XCTestCase {

    // MARK: - helpers
    func machine(_ code: [UInt8], at org: Int = 0x8000, delay: Bool = false) -> Machine {
        let m = Machine(withDelay: delay)
        m.load(code, at: org)
        m.cpu.pointee.pc = UInt16(org)
        m.cpu.pointee.sp = 0xF000
        return m
    }

    // MARK: - basic flags
    func testAddFlags() {
        let m = machine([0xC6, 0x01])             // ADD A,1
        m.a = 0x7F; m.f = 0
        m.step()
        XCTAssertEqual(m.a, 0x80)
        XCTAssertEqual(m.f, Fl.s | Fl.h | Fl.p)   // overflow, half carry
        let m2 = machine([0xC6, 0xFF])            // ADD A,FF
        m2.a = 0x01; m2.f = 0
        m2.step()
        XCTAssertEqual(m2.a, 0)
        XCTAssertEqual(m2.f, Fl.z | Fl.h | Fl.c)
    }

    func testSubCpFlags() {
        let m = machine([0xD6, 0x01])             // SUB 1
        m.a = 0x80; m.f = 0
        m.step()
        XCTAssertEqual(m.a, 0x7F)
        XCTAssertEqual(m.f, Fl.h | Fl.p | Fl.n | Fl.x | Fl.y)
        let m2 = machine([0xFE, 0x28])            // CP 0x28: X/Y come from the operand
        m2.a = 0x28; m2.f = 0
        m2.step()
        XCTAssertEqual(m2.a, 0x28)
        XCTAssertEqual(m2.f, Fl.z | Fl.n | Fl.x | Fl.y)
    }

    func testIncDecKeepCarry() {
        let m = machine([0x3C, 0x3D])             // INC A ; DEC A
        m.a = 0x7F; m.f = Fl.c
        m.step()
        XCTAssertEqual(m.f, Fl.c | Fl.s | Fl.h | Fl.p)
        m.step()
        XCTAssertEqual(m.a, 0x7F)
        XCTAssertEqual(m.f, Fl.c | Fl.h | Fl.p | Fl.n | Fl.x | Fl.y)
    }

    func testNeg() {
        let m = machine([0xED, 0x44])
        m.a = 0x80; m.f = 0
        m.step()
        XCTAssertEqual(m.a, 0x80)
        XCTAssertEqual(m.f, Fl.s | Fl.p | Fl.n | Fl.c)
        let m2 = machine([0xED, 0x7C])             // undocumented NEG mirror
        m2.a = 1
        XCTAssertEqual(m2.step(), 8)
        XCTAssertEqual(m2.a, 0xFF)
    }

    func testLogicFlags() {
        let m = machine([0xE6, 0xF0, 0xF6, 0x01, 0xEE, 0xFF])  // AND F0; OR 01; XOR FF
        m.a = 0x3F; m.f = 0xFF
        m.step()
        XCTAssertEqual(m.a, 0x30)
        XCTAssertEqual(m.f, Fl.h | Fl.y | Fl.p)    // 0x30: X=0,Y=1, even parity, H set
        m.step()
        XCTAssertEqual(m.a, 0x31)
        XCTAssertEqual(m.f, Fl.y)                  // odd parity... 0x31 has 3 bits
        m.step()
        XCTAssertEqual(m.a, 0xCE)
        XCTAssertEqual(m.f, Fl.s | Fl.x)           // 0xCE: S, X(bit3), five bits set = odd parity
    }

    func testRotatesA() {
        let m = machine([0x07, 0x0F, 0x17, 0x1F])  // RLCA RRCA RLA RRA
        m.a = 0x81; m.f = Fl.s | Fl.z | Fl.p
        m.step()
        XCTAssertEqual(m.a, 0x03)
        XCTAssertEqual(m.f & Fl.c, Fl.c)
        XCTAssertEqual(m.f & (Fl.s | Fl.z | Fl.p), Fl.s | Fl.z | Fl.p)  // preserved
        m.step()
        XCTAssertEqual(m.a, 0x81)
        m.f = Fl.c
        m.step()
        XCTAssertEqual(m.a, 0x03)
        XCTAssertEqual(m.f & Fl.c, Fl.c)
        m.step()
        XCTAssertEqual(m.a, 0x81)
    }

    func testAdc16Sbc16() {
        let m = machine([0xED, 0x4A, 0xED, 0x42])  // ADC HL,BC ; SBC HL,BC
        m.cpu.pointee.hl = 0x7FFF; m.cpu.pointee.bc = 0x0000; m.f = Fl.c
        XCTAssertEqual(m.step(), 15)
        XCTAssertEqual(m.cpu.pointee.hl, 0x8000)
        XCTAssertEqual(m.f, Fl.s | Fl.h | Fl.p)
        XCTAssertEqual(m.cpu.pointee.wz, 0x8000)  // HL(before)+1
        m.f = 0
        m.cpu.pointee.hl = 0x8000; m.cpu.pointee.bc = 0x0001
        m.step()
        XCTAssertEqual(m.cpu.pointee.hl, 0x7FFF)
        XCTAssertEqual(m.f, Fl.h | Fl.p | Fl.n | Fl.x | Fl.y)   // 0x7F high byte: bits 3,5 set
    }

    // MARK: - DAA (exhaustive against an independent reference)
    func daaReference(_ a: UInt8, _ f: UInt8) -> (UInt8, UInt8) {
        let lo = a & 0x0F
        var diff: UInt8 = 0
        if f & Fl.h != 0 || lo > 9 { diff |= 0x06 }
        var carry = f & Fl.c != 0
        if carry || a > 0x99 { diff |= 0x60; carry = true }
        let sub = f & Fl.n != 0
        let r = sub ? a &- diff : a &+ diff
        var nf: UInt8 = (r & (Fl.s | Fl.x | Fl.y)) | (r == 0 ? Fl.z : 0) | (sub ? Fl.n : 0) | (carry ? Fl.c : 0)
        if r.nonzeroBitCount % 2 == 0 { nf |= Fl.p }
        let hset = sub ? (f & Fl.h != 0 && lo < 6) : (lo > 9)
        if hset { nf |= Fl.h }
        return (r, nf)
    }

    func testDAAExhaustive() {
        let m = machine([0x27])
        for a in 0...255 {
            for f in 0...255 {
                m.cpu.pointee.pc = 0x8000
                m.a = UInt8(a); m.f = UInt8(f)
                m.step()
                let (ra, rf) = daaReference(UInt8(a), UInt8(f))
                if m.a != ra || m.f != rf {
                    XCTFail(String(format: "DAA a=%02x f=%02x -> %02x/%02x expected %02x/%02x", a, f, m.a, m.f, ra, rf))
                    return
                }
            }
        }
    }

    func testDAABcdArithmetic() {
        func bcd(_ v: Int) -> UInt8 { UInt8((v / 10) << 4 | (v % 10)) }
        let add = machine([0x80, 0x27])       // ADD A,B ; DAA
        let sub = machine([0x90, 0x27])       // SUB B ; DAA
        for x in 0..<100 {
            for y in 0..<100 {
                add.cpu.pointee.pc = 0x8000; add.a = bcd(x); add.b = bcd(y); add.f = 0
                add.step(2)
                XCTAssertEqual(add.a, bcd((x + y) % 100))
                XCTAssertEqual(add.f & Fl.c != 0, x + y >= 100)
                sub.cpu.pointee.pc = 0x8000; sub.a = bcd(x); sub.b = bcd(y); sub.f = 0
                sub.step(2)
                XCTAssertEqual(sub.a, bcd((x - y + 100) % 100))
                XCTAssertEqual(sub.f & Fl.c != 0, x < y)
            }
        }
    }

    // MARK: - block instructions
    func testLDIR() {
        let m = machine([0xED, 0xB0])
        for i in 0..<5 { m.mem[0x9000 + i] = UInt8(0x10 + i) }
        m.cpu.pointee.hl = 0x9000; m.cpu.pointee.de = 0xA000; m.cpu.pointee.bc = 5
        m.cpu.pointee.block_quirks = 0
        var t: UInt32 = 0
        var n = 0
        while m.cpu.pointee.bc != 0 { t += m.step(); n += 1 }
        XCTAssertEqual(n, 5)
        XCTAssertEqual(t, 4 * 21 + 16)
        for i in 0..<5 { XCTAssertEqual(m.mem[0xA000 + i], UInt8(0x10 + i)) }
        XCTAssertEqual(m.cpu.pointee.hl, 0x9005)
        XCTAssertEqual(m.cpu.pointee.de, 0xA005)
        XCTAssertEqual(m.cpu.pointee.pc, 0x8002)
        XCTAssertEqual(m.f & (Fl.p | Fl.h | Fl.n), 0)
    }

    func testLDDRBackwards() {
        let m = machine([0xED, 0xB8])
        for i in 0..<3 { m.mem[0x9000 - i] = UInt8(0x40 + i) }
        m.cpu.pointee.hl = 0x9000; m.cpu.pointee.de = 0xA000; m.cpu.pointee.bc = 3
        while m.cpu.pointee.bc != 0 { m.step() }
        for i in 0..<3 { XCTAssertEqual(m.mem[0xA000 - i], UInt8(0x40 + i)) }
        XCTAssertEqual(m.cpu.pointee.hl, 0x8FFD)
    }

    func testLDIRRepeatXYFromPC() {
        // At 0x2800 the repeat flags get X/Y from PC's high byte (0x28); data+A has bits 3,1 clear.
        func run(quirks: UInt8) -> UInt8 {
            let m = machine([0xED, 0xB0], at: 0x2800)
            m.mem[0x9000] = 0; m.a = 0
            m.cpu.pointee.hl = 0x9000; m.cpu.pointee.de = 0xA000; m.cpu.pointee.bc = 2
            m.cpu.pointee.block_quirks = quirks
            m.step()      // first iteration, repeats
            XCTAssertEqual(m.cpu.pointee.pc, 0x2800)
            XCTAssertEqual(m.cpu.pointee.wz, 0x2801)
            return m.f
        }
        XCTAssertEqual(run(quirks: 0) & (Fl.x | Fl.y), 0)
        XCTAssertEqual(run(quirks: 1) & (Fl.x | Fl.y), Fl.x | Fl.y)
    }

    func testCPIR() {
        let m = machine([0xED, 0xB1])
        let data: [UInt8] = [1, 2, 3, 0x33, 5, 6]
        for (i, b) in data.enumerated() { m.mem[0x9000 + i] = b }
        m.a = 0x33
        m.cpu.pointee.hl = 0x9000; m.cpu.pointee.bc = 6
        var t: UInt32 = 0
        repeat { t += m.step() } while m.cpu.pointee.pc == 0x8000
        XCTAssertEqual(t, 3 * 21 + 16)
        XCTAssertEqual(m.cpu.pointee.hl, 0x9004)
        XCTAssertEqual(m.cpu.pointee.bc, 2)
        XCTAssertNotEqual(m.f & Fl.z, 0)
        XCTAssertNotEqual(m.f & Fl.p, 0)
        XCTAssertNotEqual(m.f & Fl.n, 0)
    }

    func testINIRandOTIR() {
        let m = machine([0xED, 0xB2, 0xED, 0xB3])
        var next: UInt8 = 0x50
        m.portIn = { _ in next += 1; return next }
        m.cpu.pointee.hl = 0x9000; m.cpu.pointee.bc = 0x0310   // B=3, C=0x10
        var t: UInt32 = 0
        repeat { t += m.step() } while m.cpu.pointee.pc == 0x8000
        XCTAssertEqual(t, 2 * 21 + 16)
        XCTAssertEqual([m.mem[0x9000], m.mem[0x9001], m.mem[0x9002]], [0x51, 0x52, 0x53])
        XCTAssertEqual(m.b, 0)
        XCTAssertNotEqual(m.f & Fl.z, 0)
        // OTIR the same bytes back out
        m.cpu.pointee.hl = 0x9000; m.cpu.pointee.bc = 0x0320
        t = 0
        repeat { t += m.step() } while m.cpu.pointee.pc == 0x8002
        XCTAssertEqual(t, 2 * 21 + 16)
        XCTAssertEqual(m.outs.map { $0.1 }, [0x51, 0x52, 0x53])
        XCTAssertEqual(m.outs.map { $0.0 }, [0x0220, 0x0120, 0x0020])   // B is decremented before the port is put out
    }

    // MARK: - interrupts, HALT, EI delay
    func testIM1Interrupt() {
        let m = machine([0x00, 0x00])
        m.cpu.pointee.iff1 = 1; m.cpu.pointee.iff2 = 1; m.cpu.pointee.im = 1
        m.cpu.pointee.r = 5
        m.mem[0x38] = 0x00
        z80_set_int(m.cpu, 1)
        XCTAssertEqual(m.step(), 13)
        XCTAssertEqual(m.cpu.pointee.pc, 0x38)
        XCTAssertEqual(m.cpu.pointee.sp, 0xEFFE)
        XCTAssertEqual(m.mem[0xEFFF], 0x80); XCTAssertEqual(m.mem[0xEFFE], 0x00)
        XCTAssertEqual(m.cpu.pointee.iff1, 0); XCTAssertEqual(m.cpu.pointee.iff2, 0)
        XCTAssertEqual(m.cpu.pointee.r, 6)
        XCTAssertEqual(m.cpu.pointee.wz, 0x38)
    }

    func testIM2Interrupt() {
        let m = machine([0x00])
        m.cpu.pointee.iff1 = 1; m.cpu.pointee.iff2 = 1; m.cpu.pointee.im = 2
        m.cpu.pointee.i = 0x90
        m.cpu.pointee.data_bus = 0x20
        m.mem[0x9020] = 0x34; m.mem[0x9021] = 0x12
        z80_set_int(m.cpu, 1)
        XCTAssertEqual(m.step(), 19)
        XCTAssertEqual(m.cpu.pointee.pc, 0x1234)
        // default data bus is 0xFF
        let m2 = machine([0x00])
        m2.cpu.pointee.iff1 = 1; m2.cpu.pointee.im = 2; m2.cpu.pointee.i = 0x90
        m2.mem[0x90FF] = 0x78; m2.mem[0x9100] = 0x56
        z80_set_int(m2.cpu, 1)
        m2.step()
        XCTAssertEqual(m2.cpu.pointee.pc, 0x5678)
    }

    func testIM0Interrupt() {
        let m = machine([0x00])
        m.cpu.pointee.iff1 = 1; m.cpu.pointee.im = 0
        z80_set_int(m.cpu, 1)
        XCTAssertEqual(m.step(), 13)
        XCTAssertEqual(m.cpu.pointee.pc, 0x38)
        let m2 = machine([0x00])
        m2.cpu.pointee.iff1 = 1; m2.cpu.pointee.im = 0; m2.cpu.pointee.data_bus = 0xD7  // RST 10h
        z80_set_int(m2.cpu, 1)
        m2.step()
        XCTAssertEqual(m2.cpu.pointee.pc, 0x10)
    }

    func testInterruptNotAcceptedWhenDisabledAndLevelTriggered() {
        let m = machine([0x00, 0x00, 0x00])
        z80_set_int(m.cpu, 1)
        m.cpu.pointee.im = 1
        m.step()
        XCTAssertEqual(m.cpu.pointee.pc, 0x8001)              // IFF1 = 0: ignored
        m.cpu.pointee.iff1 = 1
        m.step()
        XCTAssertEqual(m.cpu.pointee.pc, 0x38)                // level still asserted: accepted
        z80_set_int(m.cpu, 0)
        m.cpu.pointee.iff1 = 1
        m.mem[0x38] = 0
        m.step()
        XCTAssertEqual(m.cpu.pointee.pc, 0x39)                // line released
    }

    func testEIDelay() {
        // EI ; NOP ; NOP  with INT held asserted
        let m = machine([0xFB, 0x00, 0x00])
        m.cpu.pointee.im = 1
        z80_set_int(m.cpu, 1)
        m.step()                                              // EI
        XCTAssertEqual(m.cpu.pointee.iff1, 1)
        m.step()                                              // NOP runs: INT blocked for one instruction
        XCTAssertEqual(m.cpu.pointee.pc, 0x8002)
        m.step()                                              // now the interrupt is accepted
        XCTAssertEqual(m.cpu.pointee.pc, 0x38)
        XCTAssertEqual(m.mem[0xEFFE], 0x02); XCTAssertEqual(m.mem[0xEFFF], 0x80)
        // EI ; EI ; EI keeps blocking
        let m2 = machine([0xFB, 0xFB, 0xFB, 0x00])
        m2.cpu.pointee.im = 1
        z80_set_int(m2.cpu, 1)
        m2.step(3)
        XCTAssertEqual(m2.cpu.pointee.pc, 0x8003)
        // DI cancels
        let m3 = machine([0xFB, 0xF3, 0x00])
        m3.cpu.pointee.im = 1
        z80_set_int(m3.cpu, 1)
        m3.step(3)
        XCTAssertEqual(m3.cpu.pointee.pc, 0x8003)
    }

    func testHaltAndInterruptLeavesHalt() {
        let m = machine([0x76, 0x00])
        m.cpu.pointee.iff1 = 1; m.cpu.pointee.im = 1
        m.cpu.pointee.r = 0
        XCTAssertEqual(m.step(), 4)
        XCTAssertEqual(m.cpu.pointee.halted, 1)
        XCTAssertEqual(m.cpu.pointee.pc, 0x8000)              // PC stays on HALT (Fuse convention)
        XCTAssertEqual(m.step(), 4)
        XCTAssertEqual(m.step(), 4)
        XCTAssertEqual(m.cpu.pointee.r, 3)                    // every halted NOP is an M1 cycle
        XCTAssertEqual(m.cpu.pointee.pc, 0x8000)
        z80_set_int(m.cpu, 1)
        XCTAssertEqual(m.step(), 13)
        XCTAssertEqual(m.cpu.pointee.halted, 0)
        XCTAssertEqual(m.cpu.pointee.pc, 0x38)
        XCTAssertEqual(m.mem[0xEFFE], 0x01); XCTAssertEqual(m.mem[0xEFFF], 0x80)  // return address after HALT
    }

    func testHaltStaysHaltedWithoutInterrupts() {
        let m = machine([0x76])
        m.step(10)
        XCTAssertEqual(m.cpu.pointee.halted, 1)
        XCTAssertEqual(m.cpu.pointee.tstates, 40)
    }

    func testNMI() {
        let m = machine([0x00])
        m.cpu.pointee.iff1 = 1; m.cpu.pointee.iff2 = 1
        z80_nmi(m.cpu)
        XCTAssertEqual(m.step(), 11)
        XCTAssertEqual(m.cpu.pointee.pc, 0x66)
        XCTAssertEqual(m.cpu.pointee.iff1, 0)
        XCTAssertEqual(m.cpu.pointee.iff2, 1)
        // RETN restores IFF1 from IFF2
        m.load([0xED, 0x45], at: 0x66)
        XCTAssertEqual(m.step(), 14)
        XCTAssertEqual(m.cpu.pointee.iff1, 1)
        XCTAssertEqual(m.cpu.pointee.pc, 0x8000)
    }

    func testLdAIInterruptedClearsParity() {
        // NMOS quirk: if INT is accepted right after LD A,I, P/V reads 0 although IFF2 was 1
        let m = machine([0xED, 0x57, 0x00])
        m.cpu.pointee.iff1 = 1; m.cpu.pointee.iff2 = 1; m.cpu.pointee.im = 1
        m.step()
        XCTAssertNotEqual(m.f & Fl.p, 0)
        z80_set_int(m.cpu, 1)
        m.step()
        XCTAssertEqual(m.f & Fl.p, 0)
    }

    // MARK: - R register
    func testRIncrements() {
        let m = machine([0x00, 0xDD, 0x21, 0x00, 0x00, 0xCB, 0x00, 0xDD, 0xCB, 0x05, 0x06, 0xED, 0x44, 0xDD, 0xDD, 0x00])
        m.cpu.pointee.r = 0
        m.step()   ; XCTAssertEqual(m.cpu.pointee.r, 1)
        m.step()   ; XCTAssertEqual(m.cpu.pointee.r, 3)     // DD 21
        m.step()   ; XCTAssertEqual(m.cpu.pointee.r, 5)     // CB 00
        m.step()   ; XCTAssertEqual(m.cpu.pointee.r, 7)     // DD CB d op: only 2 M1 cycles
        m.step()   ; XCTAssertEqual(m.cpu.pointee.r, 9)     // ED 44
        m.step()   ; XCTAssertEqual(m.cpu.pointee.r, 12)    // DD DD 00
    }

    func testRBit7Preserved() {
        let m = machine([0x00, 0x00])
        m.cpu.pointee.r = 0xFF
        m.step(); XCTAssertEqual(m.cpu.pointee.r, 0x80)
        m.cpu.pointee.r = 0x7F
        m.step(); XCTAssertEqual(m.cpu.pointee.r, 0x00)
    }

    func testLdAR_LdRA() {
        let m = machine([0xED, 0x5F, 0x3E, 0x85, 0xED, 0x4F, 0x00, 0xED, 0x5F])
        m.cpu.pointee.r = 0
        XCTAssertEqual(m.step(), 9)
        XCTAssertEqual(m.a, 2)                                // R already counted both M1 cycles
        m.step()
        m.step()                                              // LD R,A
        XCTAssertEqual(m.cpu.pointee.r, 0x85)
        m.step()                                              // NOP -> 0x86
        m.step()
        XCTAssertEqual(m.a, 0x88)                             // bit 7 preserved, +2 for LD A,R
    }

    // MARK: - MEMPTR
    func testMemptrLoadsAndJumps() {
        let m = machine([0x0A, 0x12, 0xC3, 0x34, 0x12])
        m.cpu.pointee.bc = 0x4000; m.cpu.pointee.de = 0x5000; m.a = 0x77
        m.step()
        XCTAssertEqual(m.cpu.pointee.wz, 0x4001)              // LD A,(BC): BC+1
        m.a = 0x77
        m.step()
        XCTAssertEqual(m.cpu.pointee.wz, 0x7701)              // LD (DE),A: A<<8 | (DE+1)&FF
        m.step()
        XCTAssertEqual(m.cpu.pointee.wz, 0x1234)              // JP nn
        XCTAssertEqual(m.cpu.pointee.pc, 0x1234)
    }

    func testMemptrConditionalJumpAndCall() {
        let m = machine([0xCA, 0x00, 0x20, 0xC4, 0x00, 0x30])   // JP Z,2000 ; CALL NZ,3000
        m.f = 0
        m.step()
        XCTAssertEqual(m.cpu.pointee.wz, 0x2000)              // set even when not taken
        XCTAssertEqual(m.cpu.pointee.pc, 0x8003)
        m.step()
        XCTAssertEqual(m.cpu.pointee.wz, 0x3000)
        XCTAssertEqual(m.cpu.pointee.pc, 0x3000)
    }

    func testBitHLUsesMemptrForXY() {
        let m = machine([0xCB, 0x46])                         // BIT 0,(HL)
        m.cpu.pointee.hl = 0x9000; m.mem[0x9000] = 0x01
        m.cpu.pointee.wz = 0x2800
        m.f = 0
        XCTAssertEqual(m.step(), 12)
        XCTAssertEqual(m.f, Fl.h | Fl.x | Fl.y)
        m.cpu.pointee.pc = 0x8000; m.cpu.pointee.wz = 0x0000
        m.step()
        XCTAssertEqual(m.f, Fl.h)
        // plain BIT n,r: X/Y from the register
        let m2 = machine([0xCB, 0x78])                        // BIT 7,B
        m2.b = 0xA8; m2.f = 0
        m2.step()
        XCTAssertEqual(m2.f, Fl.h | Fl.s | Fl.x | Fl.y)
    }

    func testBitIndexedUsesEffectiveAddress() {
        let m = machine([0xDD, 0xCB, 0x05, 0x46])             // BIT 0,(IX+5)
        m.cpu.pointee.ix = 0x27FB                            // IX+5 = 0x2800
        m.mem[0x2800] = 0; m.f = 0
        XCTAssertEqual(m.step(), 20)
        XCTAssertEqual(m.cpu.pointee.wz, 0x2800)
        XCTAssertEqual(m.f, Fl.h | Fl.z | Fl.p | Fl.x | Fl.y)
    }

    func testMemptrBlockAndEx() {
        let m = machine([0x09, 0xE3])                         // ADD HL,BC ; EX (SP),HL
        m.cpu.pointee.hl = 0x1000
        m.step()
        XCTAssertEqual(m.cpu.pointee.wz, 0x1001)
        m.mem[0xF000] = 0xCD; m.mem[0xF001] = 0xAB
        m.step()
        XCTAssertEqual(m.cpu.pointee.wz, 0xABCD)
        XCTAssertEqual(m.cpu.pointee.hl, 0xABCD)
    }

    // MARK: - SCF/CCF Q quirk
    func testScfQuirk() {
        // Previous instruction did not touch flags: X/Y = (F | A) & 0x28
        let m = machine([0x00, 0x37])
        m.a = 0; m.f = Fl.x | Fl.y
        m.step(2)
        XCTAssertEqual(m.f & (Fl.x | Fl.y), Fl.x | Fl.y)
        // Previous instruction modified the flags: X/Y = A & 0x28 only
        let m2 = machine([0xA7, 0x37])                        // AND A ; SCF
        m2.a = 0; m2.f = Fl.x | Fl.y
        m2.step(2)
        XCTAssertEqual(m2.f & (Fl.x | Fl.y), 0)
        let m3 = machine([0xA7, 0x3F])                        // AND A ; CCF
        m3.a = 0x28; m3.f = 0
        m3.step(2)
        XCTAssertEqual(m3.f & (Fl.x | Fl.y), Fl.x | Fl.y)
        XCTAssertEqual(m3.f & Fl.c, Fl.c)                      // carry was 0 -> CCF sets it
        XCTAssertEqual(m3.f & Fl.h, 0)
    }

    // MARK: - prefixes and undocumented opcodes
    func testPrefixChainAndTiming() {
        let m = machine([0xDD, 0xDD, 0x21, 0x34, 0x12, 0xFD, 0x21, 0x78, 0x56, 0xDD, 0x00, 0xDD, 0xED, 0x44])
        XCTAssertEqual(m.step(), 18)
        XCTAssertEqual(m.cpu.pointee.ix, 0x1234)
        XCTAssertEqual(m.step(), 14)
        XCTAssertEqual(m.cpu.pointee.iy, 0x5678)
        XCTAssertEqual(m.step(), 8)                           // DD 00 = 8 T NOP
        m.a = 1
        XCTAssertEqual(m.step(), 12)                          // DD ED 44: DD acts as a 4-T NOP
        XCTAssertEqual(m.a, 0xFF)
    }

    func testIndexHalves() {
        let m = machine([0xDD, 0x26, 0x12, 0xDD, 0x2E, 0x34, 0xDD, 0x7C, 0xDD, 0x85, 0xDD, 0x24, 0xFD, 0x66, 0x02])
        XCTAssertEqual(m.step(), 11)                          // LD IXH,n
        m.step()
        XCTAssertEqual(m.cpu.pointee.ix, 0x1234)
        m.step()                                              // LD A,IXH
        XCTAssertEqual(m.a, 0x12)
        XCTAssertEqual(m.step(), 8)                           // ADD A,IXL
        XCTAssertEqual(m.a, 0x46)
        m.step()                                              // INC IXH
        XCTAssertEqual(m.cpu.pointee.ix, 0x1334)
        m.cpu.pointee.iy = 0x9000; m.mem[0x9002] = 0xEE
        XCTAssertEqual(m.step(), 19)                          // LD H,(IY+2): real H
        XCTAssertEqual(m.cpu.pointee.hl >> 8, 0xEE)
        XCTAssertEqual(m.cpu.pointee.iy, 0x9000)
    }

    func testIndexedTimings() {
        let m = machine([0xDD, 0x7E, 0x01,        // LD A,(IX+1)      19
                         0xDD, 0x77, 0x01,        // LD (IX+1),A      19
                         0xDD, 0x36, 0x01, 0x55,  // LD (IX+1),n      19
                         0xDD, 0x34, 0x01,        // INC (IX+1)       23
                         0xDD, 0x86, 0x01,        // ADD A,(IX+1)     19
                         0xDD, 0xE5, 0xDD, 0xE1,  // PUSH IX; POP IX  15 14
                         0xDD, 0xE3,              // EX (SP),IX       23
                         0xDD, 0xE9,              // JP (IX)          8
                         ])
        m.cpu.pointee.ix = 0x9000
        let expected: [UInt32] = [19, 19, 19, 23, 19, 15, 14, 23, 8]
        for e in expected { XCTAssertEqual(m.step(), e) }
        XCTAssertEqual(m.mem[0x9001], 0x56)
    }

    func testDDCBRegisterCopyAndSLL() {
        let m = machine([0xDD, 0xCB, 0x05, 0x00,          // RLC (IX+5),B   (undocumented copy)
                         0xDD, 0xCB, 0x05, 0x36,          // SLL (IX+5)
                         0xFD, 0xCB, 0x05, 0xC7,          // SET 0,(IY+5),A (copy)
                         0xDD, 0xCB, 0x05, 0x86,          // RES 0,(IX+5)
                         0xDD, 0xCB, 0x05, 0x46])         // BIT 0,(IX+5)
        m.cpu.pointee.ix = 0x9000; m.cpu.pointee.iy = 0x9000
        m.mem[0x9005] = 0x81
        XCTAssertEqual(m.step(), 23)
        XCTAssertEqual(m.mem[0x9005], 0x03)
        XCTAssertEqual(m.b, 0x03)
        XCTAssertEqual(m.f & Fl.c, Fl.c)
        m.step()
        XCTAssertEqual(m.mem[0x9005], 0x07)                   // SLL shifts in a 1
        m.a = 0
        m.step()
        XCTAssertEqual(m.mem[0x9005], 0x07)
        XCTAssertEqual(m.a, 0x07)
        m.step()
        XCTAssertEqual(m.mem[0x9005], 0x06)
        m.step()
        XCTAssertEqual(m.f & Fl.z, Fl.z)
    }

    func testEDMirrorsAndNops() {
        let m = machine([0xED, 0x77, 0xED, 0x4C, 0xED, 0x5E, 0xED, 0x6E, 0xED, 0x76, 0xED, 0xFF])
        XCTAssertEqual(m.step(), 8)                           // ED 77 = NOP
        m.a = 3
        m.step()                                              // ED 4C = NEG
        XCTAssertEqual(m.a, 0xFD)
        m.step(); XCTAssertEqual(m.cpu.pointee.im, 2)
        m.step(); XCTAssertEqual(m.cpu.pointee.im, 0)         // ED 6E = IM 0
        m.step(); XCTAssertEqual(m.cpu.pointee.im, 1)         // ED 76 = IM 1
        XCTAssertEqual(m.step(), 8)
    }

    func testOutC0AndInFC() {
        let m = machine([0xED, 0x71, 0xED, 0x70])
        m.cpu.pointee.bc = 0x12FE
        m.portIn = { _ in 0x80 }
        XCTAssertEqual(m.step(), 12)
        XCTAssertEqual(m.outs.last?.0, 0x12FE); XCTAssertEqual(m.outs.last?.1, 0)
        m.a = 0x55; m.f = Fl.c
        XCTAssertEqual(m.step(), 12)
        XCTAssertEqual(m.a, 0x55)                             // result discarded
        XCTAssertEqual(m.f, Fl.s | Fl.c)
        XCTAssertEqual(m.cpu.pointee.wz, 0x12FF)
    }

    func testExAndExx() {
        let m = machine([0x08, 0xD9, 0xEB])
        m.cpu.pointee.af = 0x1122; m.cpu.pointee.af_ = 0x3344
        m.cpu.pointee.bc = 1; m.cpu.pointee.bc_ = 2
        m.cpu.pointee.de = 3; m.cpu.pointee.hl = 4
        m.step(3)
        XCTAssertEqual(m.cpu.pointee.af, 0x3344); XCTAssertEqual(m.cpu.pointee.af_, 0x1122)
        XCTAssertEqual(m.cpu.pointee.bc, 2); XCTAssertEqual(m.cpu.pointee.bc_, 1)
        XCTAssertEqual(m.cpu.pointee.de, 0); XCTAssertEqual(m.cpu.pointee.hl, 0)
        XCTAssertEqual(m.cpu.pointee.de_, 3); XCTAssertEqual(m.cpu.pointee.hl_, 4)
    }

    // MARK: - bus timing / callback convention
    func testBasicInstructionTimings() {
        let cases: [([UInt8], UInt32)] = [
            ([0x00], 4), ([0x01, 0, 0], 10), ([0x03], 6), ([0x09], 11), ([0x34], 11),
            ([0x36, 0], 10), ([0x3A, 0, 0x90], 13), ([0x22, 0, 0x90], 16), ([0x32, 0, 0x90], 13),
            ([0xC5], 11), ([0xC1], 10), ([0xC9], 10), ([0xCD, 0, 0x90], 17),
            ([0xC0], 11), ([0xC8], 5), ([0xC3, 0, 0x90], 10), ([0xE3], 19), ([0xF9], 6),
            ([0xD3, 0xFE], 11), ([0xDB, 0xFE], 11), ([0xCB, 0x00], 8), ([0xCB, 0x06], 15),
            ([0xCB, 0x46], 12), ([0xED, 0xA0], 16), ([0xED, 0xA1], 16), ([0xED, 0xA2], 16),
            ([0xED, 0xA3], 16), ([0xED, 0x67], 18), ([0xED, 0x43, 0, 0x90], 20), ([0xED, 0x47], 9),
            ([0xFF], 11), ([0x10, 0x05], 13), ([0x18, 0x05], 12), ([0x20, 0x05], 12), ([0x28, 0x05], 7),
        ]
        for (code, expected) in cases {
            let m = machine(code)
            m.f = 0
            m.cpu.pointee.bc = 0x0201
            XCTAssertEqual(m.step(), expected, "opcode \(code)")
        }
        let m = machine([0x10, 0x05]); m.cpu.pointee.bc = 0x0100
        XCTAssertEqual(m.step(), 8)                           // DJNZ not taken
    }

    func testCallbackTimes() {
        // LD A,(0x9000) ; LD (0x9001),A with 'recording'
        let m = machine([0x3A, 0x00, 0x90, 0x32, 0x01, 0x90])
        m.recording = true
        m.step(2)
        XCTAssertEqual(m.log, [
            .fetch(0x8000, 0x3A, 4), .read(0x8001, 0x00, 7), .read(0x8002, 0x90, 10), .read(0x9000, 0, 13),
            .fetch(0x8003, 0x32, 17), .read(0x8004, 0x01, 20), .read(0x8005, 0x90, 23), .write(0x9001, 0, 26),
        ])
    }

    func testIOCallbackTimesAndContentionPattern() {
        // OUT (n),A with high byte (A) uncontended + ULA port: N:1 C:3 ; callback after the first T
        let m = machine([0xD3, 0xFE, 0xDB, 0xFE], delay: true)
        m.recording = true
        m.a = 0x10
        m.step(2)
        XCTAssertEqual(m.log, [
            .delay(0x8000, 0), .fetch(0x8000, 0xD3, 4),
            .delay(0x8001, 4), .read(0x8001, 0xFE, 7),
            .portOut(0x10FE, 0x10, 8), .delay(0x4000 | 0x10FE & 0x3FFF, 8),
            .delay(0x8002, 11), .fetch(0x8002, 0xDB, 15),
            .delay(0x8003, 15), .read(0x8003, 0xFE, 18),
            .portIn(0x10FE, 0x10, 19), .delay(0x50FE, 19),
        ])
        XCTAssertEqual(m.cpu.pointee.tstates, 22)

        // high byte contended, low bit 1 (not ULA): C:1 C:1 C:1 C:1
        let m2 = machine([0xED, 0x78], delay: true)       // IN A,(C)
        m2.cpu.pointee.bc = 0x40FF
        m2.recording = true
        m2.step()
        let delays = m2.log.compactMap { e -> UInt16? in if case .delay(let a, _) = e, a == 0x40FF { return a } else { return nil } }
        XCTAssertEqual(delays.count, 4)
        XCTAssertEqual(m2.cpu.pointee.tstates, 12)
        // high byte uncontended, low bit 1: N:4 -> no contention queries for the port at all
        let m3 = machine([0xED, 0x78], delay: true)
        m3.cpu.pointee.bc = 0x10FF
        m3.recording = true
        m3.step()
        XCTAssertFalse(m3.log.contains { if case .delay(let a, _) = $0 { return a == 0x10FF || a == 0x50FF } else { return false } })
        XCTAssertEqual(m3.cpu.pointee.tstates, 12)
    }

    func testContentionDelaysAreApplied() {
        // 48K-like: contended RAM 0x4000-0x7FFF costs 3 extra T per access
        let m = machine([0x00], at: 0x4000, delay: true)
        m.delayFn = { a, _ in (a & 0xC000) == 0x4000 ? 3 : 0 }
        XCTAssertEqual(m.step(), 7)                           // NOP in contended RAM
        // LD (HL),A with HL in contended RAM, code in uncontended RAM
        let m2 = machine([0x77], at: 0x8000, delay: true)
        m2.delayFn = { a, _ in (a & 0xC000) == 0x4000 ? 3 : 0 }
        m2.cpu.pointee.hl = 0x5000
        XCTAssertEqual(m2.step(), 10)
        // ADD HL,BC: 7 internal cycles on the I register address (I = 0x40 => contended)
        let m3 = machine([0x09], at: 0x8000, delay: true)
        m3.delayFn = { a, _ in (a & 0xC000) == 0x4000 ? 1 : 0 }
        m3.cpu.pointee.i = 0x40
        XCTAssertEqual(m3.step(), 11 + 7)
        // delay callback sees the T-state before the delay
        let m4 = machine([0x00, 0x00], at: 0x8000, delay: true)
        var seen: [UInt32] = []
        m4.delayFn = { _, t in seen.append(t); return 2 }
        m4.step(2)
        XCTAssertEqual(seen, [0, 6])
    }

    func testIndependentInstances() {
        let a = machine([0x3C, 0x3C, 0x3C])
        let b = machine([0x3D, 0x3D, 0x3D])
        a.a = 0; b.a = 10
        for _ in 0..<3 { a.step(); b.step() }
        XCTAssertEqual(a.a, 3)
        XCTAssertEqual(b.a, 7)
        XCTAssertEqual(a.cpu.pointee.tstates, 12)
        XCTAssertEqual(b.cpu.pointee.tstates, 12)
    }
}
