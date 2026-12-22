import AppKit
import Carbon.HIToolbox

/// Merges physical keys, modifier keys, on-screen keyboard clicks and gamepads
/// into one 8x5 matrix + Kempston state, and sends only the changes to the machine.
@MainActor
final class InputManager {
    var joystick: JoystickMode = .keyboard { didSet { if joystick != oldValue { releaseAll() } } }
    var send: (EmuCommand) -> Void = { _ in }
    /// The machine that keys and controllers drive. Held input is released when it changes.
    var machine = MachineKind.spectrum {
        didSet {
            guard machine != oldValue else { return }
            let new = machine
            machine = oldValue; releaseAll(); machine = new
        }
    }
    /// NES: the second controller drives player 1 and the first player 2.
    var swapControllers = false { didSet { if swapControllers != oldValue && machine == .nes { sendPads() } } }
    /// NES: the keyboard keys of player 1. Held keys are let go when it changes.
    var nesKeyMap = NESKeyMap.standard {
        didSet { if nesKeyMap != oldValue { nesKeys.removeAll(); if machine == .nes { sendPads() } } }
    }
    var onTurbo: (Bool) -> Void = { _ in }
    var onMatrixChange: (Set<MatrixKey>) -> Void = { _ in }

    private var held: [Int: KeyCombo] = [:]
    private var modifiers: Set<Int> = []        // modifier keyCodes currently down
    private(set) var virtualKeys: Set<MatrixKey> = []
    private var gamepad: UInt8 = 0
    private var sentMatrix: Set<MatrixKey> = []
    private var sentKempston: UInt8 = 0
    private var nesKeys: Set<Int> = []
    private var nesControllers: [PadButtons] = []
    private var sentPads: (UInt8, UInt8) = (0, 0)

    // Raw device-dependent modifier bits (IOKit NX_DEVICE*KEYMASK).
    private static let modBits: [(code: Int, mask: UInt)] = [
        (kVK_Shift, 0x2), (kVK_RightShift, 0x4), (kVK_Control, 0x1), (kVK_RightControl, 0x2000),
        (kVK_Option, 0x20), (kVK_RightOption, 0x40),
    ]

    func keyDown(_ e: NSEvent) {
        let code = Int(e.keyCode)
        if code == kVK_Tab { if !e.isARepeat { onTurbo(true) }; return }
        if e.modifierFlags.contains(.command) { return }
        if e.isARepeat { return }
        if machine == .nes {
            if nesKeyMap.button(keyCode: code) != 0 { nesKeys.insert(code); sendPads() }
            return
        }
        // Only the left Shift (CAPS SHIFT) selects the shifted punctuation; Right Shift is SYMBOL SHIFT.
        let shift = modifiers.contains(kVK_Shift)
        if let c = KeyMap.combo(keyCode: code, shift: shift, joystick: joystick) {
            held[code] = c
            recompute()
        }
    }

    func keyUp(_ e: NSEvent) {
        let code = Int(e.keyCode)
        if code == kVK_Tab { onTurbo(false); return }
        if nesKeys.remove(code) != nil { sendPads() }
        if held.removeValue(forKey: code) != nil { recompute() }
    }

    /// The modifier keys that are down after a flagsChanged event.
    static func modifierKeys(_ e: NSEvent) -> Set<Int> {
        let raw = e.modifierFlags.rawValue
        var mods = Set<Int>()
        for (code, mask) in modBits where raw & mask != 0 { mods.insert(code) }
        // Fallback for keyboards that don't report device bits: use the generic flag.
        if raw & 0x26 == 0 && e.modifierFlags.contains(.shift) { mods.insert(Int(e.keyCode) == kVK_RightShift ? kVK_RightShift : kVK_Shift) }
        return mods
    }

    func flagsChanged(_ e: NSEvent) {
        let mods = Self.modifierKeys(e)
        if mods != modifiers {
            modifiers = mods
            if machine == .nes { sendPads() } else { recompute() }
        }
    }

    func setVirtualKeys(_ keys: Set<MatrixKey>) { virtualKeys = keys; if machine == .spectrum { recompute() } }
    func setGamepad(_ s: UInt8) { gamepad = s; recompute() }
    func setNESControllers(_ pads: [PadButtons]) { nesControllers = pads; sendPads() }

    private func sendPads() {
        let keys = nesKeys.union(modifiers).reduce(UInt8(0)) { $0 | nesKeyMap.button(keyCode: $1) }
        let p = NESInput.ports(keyboard: keys, pads: nesControllers, swapped: swapControllers)
        if p != sentPads { sentPads = p; send(.nesPads(p.0, p.1)) }
    }

    func releaseAll() {
        held.removeAll(); modifiers.removeAll(); virtualKeys.removeAll(); gamepad = 0
        nesKeys.removeAll(); nesControllers = []
        onTurbo(false)
        if machine == .nes {
            sentPads = (0, 0)
            send(.nesPads(0, 0))
            return
        }
        sentMatrix.removeAll(); sentKempston = 0
        send(.releaseAllKeys)
        send(.kempston(0))
        onMatrixChange([])
    }

    private func recompute() {
        var matrix = Set<MatrixKey>()
        var kemp = gamepad
        var suppressCaps = false
        for c in held.values {
            for k in c.keys { matrix.insert(k) }
            kemp |= c.kempston
            suppressCaps = suppressCaps || c.suppressCaps
        }
        let physCaps = modifiers.contains(kVK_Shift)
        if modifiers.contains(kVK_RightShift) { matrix.insert(.sym) }
        if modifiers.contains(kVK_Control) || modifiers.contains(kVK_RightControl) || modifiers.contains(kVK_RightOption) { matrix.insert(.sym) }
        if modifiers.contains(kVK_Option) {
            switch joystick {
            case .keyboard: matrix.insert(.sym)
            case .kempston: kemp |= KeyMap.kFire
            case .cursor: matrix.insert(.k0)
            }
        }
        if physCaps { matrix.insert(.caps) }
        if suppressCaps { matrix.remove(.caps) }
        matrix.formUnion(virtualKeys)

        for k in matrix.subtracting(sentMatrix) { send(.key(row: k.row, bit: k.bit, pressed: true)) }
        for k in sentMatrix.subtracting(matrix) { send(.key(row: k.row, bit: k.bit, pressed: false)) }
        if matrix != sentMatrix { sentMatrix = matrix; onMatrixChange(matrix) }
        if kemp != sentKempston { sentKempston = kemp; send(.kempston(kemp)) }
    }
}
