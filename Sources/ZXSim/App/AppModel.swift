import AppKit
import UniformTypeIdentifiers
import ZXMachine

/// Central coordinator: owns the emulator, audio, renderer, input and windows.
@MainActor
final class AppModel: NSObject, NSWindowDelegate {
    nonisolated static let fileExtensions: Set<String> = ["tap", "tzx", "wav", "trd", "scl", "sna", "z80", "zxstate", "zip"]
    static let tapeExtensions: Set<String> = ["tap", "tzx", "wav"]

    var settings: CRTSettings {
        didSet {
            if !suppressPersist { Persist.save(settings, key: "crt.settings.v1") }
            renderer?.settings = settings
            if settingsPanel.settings != settings { settingsPanel.set(settings) }
            profilesChanged(persist: false)
        }
    }
    /// User-defined display profiles and the active one (see AppModel+Profiles.swift).
    var profileLibrary: DisplayProfileLibrary {
        didSet { profilesChanged(persist: true) }
    }
    /// Called whenever profiles, the active profile or the current look change (rebuilds the Display menu).
    var onProfilesChanged: (() -> Void)?
    var prefs: AppPrefs {
        didSet {
            Persist.save(prefs, key: "app.prefs.v1")
            applyPrefs(old: oldValue)
            profilesChanged(persist: false)
        }
    }

    let audio = AudioOutput()
    let mailbox = FrameMailbox()
    var emulator: Emulator!
    var renderer: Renderer!
    let input = InputManager()
    let gamepad = GamepadManager()
    var window: NSWindow!
    var gameView: GameView!
    var settingsPanel: SettingsPanel!
    let tapeWindow = TapeBlockWindow()
    let keyboardOverlay = KeyboardOverlay()
    lazy var states = StateManager(model: self)
    var status = EmuStatus()
    private(set) var paused = false
    private(set) var turboToggled = false
    private var turboHeld = false
    private var timer: Timer?
    private var diskURLs: [URL?] = [nil, nil, nil, nil]
    var trdosLoaded = false
    var suppressPersist = false

    override init() {
        settings = Persist.load(CRTSettings.self, key: "crt.settings.v1") ?? CRTSettings()
        prefs = Persist.load(AppPrefs.self, key: "app.prefs.v1") ?? AppPrefs()
        profileLibrary = DisplayProfileStore.load()
        super.init()
    }

    // MARK: Launch

    func launch(rom: Data) {
        if ProcessInfo.processInfo.environment["ZXSIM_NO_AUDIO"] == nil { audio.start() }
        let rate = Int(audio.sampleRate)
        emulator = Emulator(rom: rom, ring: audio.ring, mailbox: mailbox, sampleRate: rate, audioAvailable: audio.started)

        let scale = CGFloat(prefs.windowScale)
        let size = contentSize(scale: scale)
        window = NSWindow(contentRect: NSRect(origin: .zero, size: size),
                          styleMask: [.titled, .closable, .miniaturizable, .resizable], backing: .buffered, defer: false)
        window.title = "ZXSim"
        window.collectionBehavior = [.fullScreenPrimary]
        window.contentMinSize = NSSize(width: 352, height: 296)
        window.delegate = self
        window.isReleasedWhenClosed = false

        gameView = GameView(frame: NSRect(origin: .zero, size: size), device: MTLCreateSystemDefaultDevice())
        gameView.input = input
        gameView.onOpenURLs = { [weak self] urls in self?.open(urls: urls) }
        window.contentView = gameView
        if let r = Renderer(view: gameView, mailbox: mailbox) {
            renderer = r
            r.settings = settings
            r.frameBlending = prefs.frameBlending
            r.glare = prefs.glare
            r.aspectCorrection = prefs.aspectCorrection
            logErr("renderer: \(r.shaderStatus), device \(r.device.name)")
        } else {
            logErr("Metal is not available")
        }

        settingsPanel = SettingsPanel(settings: settings, model: self)
        settingsPanel.onChange = { [weak self] s in self?.settings = s }
        tapeWindow.onSeek = { [weak self] i in self?.emulator.send(.tapeSeek(i)) }
        keyboardOverlay.onKeys = { [weak self] k in self?.input.setVirtualKeys(k) }

        input.send = { [weak self] c in self?.emulator.send(c) }
        input.onTurbo = { [weak self] on in self?.turboHeld = on; self?.updateTurbo() }
        input.onMatrixChange = { [weak self] k in self?.keyboardOverlay.highlight(k) }
        input.joystick = prefs.joystick
        gamepad.onState = { [weak self] s in self?.input.setGamepad(s) }
        gamepad.start()

        emulator.start()
        applyPrefs(old: nil)
        if let d = RomManager.find("trdos.rom") { loadTRDOS(d) }

        window.center()
        window.makeKeyAndOrderFront(nil)
        window.makeFirstResponder(gameView)
        timer = Timer.scheduledTimer(withTimeInterval: 0.1, repeats: true) { [weak self] _ in
            MainActor.assumeIsolated { self?.tick() }
        }
        renderer?.onSnapshotSaved = { NSApp.terminate(nil) }

        // Test hooks (used for headless verification).
        let env = ProcessInfo.processInfo.environment
        if let p = env["ZXSIM_PRESET"], let preset = Preset(rawValue: p) { suppressPersist = true; profileLibrary.activeID = nil; settings = CRTSettings.make(preset) }
        if let g = env["ZXSIM_GLARE"] { renderer?.glare = g != "0" }   // not persisted
        if env["ZXSIM_PRESS_KEY"] != nil {
            DispatchQueue.main.asyncAfter(deadline: .now() + 0.5) { [weak self] in self?.emulator.send(.key(row: 0, bit: 1, pressed: true)) }
        }
    }

    func shutdown() {
        timer?.invalidate()
        emulator?.stop()
        audio.stop()
    }

    // MARK: Prefs

    func contentSize(scale: CGFloat) -> NSSize {
        let par: CGFloat = prefs.aspectCorrection ? 1.0546 : 1.0
        return NSSize(width: (CGFloat(ZX_SCREEN_W) * scale * par).rounded(), height: CGFloat(ZX_SCREEN_H) * scale)
    }

    func applyWindowScale() {
        guard let window, !window.styleMask.contains(.fullScreen) else { return }
        var size = contentSize(scale: CGFloat(prefs.windowScale))
        // Large scales (5x, 6x) may not fit: shrink to the screen, keeping the aspect.
        if let vf = (window.screen ?? NSScreen.main)?.visibleFrame {
            let chrome = window.frameRect(forContentRect: .zero).size
            let k = min(1, (vf.width - chrome.width) / size.width, (vf.height - chrome.height) / size.height)
            if k < 1 { size = NSSize(width: (size.width * k).rounded(), height: (size.height * k).rounded()) }
        }
        window.setContentSize(size)
    }

    private func applyPrefs(old: AppPrefs?) {
        renderer?.frameBlending = prefs.frameBlending
        renderer?.glare = prefs.glare
        renderer?.aspectCorrection = prefs.aspectCorrection
        guard emulator != nil else { return }
        if old?.fastLoad != prefs.fastLoad { emulator.send(.setFastLoad(prefs.fastLoad)) }
        if old?.autoTape != prefs.autoTape { emulator.send(.setAutoTape(prefs.autoTape)) }
        if old?.autoLoadTape != prefs.autoLoadTape { emulator.send(.setAutoLoad(prefs.autoLoadTape)) }
        if old?.tapeSound != prefs.tapeSound { emulator.send(.setTapeSound(prefs.tapeSound)) }
        if old?.muted != prefs.muted { audio.setMuted(prefs.muted) }
        if old?.joystick != prefs.joystick { input.joystick = prefs.joystick }
        if old == nil || old?.windowScale != prefs.windowScale || old?.aspectCorrection != prefs.aspectCorrection { applyWindowScale() }
    }

    // MARK: Machine control

    func reset() { emulator.send(.reset) }
    func setPaused(_ p: Bool) { paused = p; emulator.send(.setPaused(p)) }
    func toggleTurbo() { turboToggled.toggle(); updateTurbo() }
    private func updateTurbo() { emulator.send(.setTurbo(turboHeld || turboToggled)) }

    func tapePlayStop() { emulator.send(status.tapePlaying ? .tapeStop : .tapePlay) }
    func tapeRewind() { emulator.send(.tapeRewind) }
    func ejectTape() { emulator.send(.ejectTape) }

    // MARK: Files

    func open(urls: [URL]) { for u in urls { open(url: u) } }

    func open(url: URL) {
        let ext = url.pathExtension.lowercased()
        guard Self.fileExtensions.contains(ext) else { alert("Unsupported file type", "ZXSim opens .tap .tzx .wav .trd .scl .sna .z80 .zxstate and .zip files."); return }
        if ext == "zxstate" { states.load(url: url); return }
        guard let data = try? Data(contentsOf: url) else { alert("Could not read file", url.path); return }
        let name = url.lastPathComponent
        emulator.send(.loadFile(data, name: name) { [weak self] err in
            Task { @MainActor in
                guard let self else { return }
                if let err { self.alert("Could not open \(name)", err) } else {
                    NSDocumentController.shared.noteNewRecentDocumentURL(url)
                    self.states.programOpened(file: name)
                    if ext == "trd" || ext == "scl" { self.diskURLs[0] = url }
                }
            }
        })
    }

    func insertDisk(drive: Int, url: URL) {
        guard let data = try? Data(contentsOf: url) else { alert("Could not read file", url.path); return }
        let name = url.lastPathComponent
        emulator.send(.insertDisk(drive: drive, data, name: name) { [weak self] err in
            Task { @MainActor in
                guard let self else { return }
                if let err { self.alert("Could not insert \(name)", err) } else {
                    self.diskURLs[drive] = url
                    NSDocumentController.shared.noteNewRecentDocumentURL(url)
                }
            }
        })
    }

    func chooseDisk(drive: Int) {
        let p = NSOpenPanel()
        p.message = "Choose a TR-DOS disk image for drive \(Character(UnicodeScalar(65 + drive)!))"
        p.allowedContentTypes = ["trd", "scl"].compactMap { UTType(filenameExtension: $0) }
        p.allowsOtherFileTypes = true
        if p.runModal() == .OK, let u = p.url { insertDisk(drive: drive, url: u) }
    }

    func saveDisk(drive: Int) {
        let letter = Character(UnicodeScalar(65 + drive)!)
        emulator.send(.exportDisk(drive: drive) { [weak self] data in
            Task { @MainActor in
                guard let self else { return }
                guard let data else { self.alert("Nothing to save", "Drive \(letter) is empty."); return }
                let p = NSSavePanel()
                p.nameFieldStringValue = (self.diskURLs[drive]?.deletingPathExtension().lastPathComponent ?? "disk") + ".trd"
                p.allowedContentTypes = [UTType(filenameExtension: "trd")].compactMap { $0 }
                p.allowsOtherFileTypes = true
                if p.runModal() == .OK, let u = p.url {
                    do { try data.write(to: u); self.diskURLs[drive] = u } catch { self.alert("Could not save", error.localizedDescription) }
                }
            }
        })
    }

    func loadTRDOS(_ data: Data) {
        emulator.send(.loadTRDOSROM(data) { [weak self] ok in
            Task { @MainActor in
                self?.trdosLoaded = ok
                if !ok { logErr("TR-DOS ROM rejected by machine") }
            }
        })
    }

    func chooseTRDOSROM() {
        if let d = RomManager.choose(name: "trdos.rom") { loadTRDOS(d) }
    }

    func alert(_ title: String, _ text: String) {
        let a = NSAlert()
        a.messageText = title; a.informativeText = text; a.alertStyle = .warning
        if let w = window, w.isVisible { a.beginSheetModal(for: w) } else { a.runModal() }
    }

    // MARK: Status

    private func tick() {
        status = emulator.status()
        var parts = [String(format: "%.1f fps", status.fps)]
        if status.turbo { parts.append("TURBO") }
        if status.paused { parts.append("PAUSED") }
        if status.tapePresent {
            parts.append("TAPE \(status.tapePlaying ? "▶" : "■") \(min(status.tapeBlock + 1, max(status.tapeBlockCount, 1)))/\(status.tapeBlockCount)")
        }
        var disks = ""
        for d in 0..<4 where status.hasDisk[d] {
            let letter = String(UnicodeScalar(UInt8(65 + d)))
            disks += (status.diskActivity == d ? "[\(letter)●]" : "[\(letter)]")
        }
        if !disks.isEmpty { parts.append("DISK " + disks) }
        let title = "ZXSim — " + parts.joined(separator: "  ")
        if window.title != title { window.title = title }
        var ov = parts
        let ms = Int(Double(status.audioLevel) / audio.sampleRate * 1000)
        ov.append(audio.started ? "audio \(ms)ms\(status.underruns > 0 ? " u\(status.underruns)" : "")" : "no audio")
        if let r = renderer { ov.append(String(format: "disp %.0fHz", r.displayFPS)) }
        gameView.setOverlay(ov.joined(separator: " | "), visible: prefs.showStatus)
        tapeWindow.update(status)
        if debugStatus {
            debugTick += 1
            if debugTick % 10 == 0, let r = renderer {
                logErr(String(format: "emu %.2f fps  disp %.1f Hz  audioPaced=%d level=%dms underruns=%d  frameDt min/max %.1f/%.1f ms  blendAlpha[min..max] %.2f..%.2f",
                              status.fps, r.displayFPS, status.audioPaced ? 1 : 0,
                              Int(Double(status.audioLevel) / audio.sampleRate * 1000), status.underruns,
                              r.dtMin * 1000, r.dtMax * 1000, r.alphaMin, r.alphaMax))
                r.resetDebug()
            }
        }
    }
    private var debugTick = 0
    private let debugStatus = ProcessInfo.processInfo.environment["ZXSIM_DEBUG"] != nil

    // MARK: NSWindowDelegate

    func windowDidResignKey(_ notification: Notification) { input.releaseAll() }
    func windowDidChangeScreen(_ notification: Notification) {
        if let s = window.screen { gameView.preferredFramesPerSecond = max(60, s.maximumFramesPerSecond) }
    }
}
