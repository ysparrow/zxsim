import Foundation
import Carbon.HIToolbox
import NESMachine

/// How keys and controllers map to the NES pads. All pure functions of physical keys.
enum NESInput {
    static let a = UInt8(NES_PAD_A), b = UInt8(NES_PAD_B), select = UInt8(NES_PAD_SELECT), start = UInt8(NES_PAD_START)
    static let up = UInt8(NES_PAD_UP), down = UInt8(NES_PAD_DOWN), left = UInt8(NES_PAD_LEFT), right = UInt8(NES_PAD_RIGHT)

    /// Player 1 on the keyboard. Right Shift (Select) is a modifier and arrives through flagsChanged.
    static func button(keyCode: Int) -> UInt8 {
        switch keyCode {
        case kVK_UpArrow: return up
        case kVK_DownArrow: return down
        case kVK_LeftArrow: return left
        case kVK_RightArrow: return right
        case kVK_ANSI_X: return a
        case kVK_ANSI_Z: return b
        case kVK_Return: return start
        case kVK_RightShift: return select
        default: return 0
        }
    }

    static func buttons(_ pad: PadButtons) -> UInt8 {
        let map: [(PadButtons, UInt8)] = [
            (.up, up), (.down, down), (.left, left), (.right, right),
            (.south, a), (.north, a), (.west, b), (.east, b), (.menu, start), (.options, select),
        ]
        return map.reduce(0) { pad.contains($1.0) ? $0 | $1.1 : $0 }
    }

    /// A real pad cannot press opposite directions; some games break if it does.
    static func filterOpposites(_ s: UInt8) -> UInt8 {
        var s = s
        if s & (up | down) == up | down { s &= ~(up | down) }
        if s & (left | right) == left | right { s &= ~(left | right) }
        return s
    }

    /// The state of the two controller ports. The keyboard is player 1; the first controller is
    /// player 1 as well and the second player 2, the other way round with `swapped`.
    static func ports(keyboard: UInt8, pads: [PadButtons], swapped: Bool) -> (UInt8, UInt8) {
        var first = pads.first.map(buttons) ?? 0
        var second = pads.count > 1 ? buttons(pads[1]) : 0
        if swapped { swap(&first, &second) }
        return (filterOpposites(keyboard | first), filterOpposites(second))
    }
}
