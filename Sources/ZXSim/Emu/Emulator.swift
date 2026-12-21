import Foundation
import QuartzCore
import ZXMachine

struct EmuStatus: Sendable {
    var fps: Double = 0
    var frames: UInt64 = 0
    var paused = false
    var turbo = false
    var audioPaced = false
    var tapePresent = false
    var tapePlaying = false
    var tapeAtEnd = false
    var tapeBlock = 0
    var tapeBlockCount = 0
    var tapeGeneration = 0
    var tapeBlocks: [String] = []
    var hasDisk = [false, false, false, false]
    var dirty = [false, false, false, false]
    var diskActivity = -1          // drive index or -1
    var betaAvailable = false
    var audioLevel = 0
    var underruns = 0
    // Tape recording (SAVE)
    var recordedBlocks = 0
    var recordedUnsaved = 0
    /// 0 idle, 1 armed by the user, 2 recording a ROM SAVE in real time
    var recording = 0
}

enum EmuCommand: Sendable {
    case reset
    case setPaused(Bool)
    case setTurbo(Bool)
    case key(row: Int, bit: Int, pressed: Bool)
    case releaseAllKeys
    case kempston(UInt8)
    case loadFile(Data, name: String, completion: @Sendable (String?) -> Void)
    case insertDisk(drive: Int, Data, name: String, completion: @Sendable (String?) -> Void)
    case ejectDisk(Int)
    case exportDisk(drive: Int, completion: @Sendable (Data?) -> Void)
    case loadTRDOSROM(Data, completion: @Sendable (Bool) -> Void)
    case ejectTape
    case tapePlay
    case tapeStop
    case tapeRewind
    case tapeSeek(Int)
    case setFastLoad(Bool)
    case setAutoTape(Bool)
    case setAutoLoad(Bool)
    case setTapeSound(Bool)
    // Save states (see StateSupport.swift): a complete .zxstate, its restore, and a standard .z80 export.
    case saveState(title: String, completion: @Sendable (Data?) -> Void)
    case loadState(Data, completion: @Sendable (_ error: String?, _ warning: String?) -> Void)
    case exportZ80(completion: @Sendable (Data?) -> Void)
    case setFastSave(Bool)
    case setRecording(Bool)
    case clearRecorded
    case markRecordedSaved
    case insertRecordedTape(completion: @Sendable (String?) -> Void)
    /// Serialises the recorded tape; the completion gets the bytes or an error message.
    case exportRecorded(tzx: Bool, completion: @Sendable (Data?, String?) -> Void)
    /// Inserts a tape (no reset) and moves it to the given block.
    case insertTape(Data, name: String, block: Int, completion: @Sendable (String?) -> Void)
}

/// Owns the ZXMachine and the emulation thread. The machine pointer is touched ONLY
/// from that thread; everything else goes through the lock-protected command queue.
final class Emulator: @unchecked Sendable {
    private let rom: Data
    private let ring: AudioRing
    private let mailbox: FrameMailbox
    private let sampleRate: Int
    private let audioAvailable: Bool

    private let cmdLock = UnfairLock()
    private var commands: [EmuCommand] = []
    private let statusLock = UnfairLock()
    private var statusValue = EmuStatus()
    private var stopFlag = false
    private var thread: Thread?
    private let finished = DispatchSemaphore(value: 0)

    /// Target audio buffer fill (seconds): the emulation thread runs a frame whenever
    /// the ring drops below this, which locks frame production to the audio clock.
    static let targetLatency = 0.035
    static let frameSeconds = Double(ZX_TSTATES_PER_FRAME) / Double(ZX_CPU_CLOCK)   // 1/50.08 s

    init(rom: Data, ring: AudioRing, mailbox: FrameMailbox, sampleRate: Int, audioAvailable: Bool) {
        self.rom = rom; self.ring = ring; self.mailbox = mailbox
        self.sampleRate = sampleRate; self.audioAvailable = audioAvailable
    }

    func start() {
        let t = Thread { [self] in self.run() }
        t.name = "ZXSim.Emulation"
        t.qualityOfService = .userInteractive
        t.threadPriority = 0.95
        thread = t
        t.start()
    }

    func stop() {
        cmdLock.withLock { stopFlag = true }
        _ = finished.wait(timeout: .now() + 2)
    }

    func send(_ c: EmuCommand) { cmdLock.withLock { commands.append(c) } }
    func status() -> EmuStatus { statusLock.withLock { statusValue } }

    // MARK: - Thread

    private struct RunState {
        var paused = false
        var turbo = false
        var tapeGen = 0
        var tapeBlocks: [String] = []
        var lastTape: OpaquePointer?
        var offset: Double? = nil        // wall - audioTime PLL
        var audioSamples: UInt64 = 0
        var fpsWindowStart = CACurrentMediaTime()
        var fpsFrames = 0
        var fps = 0.0
        var lastStatus = 0.0
        var audioPaced = false
        var lastFrameWall = 0.0
    }

    private func run() {
        let m: OpaquePointer? = rom.withUnsafeBytes { raw in
            zx_machine_create(raw.bindMemory(to: UInt8.self).baseAddress)
        }
        guard let m else { logErr("zx_machine_create failed"); finished.signal(); return }
        zx_machine_set_audio_rate(m, Int32(sampleRate))
        var st = RunState()
        var scratch = [Float](repeating: 0, count: 16384)
        var wallNext = CACurrentMediaTime()
        let target = Int(Self.targetLatency * Double(sampleRate))

        while true {
            let (cmds, stop): ([EmuCommand], Bool) = cmdLock.withLock {
                let c = commands; commands.removeAll(keepingCapacity: true); return (c, stopFlag)
            }
            if stop { break }
            for c in cmds { handle(c, m, &st) }

            if st.paused {
                publishStatus(m, &st, force: false)
                Thread.sleep(forTimeInterval: 0.004)
                wallNext = CACurrentMediaTime(); st.offset = nil
                continue
            }

            let now = CACurrentMediaTime()
            if st.turbo {
                runFrame(m, &st, &scratch, pushAudio: false, wall: now)
                publishStatus(m, &st, force: false)
                // ~25x real time ceiling so the UI thread is never starved.
                Thread.sleep(forTimeInterval: 0.0008)
                wallNext = CACurrentMediaTime(); st.offset = nil
                continue
            }

            let audioAlive = audioAvailable && ring.secondsSinceLastRead < 0.25
            if audioAlive {
                if !st.audioPaced { st.audioPaced = true; st.offset = nil; ring.clear() }
                var n = 0
                while ring.level < target && n < 4 {
                    runFrame(m, &st, &scratch, pushAudio: true, wall: CACurrentMediaTime())
                    n += 1
                }
                if n > 1 { st.offset = nil }       // catching up: timestamps unreliable
                if n == 0 { Thread.sleep(forTimeInterval: 0.0007) }
                wallNext = CACurrentMediaTime()
            } else {
                st.audioPaced = false
                if now >= wallNext {
                    runFrame(m, &st, &scratch, pushAudio: false, wall: wallNext)
                    wallNext += Self.frameSeconds
                    if wallNext < now - 0.1 { wallNext = now }
                } else {
                    Thread.sleep(forTimeInterval: min(wallNext - now, 0.002))
                }
            }
            publishStatus(m, &st, force: false)
        }
        zx_machine_free(m)
        finished.signal()
    }

    private func runFrame(_ m: OpaquePointer, _ st: inout RunState, _ scratch: inout [Float], pushAudio: Bool, wall: Double) {
        zx_machine_run_frame(m)
        // Smoothed presentation timestamp: audio time is exact, wall time is jittery;
        // a slow PLL on (wall - audioTime) gives evenly spaced frame stamps.
        let audioTime = Double(st.audioSamples) / Double(sampleRate)
        var ts = wall
        if pushAudio {
            let measured = wall - audioTime
            if let o = st.offset { st.offset = o + 0.03 * (measured - o) } else { st.offset = measured }
            ts = st.offset! + audioTime
        }
        if let fb = zx_machine_framebuffer(m) { mailbox.publish(fb, timestamp: ts) }

        let n = scratch.withUnsafeMutableBufferPointer { zx_machine_audio_read(m, $0.baseAddress, $0.count) }
        if pushAudio && n > 0 {
            scratch.withUnsafeBufferPointer { _ = ring.write($0.baseAddress!, count: n) }
            st.audioSamples &+= UInt64(n)
        }
        st.fpsFrames += 1
        let t = CACurrentMediaTime()
        if t - st.fpsWindowStart >= 0.5 {
            st.fps = Double(st.fpsFrames) / (t - st.fpsWindowStart)
            st.fpsFrames = 0; st.fpsWindowStart = t
        }
    }

    private static func cstr(_ a: [CChar]) -> String {
        String(decoding: a.prefix { $0 != 0 }.map { UInt8(bitPattern: $0) }, as: UTF8.self)
    }

    private func handle(_ c: EmuCommand, _ m: OpaquePointer, _ st: inout RunState) {
        switch c {
        case .reset: zx_machine_reset(m)
        case .setPaused(let p): st.paused = p; ring.setCountingUnderruns(!p && !st.turbo)
        case .setTurbo(let t): st.turbo = t; ring.setCountingUnderruns(!t && !st.paused)
        case .key(let r, let b, let p): zx_machine_key(m, Int32(r), Int32(b), p ? 1 : 0)
        case .releaseAllKeys: zx_machine_release_all_keys(m)
        case .kempston(let s): zx_machine_kempston(m, s)
        case .loadFile(let data, let name, let done):
            var err = [CChar](repeating: 0, count: 256)
            let ok = data.withUnsafeBytes { raw -> Int32 in
                zx_machine_load_file(m, raw.bindMemory(to: UInt8.self).baseAddress, data.count, name, &err, err.count)
            }
            st.tapeGen += 1
            done(ok != 0 ? nil : (Self.cstr(err).isEmpty ? "Could not load \(name)" : Self.cstr(err)))
        case .insertDisk(let drive, let data, let name, let done):
            guard let b = zx_machine_beta(m) else { done("The disk interface is not available in this machine build."); return }
            var err = [CChar](repeating: 0, count: 256)
            let ok = data.withUnsafeBytes { raw -> Int32 in
                zx_beta_insert(b, Int32(drive), raw.bindMemory(to: UInt8.self).baseAddress, data.count, name, &err, err.count)
            }
            done(ok != 0 ? nil : (Self.cstr(err).isEmpty ? "Could not insert \(name)" : Self.cstr(err)))
        case .ejectDisk(let d):
            if let b = zx_machine_beta(m) { zx_beta_eject(b, Int32(d)) }
        case .exportDisk(let d, let done):
            guard let b = zx_machine_beta(m) else { done(nil); return }
            let need = zx_beta_export_trd(b, Int32(d), nil, 0)
            if need == 0 { done(nil); return }
            var out = Data(count: need)
            let got = out.withUnsafeMutableBytes { zx_beta_export_trd(b, Int32(d), $0.bindMemory(to: UInt8.self).baseAddress, need) }
            done(got > 0 ? out.prefix(got) : nil)
        case .loadTRDOSROM(let data, let done):
            let ok = data.withUnsafeBytes { zx_machine_load_trdos_rom(m, $0.bindMemory(to: UInt8.self).baseAddress, data.count) }
            done(ok != 0)
        case .ejectTape: zx_machine_eject_tape(m); st.tapeGen += 1
        case .tapePlay: if let t = zx_machine_tape(m) { zx_tape_play(t) }
        case .tapeStop: if let t = zx_machine_tape(m) { zx_tape_stop(t) }
        case .tapeRewind: if let t = zx_machine_tape(m) { zx_tape_rewind(t) }
        case .tapeSeek(let i): if let t = zx_machine_tape(m) { zx_tape_seek_block(t, Int32(i)) }
        case .setFastLoad(let on): zx_machine_set_fast_load(m, on ? 1 : 0)
        case .setAutoTape(let on): zx_machine_set_auto_tape(m, on ? 1 : 0)
        case .setAutoLoad(let on): zx_machine_set_auto_load(m, on ? 1 : 0)
        case .setTapeSound(let on): zx_machine_set_tape_sound(m, on ? 1 : 0)
        case .saveState(let title, let done): done(StateCodec.save(machine: m, title: title, date: Date()))
        case .loadState(let data, let done):
            let r = StateCodec.load(machine: m, data: data)
            if r.error == nil {
                st.tapeGen += 1
                ring.clear()                  // the audio queued for the old machine
                st.offset = nil
                if let fb = zx_machine_framebuffer(m) { mailbox.publish(fb, timestamp: CACurrentMediaTime()) }   // shows even while paused
            }
            done(r.error, r.warning)
        case .exportZ80(let done): done(StateCodec.z80(machine: m))
        case .setFastSave(let on): zx_machine_set_fast_save(m, on ? 1 : 0)
        case .setRecording(let on): zx_machine_tape_record(m, on ? 1 : 0)
        case .clearRecorded: zx_machine_clear_recorded(m)
        case .markRecordedSaved: zx_machine_recorded_mark_saved(m)
        case .insertRecordedTape(let done):
            var err = [CChar](repeating: 0, count: 256)
            let ok = zx_machine_insert_recorded_tape(m, &err, err.count)
            st.tapeGen += 1
            done(ok != 0 ? nil : Self.cstr(err))
        case .exportRecorded(let tzx, let done):
            var err = [CChar](repeating: 0, count: 256)
            let fmt = tzx ? ZX_TAPE_TZX : ZX_TAPE_TAP
            let need = zx_machine_export_recorded(m, fmt, nil, 0, &err, err.count)
            if need == 0 { done(nil, Self.cstr(err)); break }
            var out = Data(count: need)
            let got = out.withUnsafeMutableBytes { zx_machine_export_recorded(m, fmt, $0.bindMemory(to: UInt8.self).baseAddress, need, &err, err.count) }
            done(got == need ? out : nil, got == need ? nil : Self.cstr(err))
        case .insertTape(let data, let name, let block, let done):
            var err = [CChar](repeating: 0, count: 256)
            let ok = data.withUnsafeBytes { raw -> Int32 in
                zx_machine_insert_tape(m, raw.bindMemory(to: UInt8.self).baseAddress, data.count, ZX_TAPE_AUTO, &err, err.count)
            }
            if ok != 0, let t = zx_machine_tape(m) { zx_tape_seek_block(t, Int32(block)) }
            st.tapeGen += 1
            done(ok != 0 ? nil : (Self.cstr(err).isEmpty ? "Could not insert \(name)" : Self.cstr(err)))
        }
        publishStatus(m, &st, force: true)
    }

    private func publishStatus(_ m: OpaquePointer, _ st: inout RunState, force: Bool) {
        let now = CACurrentMediaTime()
        if !force && now - st.lastStatus < 0.1 { return }
        st.lastStatus = now
        var s = EmuStatus()
        s.fps = st.fps; s.paused = st.paused; s.turbo = st.turbo; s.audioPaced = st.audioPaced
        s.frames = zx_machine_frame_count(m)
        if let t = zx_machine_tape(m) {
            s.tapePresent = true
            s.tapePlaying = zx_tape_is_playing(t) != 0
            s.tapeAtEnd = zx_tape_at_end(t) != 0
            s.tapeBlock = Int(zx_tape_current_block(t))
            s.tapeBlockCount = Int(zx_tape_block_count(t))
            if st.lastTape != t || st.tapeBlocks.count != s.tapeBlockCount || force {
                if st.lastTape != t || st.tapeBlocks.count != s.tapeBlockCount { st.tapeGen += 1 }
                st.lastTape = t
                st.tapeBlocks = (0..<s.tapeBlockCount).map { i in
                    zx_tape_block_desc(t, Int32(i)).map { String(cString: $0) } ?? "Block \(i)"
                }
            }
        } else {
            st.lastTape = nil
            if !st.tapeBlocks.isEmpty { st.tapeBlocks = []; st.tapeGen += 1 }
        }
        s.tapeGeneration = st.tapeGen
        s.tapeBlocks = st.tapeBlocks
        if let b = zx_machine_beta(m) {
            s.betaAvailable = true
            for d in 0..<4 {
                s.hasDisk[d] = zx_beta_has_disk(b, Int32(d)) != 0
                s.dirty[d] = zx_beta_is_dirty(b, Int32(d)) != 0
            }
            var drv: Int32 = 0
            if zx_beta_activity(b, &drv) != 0 { s.diskActivity = Int(drv) }
        }
        s.audioLevel = ring.level
        s.underruns = ring.underrunCount
        s.recordedBlocks = Int(zx_machine_recorded_block_count(m))
        s.recordedUnsaved = Int(zx_machine_recorded_unsaved(m))
        s.recording = Int(zx_machine_tape_recording(m))
        statusLock.withLock { statusValue = s }
    }
}
