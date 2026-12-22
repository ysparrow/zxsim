import Foundation
import QuartzCore

struct EmuStatus: Sendable {
    /// The active machine.
    var machine = MachineKind.spectrum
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
    var nes = NESStatus()
}

enum EmuCommand: Sendable {
    /// Makes another machine the active one. The inactive machine is not run.
    case activate(MachineKind)
    case reset                      // the active machine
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
    /// Creates the Spectrum when the app started without its ROM. No effect if there is one.
    case installSpectrum(rom: Data)
    // NES (see NESCore).
    /// Loads a cartridge and its battery save; a failure leaves the machine as it was.
    case nesLoad(NESCartridge, completion: @Sendable (NESLoadResult) -> Void)
    case nesPads(UInt8, UInt8)
    case nesSetRegion(NESRegionChoice)
    case nesPower
    case nesSaveState(title: String, completion: @Sendable (Data?) -> Void)
    /// `rom`: the state's game when another one is running.
    case nesLoadState(Data, rom: NESCartridge?, completion: @Sendable (NESLoadResult) -> Void)
    case nesFetchBattery(completion: @Sendable (Data?) -> Void)
    /// Writes unsaved battery RAM now; the completion gets an error message if that failed.
    case nesFlushBattery(completion: @Sendable (String?) -> Void)
}

extension EmuCommand {
    /// The machine a command belongs to; it is delivered there even when that machine is not active.
    /// nil: the command is for the active machine or for the Emulator itself.
    var target: MachineKind? {
        switch self {
        case .activate, .reset, .setPaused, .setTurbo, .installSpectrum: return nil
        case .nesLoad, .nesPads, .nesSetRegion, .nesPower, .nesSaveState, .nesLoadState, .nesFetchBattery,
             .nesFlushBattery:
            return .nes
        case .key, .releaseAllKeys, .kempston, .loadFile, .insertDisk, .ejectDisk, .exportDisk, .loadTRDOSROM,
             .ejectTape, .tapePlay, .tapeStop, .tapeRewind, .tapeSeek, .setFastLoad, .setAutoTape, .setAutoLoad,
             .setTapeSound, .saveState, .loadState, .exportZ80, .setFastSave, .setRecording, .clearRecorded,
             .markRecordedSaved, .insertRecordedTape, .exportRecorded, .insertTape:
            return .spectrum
        }
    }

    /// Calls the completion of a command whose machine does not exist, so no caller waits forever.
    func fail(_ message: String) {
        switch self {
        case .loadFile(_, _, let done): done(message)
        case .insertDisk(_, _, _, let done): done(message)
        case .exportDisk(_, let done): done(nil)
        case .loadTRDOSROM(_, let done): done(false)
        case .saveState(_, let done): done(nil)
        case .loadState(_, let done): done(message, nil)
        case .exportZ80(let done): done(nil)
        case .insertRecordedTape(let done): done(message)
        case .exportRecorded(_, let done): done(nil, message)
        case .insertTape(_, _, _, let done): done(message)
        case .nesLoad(_, let done): done(NESLoadResult(error: message))
        case .nesSaveState(_, let done): done(nil)
        case .nesLoadState(_, _, let done): done(NESLoadResult(error: message))
        case .nesFetchBattery(let done): done(nil)
        case .nesFlushBattery(let done): done(nil)
        default: break
        }
    }
}

/// Owns the machines and the emulation thread. The cores are created and touched ONLY
/// from that thread; everything else goes through the lock-protected command queue.
final class Emulator: @unchecked Sendable {
    /// Creates a core on the emulation thread. Arguments: the audio sample rate.
    typealias CoreFactory = @Sendable (_ sampleRate: Int) -> (any MachineCore)?

    private let factories: [CoreFactory]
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

    /// `rom` is the Spectrum's; without it there is no Spectrum core. `cores` adds other machines.
    init(rom: Data?, ring: AudioRing, mailbox: FrameMailbox, sampleRate: Int, audioAvailable: Bool,
         cores: [CoreFactory] = []) {
        var f: [CoreFactory] = []
        if let rom { f.append { SpectrumCore(rom: rom, sampleRate: $0) } }
        factories = f + cores
        self.ring = ring; self.mailbox = mailbox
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
        var cores: [MachineKind: any MachineCore] = [:]
        var paused = false
        var turbo = false
        var offset: Double? = nil        // wall - audioTime PLL
        var audioSamples: UInt64 = 0
        var fpsWindowStart = CACurrentMediaTime()
        var fpsFrames = 0
        var fps = 0.0
        var lastStatus = 0.0
        var audioPaced = false
    }

    private func run() {
        let ctx = CoreContext(ring: ring, mailbox: mailbox)
        var st = RunState()
        for make in factories {
            guard let core = make(sampleRate) else { continue }
            st.cores[core.kind]?.close()
            st.cores[core.kind] = core
            if ctx.active == nil || ctx.active?.kind == core.kind { ctx.active = core }
        }
        var scratch = [Float](repeating: 0, count: 16384)
        var wallNext = CACurrentMediaTime()
        let target = Int(Self.targetLatency * Double(sampleRate))

        while true {
            let (cmds, stop): ([EmuCommand], Bool) = cmdLock.withLock {
                let c = commands; commands.removeAll(keepingCapacity: true); return (c, stopFlag)
            }
            if stop { break }
            for c in cmds { handle(c, ctx, &st) }

            guard let core = ctx.active, !st.paused else {
                publishStatus(ctx, &st, force: false)
                Thread.sleep(forTimeInterval: 0.004)
                wallNext = CACurrentMediaTime(); st.offset = nil
                continue
            }

            let now = CACurrentMediaTime()
            if st.turbo {
                runFrame(core, &st, &scratch, pushAudio: false, wall: now)
                publishStatus(ctx, &st, force: false)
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
                    runFrame(core, &st, &scratch, pushAudio: true, wall: CACurrentMediaTime())
                    n += 1
                }
                if n > 1 { st.offset = nil }       // catching up: timestamps unreliable
                if n == 0 { Thread.sleep(forTimeInterval: 0.0007) }
                wallNext = CACurrentMediaTime()
            } else {
                st.audioPaced = false
                if now >= wallNext {
                    runFrame(core, &st, &scratch, pushAudio: false, wall: wallNext)
                    wallNext += core.frameSeconds
                    if wallNext < now - 0.1 { wallNext = now }
                } else {
                    Thread.sleep(forTimeInterval: min(wallNext - now, 0.002))
                }
            }
            publishStatus(ctx, &st, force: false)
        }
        ctx.active = nil
        st.cores.values.forEach { $0.close() }
        finished.signal()
    }

    private func runFrame(_ core: any MachineCore, _ st: inout RunState, _ scratch: inout [Float], pushAudio: Bool, wall: Double) {
        core.runFrame()
        // Smoothed presentation timestamp: audio time is exact, wall time is jittery;
        // a slow PLL on (wall - audioTime) gives evenly spaced frame stamps.
        let audioTime = Double(st.audioSamples) / Double(sampleRate)
        var ts = wall
        if pushAudio {
            let measured = wall - audioTime
            if let o = st.offset { st.offset = o + 0.03 * (measured - o) } else { st.offset = measured }
            ts = st.offset! + audioTime
        }
        core.publish(to: mailbox, timestamp: ts)

        let n = scratch.withUnsafeMutableBufferPointer { core.readAudio(into: $0) }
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

    private func handle(_ c: EmuCommand, _ ctx: CoreContext, _ st: inout RunState) {
        switch c {
        case .setPaused(let p): st.paused = p; ring.setCountingUnderruns(!p && !st.turbo)
        case .setTurbo(let t): st.turbo = t; ring.setCountingUnderruns(!t && !st.paused)
        case .activate(let kind):
            if let core = st.cores[kind], core !== ctx.active {
                ctx.active = core
                ctx.discontinuity(core)
            }
        case .installSpectrum(let rom):
            if st.cores[.spectrum] == nil, let core = SpectrumCore(rom: rom, sampleRate: sampleRate) {
                st.cores[.spectrum] = core
                if ctx.active == nil { ctx.active = core }
            }
        default:
            if let kind = c.target {
                if let core = st.cores[kind] { core.handle(c, ctx) } else { c.fail("That machine is not available.") }
            } else {
                ctx.active?.handle(c, ctx)
            }
        }
        if ctx.clockReset { ctx.clockReset = false; st.offset = nil }
        publishStatus(ctx, &st, force: true)
    }

    private func publishStatus(_ ctx: CoreContext, _ st: inout RunState, force: Bool) {
        let now = CACurrentMediaTime()
        if !force && now - st.lastStatus < 0.1 { return }
        st.lastStatus = now
        for core in st.cores.values { core.tick(now: now) }
        var s = EmuStatus()
        s.fps = st.fps; s.paused = st.paused; s.turbo = st.turbo; s.audioPaced = st.audioPaced
        for core in st.cores.values where core !== ctx.active { core.fillUnsavedStatus(&s) }
        if let core = ctx.active {
            s.machine = core.kind
            core.fillStatus(&s, force: force)
        }
        s.audioLevel = ring.level
        s.underruns = ring.underrunCount
        statusLock.withLock { statusValue = s }
    }
}
