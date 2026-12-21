import Foundation
import AVFoundation
import QuartzCore

/// Single-producer / single-consumer sample ring. The consumer (Core Audio render
/// thread) only ever try-locks, so it never blocks; the producer is the emulation thread.
final class AudioRing: @unchecked Sendable {
    let capacity: Int
    private let buf: UnsafeMutablePointer<Float>
    private var head = 0          // total samples consumed
    private var tail = 0          // total samples produced
    private var lastRead: Double = 0
    private var underruns = 0
    private var primed = false
    private var counting = true
    private let lk = UnfairLock()

    init(capacity: Int = 1 << 15) {
        self.capacity = capacity
        buf = .allocate(capacity: capacity)
        buf.initialize(repeating: 0, count: capacity)
    }
    deinit { buf.deallocate() }

    var level: Int { lk.withLock { tail - head } }
    var secondsSinceLastRead: Double { lk.withLock { lastRead == 0 ? .infinity : CACurrentMediaTime() - lastRead } }
    var underrunCount: Int { lk.withLock { underruns } }

    /// Underruns are expected while paused / in turbo; don't count them then.
    func setCountingUnderruns(_ on: Bool) { lk.withLock { counting = on } }
    func clear() { lk.withLock { head = tail } }

    @discardableResult
    func write(_ src: UnsafePointer<Float>, count: Int) -> Int {
        lk.lock(); defer { lk.unlock() }
        let n = min(count, capacity - (tail - head))
        if n <= 0 { return 0 }
        let start = tail % capacity
        let first = min(n, capacity - start)
        memcpy(buf + start, src, first * 4)
        if n > first { memcpy(buf, src + first, (n - first) * 4) }
        tail += n
        return n
    }

    /// Real-time safe: try-lock only; fills the remainder with silence.
    func read(into dst: UnsafeMutablePointer<Float>, count: Int) {
        guard lk.tryLock() else { memset(dst, 0, count * 4); return }
        let avail = tail - head
        let n = min(count, avail)
        if n > 0 {
            let start = head % capacity
            let first = min(n, capacity - start)
            memcpy(dst, buf + start, first * 4)
            if n > first { memcpy(dst + first, buf, (n - first) * 4) }
            head += n
        }
        if n < count {
            memset(dst + n, 0, (count - n) * 4)
            if primed && counting { underruns += 1 }
        } else { primed = true }
        lastRead = CACurrentMediaTime()
        lk.unlock()
    }
}

/// AVAudioEngine output pulling from the ring. Not main-actor isolated: the render
/// block runs on the audio thread.
final class AudioOutput: @unchecked Sendable {
    let ring = AudioRing()
    private let engine = AVAudioEngine()
    private(set) var sampleRate: Double = 48000
    private(set) var started = false
    var onRateChange: (@Sendable (Double) -> Void)?
    private var observer: NSObjectProtocol?

    func start() {
        let outRate = engine.outputNode.outputFormat(forBus: 0).sampleRate
        sampleRate = outRate > 8000 ? outRate : 48000
        guard let fmt = AVAudioFormat(commonFormat: .pcmFormatFloat32, sampleRate: sampleRate, channels: 1, interleaved: false) else { return }
        let node = Self.makeNode(format: fmt, ring: ring)
        engine.attach(node)
        engine.connect(node, to: engine.mainMixerNode, format: fmt)
        do {
            try engine.start()
            started = true
        } catch {
            logErr("audio engine failed to start: \(error) (falling back to wall-clock pacing)")
        }
        observer = NotificationCenter.default.addObserver(forName: .AVAudioEngineConfigurationChange, object: engine, queue: .main) { [weak self] _ in
            self?.configurationChanged()
        }
    }

    private static func makeNode(format: AVAudioFormat, ring: AudioRing) -> AVAudioSourceNode {
        AVAudioSourceNode(format: format) { _, _, frameCount, abl -> OSStatus in
            let list = UnsafeMutableAudioBufferListPointer(abl)
            guard let first = list.first, let p = first.mData?.assumingMemoryBound(to: Float.self) else { return noErr }
            ring.read(into: p, count: Int(frameCount))
            if list.count > 1 {
                for i in 1..<list.count {
                    if let q = list[i].mData { memcpy(q, p, Int(frameCount) * 4) }
                }
            }
            return noErr
        }
    }

    private func configurationChanged() {
        // Output device changed: restart and report the new rate.
        let newRate = engine.outputNode.outputFormat(forBus: 0).sampleRate
        if !engine.isRunning { try? engine.start() }
        if newRate > 8000, abs(newRate - sampleRate) > 1 {
            logErr("audio rate changed \(sampleRate) -> \(newRate) (restart the app to apply)")
        }
    }

    func setMuted(_ m: Bool) { engine.mainMixerNode.outputVolume = m ? 0 : 1 }

    func stop() {
        if let o = observer { NotificationCenter.default.removeObserver(o) }
        engine.stop()
    }
}
