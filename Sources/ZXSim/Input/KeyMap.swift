import Foundation
import Carbon.HIToolbox

/// One cell of the 8x5 Spectrum keyboard matrix.
struct MatrixKey: Hashable, Sendable {
    let row: Int
    let bit: Int
    init(_ row: Int, _ bit: Int) { self.row = row; self.bit = bit }

    static let caps = MatrixKey(0, 0), sym = MatrixKey(7, 1), space = MatrixKey(7, 0), enter = MatrixKey(6, 0)
    static let z = MatrixKey(0, 1), x = MatrixKey(0, 2), c = MatrixKey(0, 3), v = MatrixKey(0, 4)
    static let a = MatrixKey(1, 0), s = MatrixKey(1, 1), d = MatrixKey(1, 2), f = MatrixKey(1, 3), g = MatrixKey(1, 4)
    static let q = MatrixKey(2, 0), w = MatrixKey(2, 1), e = MatrixKey(2, 2), r = MatrixKey(2, 3), t = MatrixKey(2, 4)
    static let k1 = MatrixKey(3, 0), k2 = MatrixKey(3, 1), k3 = MatrixKey(3, 2), k4 = MatrixKey(3, 3), k5 = MatrixKey(3, 4)
    static let k0 = MatrixKey(4, 0), k9 = MatrixKey(4, 1), k8 = MatrixKey(4, 2), k7 = MatrixKey(4, 3), k6 = MatrixKey(4, 4)
    static let p = MatrixKey(5, 0), o = MatrixKey(5, 1), i = MatrixKey(5, 2), u = MatrixKey(5, 3), y = MatrixKey(5, 4)
    static let l = MatrixKey(6, 1), k = MatrixKey(6, 2), j = MatrixKey(6, 3), h = MatrixKey(6, 4)
    static let m = MatrixKey(7, 2), n = MatrixKey(7, 3), b = MatrixKey(7, 4)
}

/// What a physical key press produces: matrix keys pressed together, plus Kempston bits.
struct KeyCombo: Sendable, Equatable {
    var keys: [MatrixKey] = []
    var kempston: UInt8 = 0
    /// Release CAPS SHIFT while this combo is held (Mac Shift was used to type a symbol).
    var suppressCaps = false
}

enum KeyMap {
    // Kempston bits: 0 R, 1 L, 2 D, 3 U, 4 fire
    static let kRight: UInt8 = 1, kLeft: UInt8 = 2, kDown: UInt8 = 4, kUp: UInt8 = 8, kFire: UInt8 = 16

    private static let plain: [Int: MatrixKey] = [
        kVK_ANSI_A: .a, kVK_ANSI_B: .b, kVK_ANSI_C: .c, kVK_ANSI_D: .d, kVK_ANSI_E: .e, kVK_ANSI_F: .f,
        kVK_ANSI_G: .g, kVK_ANSI_H: .h, kVK_ANSI_I: .i, kVK_ANSI_J: .j, kVK_ANSI_K: .k, kVK_ANSI_L: .l,
        kVK_ANSI_M: .m, kVK_ANSI_N: .n, kVK_ANSI_O: .o, kVK_ANSI_P: .p, kVK_ANSI_Q: .q, kVK_ANSI_R: .r,
        kVK_ANSI_S: .s, kVK_ANSI_T: .t, kVK_ANSI_U: .u, kVK_ANSI_V: .v, kVK_ANSI_W: .w, kVK_ANSI_X: .x,
        kVK_ANSI_Y: .y, kVK_ANSI_Z: .z,
        kVK_ANSI_1: .k1, kVK_ANSI_2: .k2, kVK_ANSI_3: .k3, kVK_ANSI_4: .k4, kVK_ANSI_5: .k5,
        kVK_ANSI_6: .k6, kVK_ANSI_7: .k7, kVK_ANSI_8: .k8, kVK_ANSI_9: .k9, kVK_ANSI_0: .k0,
        kVK_Space: .space, kVK_Return: .enter, kVK_ANSI_KeypadEnter: .enter,
        kVK_ANSI_Keypad0: .k0, kVK_ANSI_Keypad1: .k1, kVK_ANSI_Keypad2: .k2, kVK_ANSI_Keypad3: .k3,
        kVK_ANSI_Keypad4: .k4, kVK_ANSI_Keypad5: .k5, kVK_ANSI_Keypad6: .k6, kVK_ANSI_Keypad7: .k7,
        kVK_ANSI_Keypad8: .k8, kVK_ANSI_Keypad9: .k9,
    ]

    /// Punctuation (US layout key positions): (unshifted, shifted) as SYMBOL SHIFT + key.
    private static let punct: [Int: (MatrixKey, MatrixKey?)] = [
        kVK_ANSI_Comma: (.n, .r),          // ,  <
        kVK_ANSI_Period: (.m, .t),         // .  >
        kVK_ANSI_Slash: (.v, .c),          // /  ?
        kVK_ANSI_Semicolon: (.o, .z),      // ;  :
        kVK_ANSI_Quote: (.k7, .p),         // '  "
        kVK_ANSI_Minus: (.j, .k0),         // -  _
        kVK_ANSI_Equal: (.l, .k),          // =  +
        kVK_ANSI_LeftBracket: (.y, .f),    // [  {
        kVK_ANSI_RightBracket: (.u, .g),   // ]  }
        kVK_ANSI_Backslash: (.d, .s),      // \  |
        kVK_ANSI_Grave: (.a, .a),          // `  ~   (~ is SYM+A; ` shares it)
    ]

    static func combo(keyCode: Int, shift: Bool, joystick: JoystickMode) -> KeyCombo? {
        if let k = plain[keyCode] { return KeyCombo(keys: [k]) }
        switch keyCode {
        case kVK_Delete: return KeyCombo(keys: [.caps, .k0])
        case kVK_Escape: return KeyCombo(keys: [.caps, .space])
        case kVK_LeftArrow, kVK_RightArrow, kVK_UpArrow, kVK_DownArrow:
            let (kemp, cursor): (UInt8, MatrixKey) = {
                switch keyCode {
                case kVK_LeftArrow: return (kLeft, .k5)
                case kVK_RightArrow: return (kRight, .k8)
                case kVK_UpArrow: return (kUp, .k7)
                default: return (kDown, .k6)
                }
            }()
            switch joystick {
            case .keyboard: return KeyCombo(keys: [.caps, cursor])
            case .cursor: return KeyCombo(keys: [cursor], suppressCaps: true)
            case .kempston: return KeyCombo(kempston: kemp)
            }
        default: break
        }
        if let (a, b) = punct[keyCode] {
            if shift {
                if keyCode == kVK_ANSI_Grave { return KeyCombo(keys: [.sym, .a], suppressCaps: true) }
                if let b { return KeyCombo(keys: [.sym, b], suppressCaps: true) }
            }
            if keyCode == kVK_ANSI_Grave { return nil }
            return KeyCombo(keys: [.sym, a], suppressCaps: shift)
        }
        return nil
    }
}
