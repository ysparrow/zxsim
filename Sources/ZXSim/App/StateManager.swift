import AppKit
import UniformTypeIdentifiers

/// Save states in the app: quick save/load, Save State As, .z80 export, the States browser,
/// auto-save on quit. All machine access goes through the emulation thread's command queue.
@MainActor
final class StateManager {
    private unowned let model: AppModel
    let store = StateStore.standard
    /// Name of the program that was opened last (file name without extensions), the slot name for quick saves.
    private(set) var program: String?
    let window = StatesWindow()
    private let toast = Toast()

    init(model: AppModel) {
        self.model = model
        window.provider = { [store] in store.entries() }
        window.onLoad = { [weak self] e in self?.load(url: e.url) }
        window.onDelete = { [weak self] e in self?.trash(e) }
    }

    // MARK: program name

    /// "Exolon.tap.zip" → "Exolon".
    nonisolated static func programName(fromFile name: String) -> String {
        var s = name as NSString
        while true {
            let ext = s.pathExtension.lowercased()
            guard !ext.isEmpty, AppModel.fileExtensions.contains(ext) else { break }
            s = s.deletingPathExtension as NSString
        }
        return s as String
    }

    func programOpened(file name: String) {
        let n = Self.programName(fromFile: name)
        program = n.isEmpty ? nil : n
    }

    private var title: String { program ?? "Spectrum" }

    /// The slot name of a machine's running program: for the NES the cartridge's name.
    private func program(for machine: MachineKind) -> String? {
        guard machine == .nes else { return program }
        let n = model.emulator.status().nes
        return n.hasCartridge ? n.gameName : nil
    }

    // MARK: commands (File menu)

    /// Cheap (file names only): used to enable the Load State item.
    var hasQuickState: Bool { store.hasQuickState(model.machine) }

    /// Nothing to save on a NES without a cartridge.
    var canSave: Bool { model.machine == .spectrum || program(for: .nes) != nil }

    func quickSave() {
        guard canSave else { return }
        let m = model.machine
        save(to: store.quickURL(program: program(for: m), machine: m), machine: m, message: "State saved")
    }

    func quickLoad() {
        let m = model.machine
        guard let e = store.quickLoadTarget(program: program(for: m), machine: m) else {
            toast.show("No quick save yet (⌘S)", in: model.gameView)
            return
        }
        load(url: e.url, message: "State loaded")
    }

    func saveAs() {
        guard canSave else { return }
        let m = model.machine
        let p = NSSavePanel()
        p.message = m == .nes ? "Save the complete state of the NES" : "Save the complete machine state: memory, CPU, tape position and disks"
        p.nameFieldStringValue = store.suggestedName(program: program(for: m), machine: m)
        p.allowedContentTypes = [UTType(filenameExtension: StateCodec.fileExtension(for: m))].compactMap { $0 }
        p.allowsOtherFileTypes = true
        if (try? store.ensureDirectory()) != nil { p.directoryURL = store.directory }
        guard p.runModal() == .OK, let url = p.url else { return }
        save(to: url, machine: m, message: "State saved")
    }

    func exportZ80() {
        let p = NSSavePanel()
        p.message = "Export a standard .z80 snapshot for other emulators (the tape position and disks are not included)"
        p.nameFieldStringValue = StateStore.sanitize(program ?? "Spectrum") + ".z80"
        p.allowedContentTypes = [UTType(filenameExtension: "z80")].compactMap { $0 }
        p.allowsOtherFileTypes = true
        guard p.runModal() == .OK, let url = p.url else { return }
        model.emulator.send(.exportZ80 { [weak self] data in
            Task { @MainActor in
                guard let self else { return }
                guard let data else { self.model.alert("Could not export the snapshot", "The machine produced no data."); return }
                do { try data.write(to: url); self.toast.show("Snapshot exported", in: self.model.gameView) }
                catch { self.model.alert("Could not export the snapshot", error.localizedDescription) }
            }
        })
    }

    func showStates() { window.show() }

    // MARK: save / load

    private func save(to url: URL, machine: MachineKind, message: String) {
        let store = store
        let done: @Sendable (Data?) -> Void = { [weak self] data in
            Task { @MainActor in
                guard let self else { return }
                guard let data else {
                    self.model.alert("Could not save the state", machine == .nes ? "The NES core could not produce a saved state." : "The machine produced no data.")
                    return
                }
                do {
                    try store.write(data, to: url)
                    self.toast.show(message, in: self.model.gameView)
                    if self.window.isVisible { self.window.reload() }
                } catch { self.model.alert("Could not save the state", error.localizedDescription) }
            }
        }
        if machine == .nes {
            model.emulator.send(.nesSaveState(title: program(for: .nes) ?? "NES", completion: done))
        } else {
            model.emulator.send(.saveState(title: title, completion: done))
        }
    }

    /// Loads a saved state of either machine (menu, browser, Open…, drag and drop, Finder).
    func load(url: URL, message: String = "State loaded") {
        if StateCodec.machine(ofFile: url) == .nes { loadNES(url: url, message: message); return }
        guard let data = try? Data(contentsOf: url) else { model.alert("Could not read file", url.path); return }
        let summary = StateCodec.summary(of: data)
        let name = url.lastPathComponent
        guard model.ensureSpectrum() else { return }
        model.emulator.send(.loadState(data) { [weak self] error, warning in
            Task { @MainActor in
                guard let self else { return }
                if let error { self.model.alert("Could not load \(name)", error); return }
                self.model.switchMachine(.spectrum)
                if let s = summary, !s.title.isEmpty { self.program = s.title }
                self.loaded(url: url, message: message)
                if let warning { self.model.alert("State loaded with a warning", warning) }
            }
        })
    }

    private func loaded(url: URL, message: String) {
        if url.deletingLastPathComponent().standardizedFileURL != store.directory.standardizedFileURL { model.noteRecent(url) }
        toast.show(message, in: model.gameView)
    }

    private func loadNES(url: URL, message: String) {
        guard let data = try? Data(contentsOf: url) else { model.alert("Could not read file", url.path); return }
        let name = url.lastPathComponent
        let (summary, problem) = StateCodec.nesSummary(of: data)
        guard let summary else { model.alert("Could not load \(name)", problem ?? ""); return }
        // A state only names its game: use the running one, the indexed file, or ask.
        var rom: (cartridge: NESCartridge, url: URL)?
        let running = model.emulator.status().nes
        if !running.hasCartridge || running.crc32 != summary.romCRC {
            guard let found = model.nesLibrary.cartridge(for: summary.romCRC) ?? locate(summary) else { return }
            rom = found
        }
        let romURL = rom?.url, crc = summary.romCRC
        model.emulator.send(.nesLoadState(data, rom: rom?.cartridge) { [weak self] result in
            Task { @MainActor in
                guard let self else { return }
                if let error = result.error { self.model.alert("Could not load \(name)", error); return }
                if let romURL { self.model.nesLibrary.record(url: romURL, crc: crc) }
                self.model.switchMachine(.nes)
                self.loaded(url: url, message: message)
                if let w = result.warning { self.model.alert("State loaded with a warning", w) }
            }
        })
    }

    /// Asks the user for the ROM of a state until one with the right contents is chosen.
    private func locate(_ summary: StateSummary) -> (cartridge: NESCartridge, url: URL)? {
        while true {
            let p = NSOpenPanel()
            p.message = "Locate the ROM of this saved state: \(summary.romName)"
            p.allowedContentTypes = ["nes", "zip"].compactMap { UTType(filenameExtension: $0) }
            p.allowsOtherFileTypes = true
            guard p.runModal() == .OK, let url = p.url else { return nil }
            if case .nesROM(var cart) = FileRouter.route(url),
               NESCartridge.info(data: cart.data, name: cart.name).info?.crc32 == summary.romCRC {
                cart.region = model.nesLibrary.region(summary.romCRC)
                return (cart, url)
            }
            model.alertNow("Not the game of this state",
                           "\(url.lastPathComponent) is not the ROM the state was saved with (\(summary.romName), CRC \(String(format: "%08x", summary.romCRC))).")
        }
    }

    private func trash(_ e: StateEntry) {
        do { try FileManager.default.trashItem(at: e.url, resultingItemURL: nil) }
        catch { model.alert("Could not move the state to the Trash", error.localizedDescription) }
        window.reload()
    }

    // MARK: auto-save on quit / resume

    /// Saves the running program for the next launch (called while quitting). Waits for the emulation thread.
    /// The preference, or the ZXSIM_AUTOSAVE test hook (which does not touch the saved preferences).
    private var autoSaveEnabled: Bool { model.prefs.autoSaveOnQuit || ProcessInfo.processInfo.environment["ZXSIM_AUTOSAVE"] != nil }

    func autoSaveOnQuit() {
        guard autoSaveEnabled else { return }
        let active = model.machine
        // The other machine first: the file written last is the one offered at the next launch.
        for machine in MachineKind.allCases.filter({ $0 != active }) + [active] {
            guard let program = program(for: machine) else { continue }
            let box = Box<Data?>()
            let sem = DispatchSemaphore(value: 0)
            let done: @Sendable (Data?) -> Void = { data in box.set(data); sem.signal() }
            model.emulator.send(machine == .nes ? .nesSaveState(title: program, completion: done)
                                                : .saveState(title: program, completion: done))
            guard sem.wait(timeout: .now() + 2) == .success, let data = box.get() ?? nil else { continue }
            do { try store.write(data, to: store.autosaveURL(machine)) } catch { logErr("auto-save failed: \(error)") }
        }
    }

    /// At launch: asks whether to resume the state auto-saved on the last quit.
    func offerResume() {
        guard autoSaveEnabled, let e = store.newestAutosave() else { return }
        if ProcessInfo.processInfo.environment["ZXSIM_AUTORESUME"] != nil { load(url: e.url, message: "Resumed"); return }
        let f = DateFormatter(); f.dateStyle = .medium; f.timeStyle = .short
        let a = NSAlert()
        a.messageText = "Resume \(e.summary.title.isEmpty ? "your last session" : e.summary.title)?"
        a.informativeText = "ZXSim saved your game when you quit on \(f.string(from: e.date))."
        a.addButton(withTitle: "Resume")
        a.addButton(withTitle: "Start Fresh")
        if a.runModal() == .alertFirstButtonReturn { load(url: e.url, message: "Resumed") }
    }

    // MARK: test hooks (environment variables, see docs/TESTING.md)

    func installTestHooks() {
        let env = ProcessInfo.processInfo.environment
        if let s = env["ZXSIM_QUICKSAVE_AFTER"], let t = Double(s) {
            DispatchQueue.main.asyncAfter(deadline: .now() + t) { [weak self] in self?.quickSave() }
        }
        if let s = env["ZXSIM_QUICKLOAD_AFTER"], let t = Double(s) {
            DispatchQueue.main.asyncAfter(deadline: .now() + t) { [weak self] in self?.quickLoad() }
        }
        if let path = env["ZXSIM_STATES_SNAPSHOT"] {
            let delay = Double(env["ZXSIM_STATES_SNAPSHOT_AFTER"] ?? "") ?? 3
            DispatchQueue.main.asyncAfter(deadline: .now() + delay) { [weak self] in
                guard let self else { return }
                self.window.show()
                DispatchQueue.main.asyncAfter(deadline: .now() + 0.7) {
                    MainActor.assumeIsolated {
                        guard let v = self.window.window.contentView, let rep = v.bitmapImageRepForCachingDisplay(in: v.bounds) else { return }
                        v.cacheDisplay(in: v.bounds, to: rep)
                        try? rep.representation(using: .png, properties: [:])?.write(to: URL(fileURLWithPath: path))
                    }
                }
            }
        }
    }
}
