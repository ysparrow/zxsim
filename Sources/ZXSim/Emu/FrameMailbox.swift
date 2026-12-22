import Foundation
import ZXMachine
import NESMachine

/// Geometry and signal description of a frame. The renderer rebuilds its textures when this
/// changes, so values that differ from frame to frame live in `FrameSignalPhase` instead.
struct FrameFormat: Equatable, Sendable {
    var kind: MachineKind
    var width: Int
    var height: Int
    /// 1: 8-bit palette indices; 2: 16-bit (NES, see nesmachine.h).
    var bytesPerPixel: Int
    /// Width / height of one source pixel on screen.
    var pixelAspect: Float
    /// Nominal duration of a frame.
    var frameSeconds: Double
    // NES composite signal (NESFrameInfo); zero for the Spectrum.
    var nesRegion: Int = 0
    var samplesPerDot: Int = 0
    var phasePerLine: Int = 0

    var byteCount: Int { width * height * bytesPerPixel }

    static let spectrum = FrameFormat(kind: .spectrum, width: Int(ZX_SCREEN_W), height: Int(ZX_SCREEN_H),
                                      bytesPerPixel: 1, pixelAspect: 1.0546,
                                      frameSeconds: Double(ZX_TSTATES_PER_FRAME) / Double(ZX_CPU_CLOCK))
    /// NTSC NES; the NES core publishes the values of the region it runs.
    static let nesNTSC = FrameFormat(kind: .nes, width: Int(NES_SCREEN_W), height: Int(NES_SCREEN_H),
                                     bytesPerPixel: 2, pixelAspect: 8.0 / 7.0, frameSeconds: 1 / 60.0988,
                                     nesRegion: 1, samplesPerDot: 8, phasePerLine: 4)

    /// The format of a machine before it has produced a frame.
    static func nominal(_ kind: MachineKind) -> FrameFormat { kind == .spectrum ? spectrum : nesNTSC }
}

/// The part of the NES signal description that changes every frame.
struct FrameSignalPhase: Equatable, Sendable {
    var phase = 0
    var firstLineOdd = false
}

/// Lock-protected triple buffer of palette-index frames: the emulation thread
/// publishes, the renderer picks up the newest complete frame without copying under lock.
final class FrameMailbox: @unchecked Sendable {
    // The Spectrum frame.
    static let width = Int(ZX_SCREEN_W)
    static let height = Int(ZX_SCREEN_H)
    static let size = width * height
    /// Bytes per slot: the largest frame of any machine.
    static let capacity = max(FrameFormat.spectrum.byteCount, FrameFormat.nesNTSC.byteCount)

    private let slots: [UnsafeMutableRawPointer]
    private var ts = [Double](repeating: 0, count: 3)
    private var seqs = [UInt64](repeating: 0, count: 3)
    private var formats = [FrameFormat](repeating: .spectrum, count: 3)
    private var phases = [FrameSignalPhase](repeating: FrameSignalPhase(), count: 3)
    private var w = 0, m = 1, r = 2
    private var fresh = false
    private var counter: UInt64 = 0
    private let lk = UnfairLock()

    init() {
        slots = (0..<3).map { _ in
            let p = UnsafeMutableRawPointer.allocate(byteCount: FrameMailbox.capacity, alignment: 16)
            p.initializeMemory(as: UInt8.self, repeating: 0, count: FrameMailbox.capacity)
            return p
        }
    }
    deinit { slots.forEach { $0.deallocate() } }

    /// Writer side (emulation thread): a Spectrum frame.
    func publish(_ src: UnsafePointer<UInt8>, timestamp: Double) {
        publish(UnsafeRawPointer(src), format: .spectrum, timestamp: timestamp)
    }

    /// Writer side: `format.byteCount` bytes.
    func publish(_ src: UnsafeRawPointer, format: FrameFormat, phase: FrameSignalPhase = FrameSignalPhase(),
                 timestamp: Double) {
        precondition(format.byteCount <= FrameMailbox.capacity, "frame too large for the mailbox")
        let dst = lk.withLock { slots[w] }
        memcpy(dst, src, format.byteCount)
        lk.withLock {
            counter += 1
            ts[w] = timestamp
            seqs[w] = counter
            formats[w] = format
            phases[w] = phase
            swap(&w, &m)
            fresh = true
        }
    }

    struct Frame {
        /// `format.byteCount` bytes.
        let data: UnsafePointer<UInt8>
        let seq: UInt64
        let timestamp: Double
        let isNew: Bool
        let format: FrameFormat
        let phase: FrameSignalPhase
    }

    /// Reader side (render thread). The returned pointer stays valid until the next call.
    func latest() -> Frame? {
        lk.withLock {
            let isNew = fresh
            if fresh { swap(&r, &m); fresh = false }
            if seqs[r] == 0 { return nil }
            return Frame(data: UnsafePointer(slots[r].assumingMemoryBound(to: UInt8.self)), seq: seqs[r],
                         timestamp: ts[r], isNew: isNew, format: formats[r], phase: phases[r])
        }
    }
}
