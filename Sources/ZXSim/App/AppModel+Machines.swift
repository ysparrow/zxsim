import AppKit
import UniformTypeIdentifiers

/// The two machines: switching, opening NES files, the NES's settings and battery saves.
extension AppModel {
    /// Makes a machine the active one; the other stays paused in memory.
    func switchMachine(_ kind: MachineKind) {
        if kind == .spectrum && !ensureSpectrum() { return }
        guard kind != machine else { return }
        input.machine = kind                 // releases everything held on the machine being left
        machine = kind
        swapLook(to: kind)
        if kind == .nes { keyboardOverlay.window.orderOut(nil) }
        emulator.send(.activate(kind))
        status = emulator.status()
        updateGeometry()
    }

    /// The Spectrum needs its ROM; when the app started without one it is asked for now.
    func ensureSpectrum() -> Bool {
        if spectrumAvailable { return true }
        guard let rom = RomManager.find("48.rom") ?? RomManager.prompt(
            name: "48.rom", title: "48K ROM not found",
            message: "The ZX Spectrum needs the 16 KB 48K ROM image (48.rom). Choose the file; it will be copied to ~/Library/Application Support/ZXSim/.")
        else { return false }
        emulator.send(.installSpectrum(rom: rom))
        spectrumAvailable = true
        sendSpectrumPrefs()
        if let d = RomManager.find("trdos.rom") { loadTRDOS(d) }
        return true
    }

    func noteRecent(_ url: URL) {
        if !Persist.disabled { NSDocumentController.shared.noteNewRecentDocumentURL(url) }
    }

    /// Loads a cartridge; the running machine only changes when that succeeds.
    func openNES(_ cartridge: NESCartridge, url: URL) {
        var rom = cartridge
        let crc = NESCartridge.info(data: rom.data, name: rom.name).info?.crc32
        if let crc { rom.region = nesLibrary.region(crc) }
        let name = url.lastPathComponent
        emulator.send(.nesLoad(rom) { [weak self] result in
            Task { @MainActor in
                guard let self else { return }
                if let error = result.error { self.alert("Could not open \(name)", error); return }
                if let crc { self.nesLibrary.record(url: url, crc: crc) }
                self.switchMachine(.nes)
                self.noteRecent(url)
                if let w = result.warning { self.alert("Saved game not loaded", w) }
            }
        })
    }

    func setNESRegion(_ r: NESRegionChoice) {
        let s = emulator.status().nes
        if s.hasCartridge { nesLibrary.setRegion(r, crc: s.crc32) }
        emulator.send(.nesSetRegion(r))
    }

    func powerCycle() { emulator.send(.nesPower) }

    /// Writes unsaved battery RAM and waits for the emulation thread (quitting).
    /// Returns an error message if the save could not be written.
    func flushNESBattery() -> String? {
        guard emulator != nil else { return nil }
        let box = Box<String?>()
        let sem = DispatchSemaphore(value: 0)
        emulator.send(.nesFlushBattery { e in box.set(e); sem.signal() })
        guard sem.wait(timeout: .now() + 3) == .success else { return "The emulation thread did not answer." }
        return box.get() ?? nil
    }

    /// "NES: Game  NTSC" for the title and the status line.
    func nesStatusParts() -> [String] {
        let n = status.nes
        guard n.hasCartridge else { return ["NES (no cartridge)"] }
        return [n.gameName, "NES " + n.region.title]
    }
}
