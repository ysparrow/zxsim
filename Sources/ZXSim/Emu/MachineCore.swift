import Foundation
import QuartzCore

enum MachineKind: String, Codable, Sendable, CaseIterable { case spectrum, nes }

/// One emulated machine as the Emulator drives it. Every member is used on the emulation thread only.
protocol MachineCore: AnyObject {
    var kind: MachineKind { get }
    /// Duration of one frame, for wall-clock pacing.
    var frameSeconds: Double { get }
    func runFrame()
    /// Publishes the current framebuffer.
    func publish(to mailbox: FrameMailbox, timestamp: Double)
    /// Takes the audio produced so far; returns the number of samples.
    func readAudio(into buf: UnsafeMutableBufferPointer<Float>) -> Int
    /// A command for this machine (see `EmuCommand.target`); it may not be the active one.
    func handle(_ c: EmuCommand, _ ctx: CoreContext)
    /// Status while this is the active machine.
    func fillStatus(_ s: inout EmuStatus, force: Bool)
    /// Unsaved data, reported while another machine is active (quit warnings depend on it).
    func fillUnsavedStatus(_ s: inout EmuStatus)
    /// Called several times a second on every core, active or not, paused or not.
    func tick(now: Double)
    func close()
}

extension MachineCore {
    func fillUnsavedStatus(_ s: inout EmuStatus) {}
    func tick(now: Double) {}
}

/// What a core may do to the Emulator while handling a command.
final class CoreContext {
    private let ring: AudioRing
    private let mailbox: FrameMailbox
    var active: (any MachineCore)?
    var clockReset = false

    init(ring: AudioRing, mailbox: FrameMailbox) { self.ring = ring; self.mailbox = mailbox }

    /// The picture and sound of `core` jumped (state loaded, machine switched): drop the queued
    /// audio, restart the timestamp PLL and show its frame at once. No effect unless it is active.
    func discontinuity(_ core: any MachineCore) {
        guard core === active else { return }
        ring.clear()
        clockReset = true
        core.publish(to: mailbox, timestamp: CACurrentMediaTime())
    }
}
