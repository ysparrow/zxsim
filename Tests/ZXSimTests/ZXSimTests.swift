import XCTest
import Carbon.HIToolbox
@testable import ZXSim

final class KeyMapTests: XCTestCase {
    func testLettersAndDigits() {
        XCTAssertEqual(KeyMap.combo(keyCode: kVK_ANSI_Z, shift: false, joystick: .keyboard)?.keys, [MatrixKey(0, 1)])
        XCTAssertEqual(KeyMap.combo(keyCode: kVK_ANSI_P, shift: false, joystick: .keyboard)?.keys, [MatrixKey(5, 0)])
        XCTAssertEqual(KeyMap.combo(keyCode: kVK_ANSI_0, shift: false, joystick: .keyboard)?.keys, [MatrixKey(4, 0)])
        XCTAssertEqual(KeyMap.combo(keyCode: kVK_Space, shift: false, joystick: .keyboard)?.keys, [MatrixKey(7, 0)])
        XCTAssertEqual(KeyMap.combo(keyCode: kVK_Return, shift: false, joystick: .keyboard)?.keys, [MatrixKey(6, 0)])
    }

    func testBackspaceAndArrows() {
        XCTAssertEqual(Set(KeyMap.combo(keyCode: kVK_Delete, shift: false, joystick: .keyboard)!.keys), [.caps, .k0])
        XCTAssertEqual(Set(KeyMap.combo(keyCode: kVK_LeftArrow, shift: false, joystick: .keyboard)!.keys), [.caps, .k5])
        XCTAssertEqual(Set(KeyMap.combo(keyCode: kVK_DownArrow, shift: false, joystick: .keyboard)!.keys), [.caps, .k6])
        XCTAssertEqual(Set(KeyMap.combo(keyCode: kVK_UpArrow, shift: false, joystick: .keyboard)!.keys), [.caps, .k7])
        XCTAssertEqual(Set(KeyMap.combo(keyCode: kVK_RightArrow, shift: false, joystick: .keyboard)!.keys), [.caps, .k8])
        let k = KeyMap.combo(keyCode: kVK_RightArrow, shift: false, joystick: .kempston)!
        XCTAssertEqual(k.kempston, KeyMap.kRight); XCTAssertTrue(k.keys.isEmpty)
        let c = KeyMap.combo(keyCode: kVK_UpArrow, shift: false, joystick: .cursor)!
        XCTAssertEqual(c.keys, [.k7]); XCTAssertTrue(c.suppressCaps)
    }

    func testPunctuation() {
        XCTAssertEqual(Set(KeyMap.combo(keyCode: kVK_ANSI_Comma, shift: false, joystick: .keyboard)!.keys), [.sym, .n])
        XCTAssertEqual(Set(KeyMap.combo(keyCode: kVK_ANSI_Period, shift: false, joystick: .keyboard)!.keys), [.sym, .m])
        XCTAssertEqual(Set(KeyMap.combo(keyCode: kVK_ANSI_Minus, shift: false, joystick: .keyboard)!.keys), [.sym, .j])
        XCTAssertEqual(Set(KeyMap.combo(keyCode: kVK_ANSI_Equal, shift: false, joystick: .keyboard)!.keys), [.sym, .l])
        XCTAssertEqual(Set(KeyMap.combo(keyCode: kVK_ANSI_Semicolon, shift: false, joystick: .keyboard)!.keys), [.sym, .o])
        let plus = KeyMap.combo(keyCode: kVK_ANSI_Equal, shift: true, joystick: .keyboard)!
        XCTAssertEqual(Set(plus.keys), [.sym, .k]); XCTAssertTrue(plus.suppressCaps)
        XCTAssertEqual(Set(KeyMap.combo(keyCode: kVK_ANSI_Semicolon, shift: true, joystick: .keyboard)!.keys), [.sym, .z])
        XCTAssertEqual(Set(KeyMap.combo(keyCode: kVK_ANSI_Quote, shift: true, joystick: .keyboard)!.keys), [.sym, .p])
    }

    func testMatrixCoversAll40Keys() {
        var seen = Set<MatrixKey>()
        for code in 0..<128 {
            if let c = KeyMap.combo(keyCode: code, shift: false, joystick: .keyboard) { c.keys.forEach { seen.insert($0) } }
        }
        seen.insert(.sym)
        XCTAssertEqual(seen.count, 40)
    }
}

final class AudioRingTests: XCTestCase {
    func testWrapAround() {
        let r = AudioRing(capacity: 8)
        var out = [Float](repeating: -1, count: 6)
        let a: [Float] = [1, 2, 3, 4, 5, 6]
        XCTAssertEqual(a.withUnsafeBufferPointer { r.write($0.baseAddress!, count: 6) }, 6)
        out.withUnsafeMutableBufferPointer { r.read(into: $0.baseAddress!, count: 4) }
        XCTAssertEqual(Array(out[0..<4]), [1, 2, 3, 4])
        XCTAssertEqual(r.level, 2)
        let b: [Float] = [7, 8, 9, 10, 11, 12]
        XCTAssertEqual(b.withUnsafeBufferPointer { r.write($0.baseAddress!, count: 6) }, 6)   // wraps
        XCTAssertEqual(r.level, 8)
        var o2 = [Float](repeating: 0, count: 10)
        o2.withUnsafeMutableBufferPointer { r.read(into: $0.baseAddress!, count: 10) }
        XCTAssertEqual(Array(o2), [5, 6, 7, 8, 9, 10, 11, 12, 0, 0])      // underrun -> silence
    }
}

final class MailboxTests: XCTestCase {
    func testLatestWins() {
        let m = FrameMailbox()
        XCTAssertNil(m.latest())
        var f = [UInt8](repeating: 3, count: FrameMailbox.size)
        f.withUnsafeBufferPointer { m.publish($0.baseAddress!, timestamp: 1) }
        f = [UInt8](repeating: 4, count: FrameMailbox.size)
        f.withUnsafeBufferPointer { m.publish($0.baseAddress!, timestamp: 2) }
        let got = m.latest()!
        XCTAssertEqual(got.data[0], 4); XCTAssertEqual(got.timestamp, 2); XCTAssertTrue(got.isNew)
        XCTAssertFalse(m.latest()!.isNew)
    }
}

final class SettingsTests: XCTestCase {
    func testCodableRoundTrip() throws {
        let s = CRTSettings.make(.worn)
        let d = try JSONEncoder().encode(s)
        XCTAssertEqual(try JSONDecoder().decode(CRTSettings.self, from: d), s)
    }
    func testPaletteBrightBlack() {
        let p = Palette.table(.ideal)
        XCTAssertEqual(p[8], SIMD4<Float>(0, 0, 0, 1))
        XCTAssertEqual(p[15], SIMD4<Float>(1, 1, 1, 1))
        XCTAssertEqual(p[1].z, 215.0 / 255.0, accuracy: 1e-6)   // blue
    }
}
