import Foundation
import ZXMachine

/// Lock-protected triple buffer of palette-index frames: the emulation thread
/// publishes, the renderer picks up the newest complete frame without copying under lock.
final class FrameMailbox: @unchecked Sendable {
    static let width = Int(ZX_SCREEN_W)
    static let height = Int(ZX_SCREEN_H)
    static let size = width * height

    private let slots: [UnsafeMutablePointer<UInt8>]
    private var ts = [Double](repeating: 0, count: 3)
    private var seqs = [UInt64](repeating: 0, count: 3)
    private var w = 0, m = 1, r = 2
    private var fresh = false
    private var counter: UInt64 = 0
    private let lk = UnfairLock()

    init() {
        slots = (0..<3).map { _ in
            let p = UnsafeMutablePointer<UInt8>.allocate(capacity: FrameMailbox.size)
            p.initialize(repeating: 0, count: FrameMailbox.size)
            return p
        }
    }
    deinit { slots.forEach { $0.deallocate() } }

    /// Writer side (emulation thread).
    func publish(_ src: UnsafePointer<UInt8>, timestamp: Double) {
        let dst = lk.withLock { slots[w] }
        memcpy(dst, src, FrameMailbox.size)
        lk.withLock {
            counter += 1
            ts[w] = timestamp
            seqs[w] = counter
            swap(&w, &m)
            fresh = true
        }
    }

    struct Frame { let data: UnsafePointer<UInt8>; let seq: UInt64; let timestamp: Double; let isNew: Bool }

    /// Reader side (render thread). The returned pointer stays valid until the next call.
    func latest() -> Frame? {
        lk.withLock {
            let isNew = fresh
            if fresh { swap(&r, &m); fresh = false }
            if seqs[r] == 0 { return nil }
            return Frame(data: UnsafePointer(slots[r]), seq: seqs[r], timestamp: ts[r], isNew: isNew)
        }
    }
}
