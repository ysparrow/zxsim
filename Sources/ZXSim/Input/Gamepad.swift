import Foundation
import GameController

/// What is held on one controller, independent of the machine it drives.
struct PadButtons: OptionSet, Sendable, Hashable {
    let rawValue: UInt16
    // D-pad or left stick.
    static let up = PadButtons(rawValue: 1 << 0), down = PadButtons(rawValue: 1 << 1)
    static let left = PadButtons(rawValue: 1 << 2), right = PadButtons(rawValue: 1 << 3)
    // Face buttons by position.
    static let south = PadButtons(rawValue: 1 << 4), east = PadButtons(rawValue: 1 << 5)
    static let west = PadButtons(rawValue: 1 << 6), north = PadButtons(rawValue: 1 << 7)
    static let leftShoulder = PadButtons(rawValue: 1 << 8), rightShoulder = PadButtons(rawValue: 1 << 9)
    static let leftTrigger = PadButtons(rawValue: 1 << 10), rightTrigger = PadButtons(rawValue: 1 << 11)
    static let menu = PadButtons(rawValue: 1 << 12), options = PadButtons(rawValue: 1 << 13)

    static let all = PadButtons(rawValue: (1 << 14) - 1)

    /// The buttons one by one, with Xbox / PlayStation names. The left stick counts as the D-pad.
    static let named: [(button: PadButtons, name: String)] = [
        (.up, "D-pad ↑"), (.down, "D-pad ↓"), (.left, "D-pad ←"), (.right, "D-pad →"),
        (.south, "A / ✕"), (.east, "B / ○"), (.west, "X / □"), (.north, "Y / △"),
        (.leftShoulder, "LB / L1"), (.rightShoulder, "RB / R1"), (.leftTrigger, "LT / L2"), (.rightTrigger, "RT / R2"),
        (.menu, "Menu"), (.options, "Options"),
    ]
    var name: String { Self.named.filter { contains($0.button) }.map(\.name).joined(separator: " or ") }

    /// The buttons that are Kempston fire.
    static let kempstonFire: PadButtons = [.south, .east, .west, .north, .leftShoulder, .rightShoulder, .rightTrigger]

    /// All pads drive the one Kempston port.
    static func kempston(_ pads: [PadButtons]) -> UInt8 {
        let b = pads.reduce(into: PadButtons()) { $0.formUnion($1) }
        var s: UInt8 = 0
        if b.contains(.right) { s |= KeyMap.kRight }
        if b.contains(.left) { s |= KeyMap.kLeft }
        if b.contains(.down) { s |= KeyMap.kDown }
        if b.contains(.up) { s |= KeyMap.kUp }
        if !b.isDisjoint(with: kempstonFire) { s |= KeyMap.kFire }
        return s
    }
}

/// Reports the state of the GameController pads.
@MainActor
final class GamepadManager {
    /// One entry per controller, in the order they were connected.
    var onState: ([PadButtons]) -> Void = { _ in }
    /// The names of the controllers, in the same order.
    private(set) var names: [String] = []
    private var states: [ObjectIdentifier: PadButtons] = [:]
    private var order: [ObjectIdentifier] = []
    private var observers: [NSObjectProtocol] = []

    func start() {
        GCController.shouldMonitorBackgroundEvents = false
        let nc = NotificationCenter.default
        observers.append(nc.addObserver(forName: .GCControllerDidConnect, object: nil, queue: .main) { [weak self] _ in
            MainActor.assumeIsolated { self?.refresh() }
        })
        observers.append(nc.addObserver(forName: .GCControllerDidDisconnect, object: nil, queue: .main) { [weak self] _ in
            MainActor.assumeIsolated { self?.refresh() }
        })
        refresh()
    }

    private var attached: Set<ObjectIdentifier> = []

    private func refresh() {
        let current = GCController.controllers()
        let ids = Set(current.map { ObjectIdentifier($0) })
        states = states.filter { ids.contains($0.key) }
        order.removeAll { !ids.contains($0) }
        attached.formIntersection(ids)
        for c in current where !attached.contains(ObjectIdentifier(c)) { attached.insert(ObjectIdentifier(c)); attach(c) }
        names = order.map { id in current.first { ObjectIdentifier($0) == id }?.vendorName ?? "Gamepad" }
        publish()
    }

    private func attach(_ c: GCController) {
        let id = ObjectIdentifier(c)
        if c.extendedGamepad != nil || c.microGamepad != nil { order.append(id) }
        let handler: @Sendable (PadButtons) -> Void = { [weak self] s in
            MainActor.assumeIsolated { self?.states[id] = s; self?.publish() }
        }
        if let pad = c.extendedGamepad {
            pad.valueChangedHandler = { pad, _ in handler(Self.state(pad)) }
        } else if let micro = c.microGamepad {
            micro.reportsAbsoluteDpadValues = true
            micro.valueChangedHandler = { pad, _ in
                var s: PadButtons = []
                if pad.dpad.right.value > 0.5 { s.insert(.right) }
                if pad.dpad.left.value > 0.5 { s.insert(.left) }
                if pad.dpad.down.value > 0.5 { s.insert(.down) }
                if pad.dpad.up.value > 0.5 { s.insert(.up) }
                if pad.buttonA.isPressed { s.insert(.south) }
                if pad.buttonX.isPressed { s.insert(.west) }
                if pad.buttonMenu.isPressed { s.insert(.menu) }
                handler(s)
            }
        }
        logErr("gamepad connected: \(c.vendorName ?? "unknown")")
    }

    private nonisolated static func state(_ pad: GCExtendedGamepad) -> PadButtons {
        var s: PadButtons = []
        let ax = pad.dpad.xAxis.value != 0 ? pad.dpad.xAxis.value : pad.leftThumbstick.xAxis.value
        let ay = pad.dpad.yAxis.value != 0 ? pad.dpad.yAxis.value : pad.leftThumbstick.yAxis.value
        if ax > 0.5 { s.insert(.right) }
        if ax < -0.5 { s.insert(.left) }
        if ay > 0.5 { s.insert(.up) }
        if ay < -0.5 { s.insert(.down) }
        let buttons: [(Bool, PadButtons)] = [
            (pad.buttonA.isPressed, .south), (pad.buttonB.isPressed, .east),
            (pad.buttonX.isPressed, .west), (pad.buttonY.isPressed, .north),
            (pad.leftShoulder.isPressed, .leftShoulder), (pad.rightShoulder.isPressed, .rightShoulder),
            (pad.leftTrigger.isPressed, .leftTrigger), (pad.rightTrigger.isPressed, .rightTrigger),
            (pad.buttonMenu.isPressed, .menu), (pad.buttonOptions?.isPressed ?? false, .options),
        ]
        for (pressed, b) in buttons where pressed { s.insert(b) }
        return s
    }

    private func publish() { onState(order.map { states[$0] ?? [] }) }
}
