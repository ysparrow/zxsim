import Foundation
import Carbon.HIToolbox
import NESMachine

/// The buttons of a NES pad, in the order of its bits (NES_PAD_A is bit 0).
enum NESButton: Int, CaseIterable, Sendable {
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

/// What the user chose for the two players: keyboard keys and gamepad buttons.
/// A key belongs to one button of one player; a gamepad button to one button of each player.
struct NESControls: Codable, Equatable, Sendable {
    /// A button of a player (0 or 1).
    struct Slot: Hashable, Sendable {
        var player: Int
        var button: NESButton
        init(_ player: Int, _ button: NESButton) { self.player = player; self.button = button }
        fileprivate var index: Int { player * 8 + button.rawValue }
        fileprivate init(index: Int) { self.init(index / 8, NESButton(rawValue: index % 8)!) }
    }

    static let standard = NESControls()
    private static let none = -1
    /// Key codes by slot. Player 2 has no keys until some are chosen.
    private var keys = [kVK_ANSI_X, kVK_ANSI_Z, kVK_RightShift, kVK_Return, kVK_UpArrow, kVK_DownArrow, kVK_LeftArrow, kVK_RightArrow]
        + [Int](repeating: none, count: 8)
    /// PadButtons by slot; at first A and B have two each.
    private var pads: [UInt16] = {
        let one: [PadButtons] = [[.south, .north], [.west, .east], .options, .menu, .up, .down, .left, .right]
        return (one + one).map(\.rawValue)
    }()

    init() {}

    /// Anything unusable gives the standard controls, so that a damaged value does not take the
    /// other preferences with it.
    private enum CodingKeys: String, CodingKey { case keys, pads }
    init(from decoder: Decoder) throws {
        guard let c = try? decoder.container(keyedBy: CodingKeys.self) else { return }
        if let k = try? c.decode([Int].self, forKey: .keys), Self.valid(keys: k) { keys = k }
        if let p = try? c.decode([UInt16].self, forKey: .pads), Self.valid(pads: p) { pads = p }
    }

    /// Player 1's keys as stored by the first version of the keys window.
    init(player1Keys: [Int]) {
        let k = player1Keys + [Int](repeating: Self.none, count: 8)
        if Self.valid(keys: k) { keys = k }
    }

    private static func valid(keys k: [Int]) -> Bool {
        let used = k.filter { $0 != none }
        return k.count == 16 && Set(used).count == used.count && used.allSatisfy(isUsable)
    }
    private static func valid(pads p: [UInt16]) -> Bool {
        guard p.count == 16, p.allSatisfy({ $0 != 0 && PadButtons.all.isSuperset(of: PadButtons(rawValue: $0)) }) else { return false }
        return [p[..<8], p[8...]].allSatisfy { one in one.reduce(0) { $0 + $1.nonzeroBitCount } == one.reduce(0, |).nonzeroBitCount }
    }

    /// Tab is warp speed, Esc cancels a redefinition, ⌘ belongs to the menus, and Caps Lock and Fn do not
    /// report being held like other keys.
    static func isUsable(_ keyCode: Int) -> Bool {
        (0..<128).contains(keyCode)
            && ![kVK_Tab, kVK_Escape, kVK_Command, kVK_RightCommand, kVK_CapsLock, kVK_Function].contains(keyCode)
    }

    func key(_ s: Slot) -> Int? { keys[s.index] == Self.none ? nil : keys[s.index] }
    func pad(_ s: Slot) -> PadButtons { PadButtons(rawValue: pads[s.index]) }
    func slot(keyCode: Int) -> Slot? { keyCode == Self.none ? nil : keys.firstIndex(of: keyCode).map(Slot.init(index:)) }

    /// What the held keys press for each player.
    func buttons(keys held: Set<Int>) -> (UInt8, UInt8) {
        var r: (UInt8, UInt8) = (0, 0)
        for s in held.compactMap(slot(keyCode:)) { if s.player == 0 { r.0 |= s.button.bit } else { r.1 |= s.button.bit } }
        return r
    }
    func buttons(_ held: PadButtons, player: Int) -> UInt8 {
        NESButton.allCases.reduce(0) { held.isDisjoint(with: pad(Slot(player, $1))) ? $0 : $0 | $1.bit }
    }

    /// Gives the slot a key. A slot that had it takes the old key (or none) and is returned.
    @discardableResult
    mutating func assign(key keyCode: Int, to s: Slot) -> Slot? {
        guard Self.isUsable(keyCode) else { return nil }
        let other = slot(keyCode: keyCode).flatMap { $0 == s ? nil : $0 }
        if let other { keys[other.index] = keys[s.index] }
        keys[s.index] = keyCode
        return other
    }

    /// Gives the slot one gamepad button in place of what it had. If that leaves another button of the
    /// same player with nothing, it takes what the slot had and is returned.
    @discardableResult
    mutating func assign(pad button: PadButtons, to s: Slot) -> Slot? {
        guard button.rawValue.nonzeroBitCount == 1, PadButtons.all.contains(button) else { return nil }
        let old = pads[s.index]
        pads[s.index] = button.rawValue
        for b in NESButton.allCases where b != s.button {
            let o = Slot(s.player, b)
            guard pads[o.index] & button.rawValue != 0 else { continue }
            pads[o.index] &= ~button.rawValue
            if pads[o.index] == 0 { pads[o.index] = old; return o }
            return nil
        }
        return nil
    }
}

/// How keys and controllers map to the NES pads. All pure functions of physical keys.
enum NESInput {
    static let a = UInt8(NES_PAD_A), b = UInt8(NES_PAD_B), select = UInt8(NES_PAD_SELECT), start = UInt8(NES_PAD_START)
    static let up = UInt8(NES_PAD_UP), down = UInt8(NES_PAD_DOWN), left = UInt8(NES_PAD_LEFT), right = UInt8(NES_PAD_RIGHT)

    /// A real pad cannot press opposite directions; some games break if it does.
    static func filterOpposites(_ s: UInt8) -> UInt8 {
        var s = s
        if s & (up | down) == up | down { s &= ~(up | down) }
        if s & (left | right) == left | right { s &= ~(left | right) }
        return s
    }

    /// Which player each connected gamepad drives: the first player 1 and the second player 2, the other
    /// way round with `swapped`. Further ones do nothing.
    static func player(ofPad index: Int, swapped: Bool) -> Int? {
        index < 2 ? (swapped ? 1 - index : index) : nil
    }

    /// The state of the two controller ports: each player's keys and gamepad together.
    static func ports(keys: Set<Int>, pads: [PadButtons], swapped: Bool, controls: NESControls) -> (UInt8, UInt8) {
        var p = controls.buttons(keys: keys)
        for (i, held) in pads.enumerated() {
            switch player(ofPad: i, swapped: swapped) {
            case 0: p.0 |= controls.buttons(held, player: 0)
            case 1: p.1 |= controls.buttons(held, player: 1)
            default: break
            }
        }
        return (filterOpposites(p.0), filterOpposites(p.1))
    }
}
