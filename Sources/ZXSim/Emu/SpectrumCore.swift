import Foundation
import QuartzCore
import ZXMachine

/// The 48K Spectrum as a `MachineCore`: the only code on the emulation side that calls zx_*.
/// Created, used and closed on the emulation thread only.
final class SpectrumCore: MachineCore {
    let kind = MachineKind.spectrum
    let frameSeconds = Double(ZX_TSTATES_PER_FRAME) / Double(ZX_CPU_CLOCK)   // 1/50.08 s

    private let m: OpaquePointer
    private var tapeGen = 0
    private var tapeBlocks: [String] = []
    private var lastTape: OpaquePointer?

    init?(rom: Data, sampleRate: Int) {
        let created: OpaquePointer? = rom.withUnsafeBytes { raw in
            zx_machine_create(raw.bindMemory(to: UInt8.self).baseAddress)
        }
        guard let created else { logErr("zx_machine_create failed"); return nil }
        m = created
        zx_machine_set_audio_rate(m, Int32(sampleRate))
    }

    func close() { zx_machine_free(m) }

    func runFrame() { zx_machine_run_frame(m) }

    func publish(to mailbox: FrameMailbox, timestamp: Double) {
        if let fb = zx_machine_framebuffer(m) { mailbox.publish(fb, timestamp: timestamp) }
    }

    func readAudio(into buf: UnsafeMutableBufferPointer<Float>) -> Int {
        Int(zx_machine_audio_read(m, buf.baseAddress, buf.count))
    }

    private static func cstr(_ a: [CChar]) -> String {
        String(decoding: a.prefix { $0 != 0 }.map { UInt8(bitPattern: $0) }, as: UTF8.self)
    }

    func handle(_ c: EmuCommand, _ ctx: CoreContext) {
        switch c {
        case .reset: zx_machine_reset(m)
        case .key(let r, let b, let p): zx_machine_key(m, Int32(r), Int32(b), p ? 1 : 0)
        case .releaseAllKeys: zx_machine_release_all_keys(m)
        case .kempston(let s): zx_machine_kempston(m, s)
        case .loadFile(let data, let name, let done):
            var err = [CChar](repeating: 0, count: 256)
            let ok = data.withUnsafeBytes { raw -> Int32 in
                zx_machine_load_file(m, raw.bindMemory(to: UInt8.self).baseAddress, data.count, name, &err, err.count)
            }
            tapeGen += 1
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
        case .ejectTape: zx_machine_eject_tape(m); tapeGen += 1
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
                tapeGen += 1
                ctx.discontinuity(self)       // drop queued audio, show the frame even while paused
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
            tapeGen += 1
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
            tapeGen += 1
            done(ok != 0 ? nil : (Self.cstr(err).isEmpty ? "Could not insert \(name)" : Self.cstr(err)))
        case .setPaused, .setTurbo, .activate, .installSpectrum: break      // handled by the Emulator
        case .nesLoad, .nesPads, .nesSetRegion, .nesPower, .nesSaveState, .nesLoadState, .nesFetchBattery,
             .nesFlushBattery: break      // the NES's
        }
    }

    func fillStatus(_ s: inout EmuStatus, force: Bool) {
        s.frames = zx_machine_frame_count(m)
        if let t = zx_machine_tape(m) {
            s.tapePresent = true
            s.tapePlaying = zx_tape_is_playing(t) != 0
            s.tapeAtEnd = zx_tape_at_end(t) != 0
            s.tapeBlock = Int(zx_tape_current_block(t))
            s.tapeBlockCount = Int(zx_tape_block_count(t))
            if lastTape != t || tapeBlocks.count != s.tapeBlockCount || force {
                if lastTape != t || tapeBlocks.count != s.tapeBlockCount { tapeGen += 1 }
                lastTape = t
                tapeBlocks = (0..<s.tapeBlockCount).map { i in
                    zx_tape_block_desc(t, Int32(i)).map { String(cString: $0) } ?? "Block \(i)"
                }
            }
        } else {
            lastTape = nil
            if !tapeBlocks.isEmpty { tapeBlocks = []; tapeGen += 1 }
        }
        s.tapeGeneration = tapeGen
        s.tapeBlocks = tapeBlocks
        if let b = zx_machine_beta(m) {
            s.betaAvailable = true
            for d in 0..<4 { s.hasDisk[d] = zx_beta_has_disk(b, Int32(d)) != 0 }
            var drv: Int32 = 0
            if zx_beta_activity(b, &drv) != 0 { s.diskActivity = Int(drv) }
        }
        s.recording = Int(zx_machine_tape_recording(m))
        fillUnsavedStatus(&s)
    }

    /// Unsaved disks and recordings: reported even while another machine is active.
    func fillUnsavedStatus(_ s: inout EmuStatus) {
        if let b = zx_machine_beta(m) {
            for d in 0..<4 { s.dirty[d] = zx_beta_is_dirty(b, Int32(d)) != 0 }
        }
        s.recordedBlocks = Int(zx_machine_recorded_block_count(m))
        s.recordedUnsaved = Int(zx_machine_recorded_unsaved(m))
    }
}
