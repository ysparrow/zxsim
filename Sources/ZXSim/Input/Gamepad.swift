import Foundation
import GameController

/// Maps GameController pads to Kempston bits.
@MainActor
final class GamepadManager {
    var onState: (UInt8) -> Void = { _ in }
    private var states: [ObjectIdentifier: UInt8] = [:]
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
        attached.formIntersection(ids)
        for c in current where !attached.contains(ObjectIdentifier(c)) { attached.insert(ObjectIdentifier(c)); attach(c) }
        publish()
    }

    private func attach(_ c: GCController) {
        let id = ObjectIdentifier(c)
        let handler: @Sendable (UInt8) -> Void = { [weak self] s in
            MainActor.assumeIsolated { self?.states[id] = s; self?.publish() }
        }
        if let pad = c.extendedGamepad {
            pad.valueChangedHandler = { pad, _ in handler(Self.state(pad)) }
        } else if let micro = c.microGamepad {
            micro.reportsAbsoluteDpadValues = true
            micro.valueChangedHandler = { pad, _ in
                var s: UInt8 = 0
                if pad.dpad.right.value > 0.5 { s |= KeyMap.kRight }
                if pad.dpad.left.value > 0.5 { s |= KeyMap.kLeft }
                if pad.dpad.down.value > 0.5 { s |= KeyMap.kDown }
                if pad.dpad.up.value > 0.5 { s |= KeyMap.kUp }
                if pad.buttonA.isPressed || pad.buttonX.isPressed { s |= KeyMap.kFire }
                handler(s)
            }
        }
        logErr("gamepad connected: \(c.vendorName ?? "unknown")")
    }

    private nonisolated static func state(_ pad: GCExtendedGamepad) -> UInt8 {
        var s: UInt8 = 0
        let ax = pad.dpad.xAxis.value != 0 ? pad.dpad.xAxis.value : pad.leftThumbstick.xAxis.value
        let ay = pad.dpad.yAxis.value != 0 ? pad.dpad.yAxis.value : pad.leftThumbstick.yAxis.value
        if ax > 0.5 { s |= KeyMap.kRight }
        if ax < -0.5 { s |= KeyMap.kLeft }
        if ay > 0.5 { s |= KeyMap.kUp }
        if ay < -0.5 { s |= KeyMap.kDown }
        if pad.buttonA.isPressed || pad.buttonB.isPressed || pad.buttonX.isPressed || pad.buttonY.isPressed
            || pad.leftShoulder.isPressed || pad.rightShoulder.isPressed || pad.rightTrigger.isPressed { s |= KeyMap.kFire }
        return s
    }

    private func publish() { onState(states.values.reduce(0, |)) }
}
