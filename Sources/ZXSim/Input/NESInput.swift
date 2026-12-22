import Foundation
import Carbon.HIToolbox
import NESMachine

/// The keyboard keys of player 1: one physical key per button, never the same key twice.
struct NESKeyMap: Codable, Equatable, Sendable {
    /// In the order of the pad's bits (NES_PAD_A is bit 0).
    enum Button: Int, CaseIterable, Sendable {
        case a, b, select, start, up, down, left, right
        var bit: UInt8 { 1 << UInt8(rawValue) }
        var title: String {
            switch self {
            case .a: return "A"
            case .b: return "B"
            case .select: return "Select"
            case .start: return "Start"
            case .up: return "Up"
            case .down: return "Down"
            case .left: return "Left"
            case .right: return "Right"
            }
        }
    }

    static let standard = NESKeyMap()
    private var codes = [kVK_ANSI_X, kVK_ANSI_Z, kVK_RightShift, kVK_Return, kVK_UpArrow, kVK_DownArrow, kVK_LeftArrow, kVK_RightArrow]

    init() {}

    /// Stored as the eight key codes. Anything unusable gives the standard keys, so that a damaged
    /// value does not take the other preferences with it.
    init(from decoder: Decoder) throws {
        guard let c = try? decoder.singleValueContainer(), let stored = try? c.decode([Int].self),
              stored.count == codes.count, Set(stored).count == stored.count, stored.allSatisfy(Self.isUsable) else { return }
        codes = stored
    }
    func encode(to encoder: Encoder) throws {
        var c = encoder.singleValueContainer()
        try c.encode(codes)
    }

    /// Tab is warp speed, Esc cancels a redefinition, ⌘ belongs to the menus, and Caps Lock and Fn do not
    /// report being held like other keys.
    static func isUsable(_ keyCode: Int) -> Bool {
        (0..<128).contains(keyCode)
            && ![kVK_Tab, kVK_Escape, kVK_Command, kVK_RightCommand, kVK_CapsLock, kVK_Function].contains(keyCode)
    }

    func key(_ button: Button) -> Int { codes[button.rawValue] }
    func button(keyCode: Int) -> UInt8 { codes.firstIndex(of: keyCode).map { 1 << UInt8($0) } ?? 0 }

    /// Gives `button` the key. A button that had it takes the old key of `button` and is returned.
    @discardableResult
    mutating func assign(_ keyCode: Int, to button: Button) -> Button? {
        guard Self.isUsable(keyCode) else { return nil }
        let other = codes.firstIndex(of: keyCode).flatMap(Button.init).flatMap { $0 == button ? nil : $0 }
        if let other { codes[other.rawValue] = codes[button.rawValue] }
        codes[button.rawValue] = keyCode
        return other
    }
}

/// How keys and controllers map to the NES pads. All pure functions of physical keys.
enum NESInput {
    static let a = UInt8(NES_PAD_A), b = UInt8(NES_PAD_B), select = UInt8(NES_PAD_SELECT), start = UInt8(NES_PAD_START)
    static let up = UInt8(NES_PAD_UP), down = UInt8(NES_PAD_DOWN), left = UInt8(NES_PAD_LEFT), right = UInt8(NES_PAD_RIGHT)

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
