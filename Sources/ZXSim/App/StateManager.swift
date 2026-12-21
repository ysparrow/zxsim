import AppKit
import UniformTypeIdentifiers

/// Result handed from the emulation thread back to a blocked caller (quit-time auto-save).
private final class Box<T: Sendable>: @unchecked Sendable {
    private let lock = UnfairLock()
    private var value: T?
    func set(_ v: T) { lock.withLock { value = v } }
    func get() -> T? { lock.withLock { value } }
}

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

    // MARK: commands (File menu)

    /// Cheap (file names only): used to enable the Load State item.
    var hasQuickState: Bool { store.hasQuickState }

    func quickSave() {
        save(to: store.quickURL(program: program), message: "State saved")
    }

    func quickLoad() {
        guard let e = store.quickLoadTarget(program: program) else {
            toast.show("No quick save yet (⌘S)", in: model.gameView)
            return
        }
        load(url: e.url, message: "State loaded")
    }

    func saveAs() {
        let p = NSSavePanel()
        p.message = "Save the complete machine state: memory, CPU, tape position and disks"
        p.nameFieldStringValue = store.suggestedName(program: program)
        p.allowedContentTypes = [UTType(filenameExtension: StateCodec.fileExtension)].compactMap { $0 }
        p.allowsOtherFileTypes = true
        if (try? store.ensureDirectory()) != nil { p.directoryURL = store.directory }
        guard p.runModal() == .OK, let url = p.url else { return }
        save(to: url, message: "State saved")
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

    private func save(to url: URL, message: String) {
        let store = store
        model.emulator.send(.saveState(title: title) { [weak self] data in
            Task { @MainActor in
                guard let self else { return }
                guard let data else { self.model.alert("Could not save the state", "The machine produced no data."); return }
                do {
                    try store.write(data, to: url)
                    self.toast.show(message, in: self.model.gameView)
                    if self.window.isVisible { self.window.reload() }
                } catch { self.model.alert("Could not save the state", error.localizedDescription) }
            }
        })
    }

    /// Loads a .zxstate file (menu, browser, Open…, drag and drop, Finder).
    func load(url: URL, message: String = "State loaded") {
        guard let data = try? Data(contentsOf: url) else { model.alert("Could not read file", url.path); return }
        let summary = StateCodec.summary(of: data)
        let name = url.lastPathComponent
        model.emulator.send(.loadState(data) { [weak self] error, warning in
            Task { @MainActor in
                guard let self else { return }
                if let error { self.model.alert("Could not load \(name)", error); return }
                if let s = summary, !s.title.isEmpty { self.program = s.title }
                if url.deletingLastPathComponent().standardizedFileURL != self.store.directory.standardizedFileURL {
                    NSDocumentController.shared.noteNewRecentDocumentURL(url)
                }
                self.toast.show(message, in: self.model.gameView)
                if let warning { self.model.alert("State loaded with a warning", warning) }
            }
        })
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
        guard autoSaveEnabled, program != nil else { return }
        let box = Box<Data?>()
        let sem = DispatchSemaphore(value: 0)
        model.emulator.send(.saveState(title: title) { data in box.set(data); sem.signal() })
        guard sem.wait(timeout: .now() + 2) == .success, let data = box.get() ?? nil else { return }
        do { try store.write(data, to: store.autosaveURL) } catch { logErr("auto-save failed: \(error)") }
    }

    /// At launch: asks whether to resume the state auto-saved on the last quit.
    func offerResume() {
        guard autoSaveEnabled, let e = store.entry(at: store.autosaveURL) else { return }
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
