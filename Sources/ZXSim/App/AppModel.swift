import AppKit
import UniformTypeIdentifiers

/// Central coordinator: owns the emulator, audio, renderer, input and windows.
@MainActor
final class AppModel: NSObject, NSWindowDelegate {
    nonisolated static let fileExtensions: Set<String> = ["tap", "tzx", "wav", "trd", "scl", "sna", "z80", "zxstate", "zip", "nes", "nesstate"]
    static let tapeExtensions: Set<String> = ["tap", "tzx", "wav"]

    /// The CRT settings of the machine whose look is live (`lookMachine`).
    var settings: CRTSettings {
        didSet {
            if swappingLook { return }
            if !suppressPersist { MachineDisplayStore.saveCRT(settings, lookMachine, defaults) }
            renderer?.settings = settings
            if let p = settingsPanel, p.settings != settings { p.set(settings) }
            profilesChanged(persist: false)
        }
    }
    /// User-defined display profiles and the active one (see AppModel+Profiles.swift).
    var profileLibrary: DisplayProfileLibrary {
        didSet { if !swappingLook { profilesChanged(persist: true) } }
    }
    /// Called whenever profiles, the active profile or the current look change (rebuilds the Display menu).
    var onProfilesChanged: (() -> Void)?
    /// The display options in here (glare, aspect, blending) belong to `lookMachine`.
    var prefs: AppPrefs {
        didSet {
            if swappingLook { return }
            savePrefs()
            applyPrefs(old: oldValue)
            profilesChanged(persist: false)
        }
    }

    /// Each machine has its own look (see AppModel+Looks.swift).
    var lookMachine = MachineKind.spectrum
    var otherLook: MachineDisplay
    /// NES "Crop Overscan"; nil = by region.
    var cropOverscan: Bool?
    var swappingLook = false
    /// Region of the NES picture (titles, default crop).
    var nesPALRegion = false
    /// ZXSIM_PRESET: a built-in preset for both machines.
    var forcedPreset: Preset?
    var forcedGlare: Bool?      // ZXSIM_GLARE
    let defaults: UserDefaults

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
    private(set) var nesControlsWindow: NESControlsWindow?
    let keyboardOverlay = KeyboardOverlay()
    lazy var states = StateManager(model: self)
    var status = EmuStatus()
    /// The active machine (only `switchMachine` changes it after launch).
    var machine = MachineKind.spectrum
    /// False while the app runs without the 48K ROM (NES only).
    var spectrumAvailable = false
    var nesLibrary = NESLibrary.standard
    /// What the window was last sized for.
    private var shownGeometry: [CGFloat] = []
    private var geometryPending = false
    private var controllers: [PadButtons] = []
    private var shownSaveError: String?
    private(set) var paused = false
    private(set) var turboToggled = false
    private var turboHeld = false
    private var timer: Timer?
    private var diskURLs: [URL?] = [nil, nil, nil, nil]
    /// The .tap/.tzx file the current tape came from (nil for zip, wav, recorded or no tape).
    var tapeURL: URL?
    private(set) var recordArmed = false
    var trdosLoaded = false
    var suppressPersist = false

    init(defaults: UserDefaults = .standard) {
        self.defaults = defaults
        let spectrum = MachineDisplayStore.load(.spectrum, defaults)
        settings = spectrum.crt
        prefs = defaults.data(forKey: MachineDisplayStore.prefsKey)
            .flatMap { try? JSONDecoder().decode(AppPrefs.self, from: $0) } ?? AppPrefs()
        profileLibrary = DisplayProfileStore.load(defaults)
        let nes = MachineDisplayStore.load(.nes, defaults)
        otherLook = nes
        cropOverscan = nes.cropOverscan
        super.init()
        suppressPersist = Persist.disabled
    }

    // MARK: Launch

    /// `rom` is the Spectrum's; without it only the NES is available. `initial` is the machine to start on.
    func launch(rom: Data?, initial: MachineKind = .spectrum) {
        if ProcessInfo.processInfo.environment["ZXSIM_NO_AUDIO"] == nil { audio.start() }
        let rate = Int(audio.sampleRate)
        let store = BatteryStore.standard
        emulator = Emulator(rom: rom, ring: audio.ring, mailbox: mailbox, sampleRate: rate, audioAvailable: audio.started,
                            cores: [{ NESCore(sampleRate: $0, store: store) }])
        spectrumAvailable = rom != nil
        machine = rom == nil ? .nes : initial
        input.machine = machine
        swapLook(to: machine)

        let scale = CGFloat(prefs.windowScale)
        let size = contentSize(scale: scale)
        window = NSWindow(contentRect: NSRect(origin: .zero, size: size),
                          styleMask: [.titled, .closable, .miniaturizable, .resizable], backing: .buffered, defer: false)
        window.title = "ZXSim"
        window.collectionBehavior = [.fullScreenPrimary]
        window.contentMinSize = minContentSize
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
            r.skin = Skin.find(prefs.skin)
            r.paletteProvider = { NESPalette.colours(region: $0.nesRegion) }
            logErr("renderer: \(r.shaderStatus), device \(r.device.name)")
        } else {
            logErr("Metal is not available")
        }

        renderer?.cropLines = [.nes: cropLines(.nes)]
        settingsPanel = SettingsPanel(settings: settings, model: self)
        settingsPanel.onChange = { [weak self] s in self?.settings = s }
        tapeWindow.onSeek = { [weak self] i in self?.emulator.send(.tapeSeek(i)) }
        keyboardOverlay.onKeys = { [weak self] k in self?.input.setVirtualKeys(k) }

        input.send = { [weak self] c in self?.emulator.send(c) }
        input.onTurbo = { [weak self] on in self?.turboHeld = on; self?.updateTurbo() }
        input.onMatrixChange = { [weak self] k in self?.keyboardOverlay.highlight(k) }
        input.joystick = prefs.joystick
        gamepad.onState = { [weak self] pads in
            guard let self else { return }
            self.controllers = pads
            self.updateNESControlsWindow()
            // A gamepad that is being redefined does not play as well.
            if self.nesControlsWindow?.padsChanged(pads) == true { self.input.setNESControllers([]); return }
            if self.machine == .nes { self.input.setNESControllers(pads) } else { self.input.setGamepad(PadButtons.kempston(pads)) }
        }
        gamepad.start()

        emulator.start()
        if machine == .nes { emulator.send(.activate(.nes)) }
        input.swapControllers = prefs.swapControllers
        input.nesControls = prefs.nesControls
        applyPrefs(old: nil)
        if spectrumAvailable, let d = RomManager.find("trdos.rom") { loadTRDOS(d) }

        window.center()
        window.makeKeyAndOrderFront(nil)
        window.makeFirstResponder(gameView)
        timer = Timer.scheduledTimer(withTimeInterval: 0.1, repeats: true) { [weak self] _ in
            MainActor.assumeIsolated { self?.tick() }
        }
        renderer?.onSnapshotSaved = { NSApp.terminate(nil) }

        // Test hooks (used for headless verification).
        let env = ProcessInfo.processInfo.environment
        if let p = env["ZXSIM_PRESET"], let preset = Preset(rawValue: p) {
            suppressPersist = true; forcedPreset = preset
            profileLibrary.activeID = nil; settings = CRTSettings.make(preset, for: lookMachine)
        }
        if let n = env["ZXSIM_SCALE"].flatMap(Int.init) { suppressPersist = true; prefs.windowScale = n }
        if let k = env["ZXSIM_SKIN"] { suppressPersist = true; otherLook.skin = k; prefs.skin = k }
        if let g = env["ZXSIM_GLARE"] { forcedGlare = g != "0"; renderer?.glare = g != "0" }   // not persisted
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

    /// Width, visible height and pixel aspect of the active machine's picture.
    private var geometry: (width: CGFloat, height: CGFloat, pixelAspect: CGFloat) {
        var f = FrameFormat.nominal(machine)
        if machine == .nes { f.pixelAspect = status.nes.pixelAspect }     // the region in use
        let crop = cropLines(machine)
        return (CGFloat(f.width), CGFloat(f.height - 2 * crop), CGFloat(f.pixelAspect))
    }

    private var minContentSize: NSSize { framed(NSSize(width: geometry.width, height: geometry.height)) }

    /// `picture`, or the size of the skin around it.
    private func framed(_ picture: NSSize) -> NSSize {
        guard let skin = Skin.find(prefs.skin) else { return picture }
        let s = skin.frameSize(picture: SIMD2(Float(picture.width), Float(picture.height)))
        return NSSize(width: CGFloat(s.x.rounded()), height: CGFloat(s.y.rounded()))
    }

    func contentSize(scale: CGFloat) -> NSSize {
        let g = geometry
        let par: CGFloat = prefs.aspectCorrection ? g.pixelAspect : 1.0
        return framed(NSSize(width: (g.width * scale * par).rounded(), height: g.height * scale))
    }

    /// Resizes the window when the machine, the shape of its picture or the skin changed.
    func updateGeometry() {
        updateRegion()
        renderer?.cropLines = [.nes: cropLines(.nes)]
        let g = geometry
        let frame = contentSize(scale: 1)              // tells the skins apart
        let now = [g.width, g.height, g.pixelAspect, prefs.aspectCorrection ? 1 : 0, frame.width, frame.height]
        guard now != shownGeometry, let window else { return }
        shownGeometry = now
        window.contentMinSize = minContentSize
        if window.styleMask.contains(.fullScreen) { geometryPending = true } else { applyWindowScale() }
    }

    func windowDidExitFullScreen(_ notification: Notification) {
        if geometryPending { geometryPending = false; applyWindowScale() }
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

    func showNESControls() {
        if nesControlsWindow == nil {
            nesControlsWindow = NESControlsWindow(controls: prefs.nesControls) { [weak self] in self?.prefs.nesControls = $0 }
        }
        updateNESControlsWindow()
        nesControlsWindow?.show()
    }
    private func updateNESControlsWindow() { nesControlsWindow?.setGamepads(gamepad.names, swapped: prefs.swapControllers) }

    private func applyPrefs(old: AppPrefs?) {
        renderer?.frameBlending = prefs.frameBlending
        renderer?.glare = prefs.glare
        renderer?.aspectCorrection = prefs.aspectCorrection
        renderer?.skin = Skin.find(prefs.skin)
        guard emulator != nil else { return }
        if old?.swapControllers != prefs.swapControllers { input.swapControllers = prefs.swapControllers }
        if old?.nesControls != prefs.nesControls { input.nesControls = prefs.nesControls }
        updateNESControlsWindow()
        if spectrumAvailable { sendSpectrumPrefs(old: old) }
        if old?.muted != prefs.muted { audio.setMuted(prefs.muted) }
        if old?.joystick != prefs.joystick { input.joystick = prefs.joystick }
        if old == nil || old?.windowScale != prefs.windowScale || old?.aspectCorrection != prefs.aspectCorrection { applyWindowScale() }
        if let old, old.skin != prefs.skin { updateGeometry() }
    }

    func sendSpectrumPrefs(old: AppPrefs? = nil) {
        if old?.fastLoad != prefs.fastLoad { emulator.send(.setFastLoad(prefs.fastLoad)) }
        if old?.fastSave != prefs.fastSave { emulator.send(.setFastSave(prefs.fastSave)) }
        if old?.autoTape != prefs.autoTape { emulator.send(.setAutoTape(prefs.autoTape)) }
        if old?.autoLoadTape != prefs.autoLoadTape { emulator.send(.setAutoLoad(prefs.autoLoadTape)) }
        if old?.tapeSound != prefs.tapeSound { emulator.send(.setTapeSound(prefs.tapeSound)) }
    }

    // MARK: Machine control

    func reset() { emulator.send(.reset) }
    func setPaused(_ p: Bool) { paused = p; emulator.send(.setPaused(p)) }
    func toggleTurbo() { turboToggled.toggle(); updateTurbo() }
    private func updateTurbo() { emulator.send(.setTurbo(turboHeld || turboToggled)) }

    func tapePlayStop() { emulator.send(status.tapePlaying ? .tapeStop : .tapePlay) }
    func tapeRewind() { emulator.send(.tapeRewind) }
    func ejectTape() { tapeURL = nil; emulator.send(.ejectTape) }

    // MARK: Files

    func open(urls: [URL]) { for u in urls { open(url: u) } }

    func open(url: URL) {
        switch FileRouter.route(url) {
        case .unsupported:
            alert("Unsupported file type", "ZXSim opens .tap .tzx .wav .trd .scl .sna .z80 .zxstate .nes .nesstate and .zip files.")
        case .unreadable: alert("Could not read file", url.path)
        case .nesState, .spectrumState: states.load(url: url)
        case .nesROM(let rom): openNES(rom, url: url)
        case .spectrum: openSpectrum(url: url)
        }
    }

    private func openSpectrum(url: URL) {
        let ext = url.pathExtension.lowercased()
        guard let data = try? Data(contentsOf: url) else { alert("Could not read file", url.path); return }
        let name = url.lastPathComponent
        // Do not ask for the Spectrum ROM for an archive that holds nothing for it.
        if !spectrumAvailable && ext == "zip"
            && FileRouter.zipEntry(data, extensions: ["tzx", "tap", "trd", "scl", "z80", "sna", "wav"]) == nil {
            alert("Could not open \(name)", "No supported file inside the ZIP"); return
        }
        guard ensureSpectrum() else { return }
        emulator.send(.loadFile(data, name: name) { [weak self] err in
            Task { @MainActor in
                guard let self else { return }
                if let err { self.alert("Could not open \(name)", err) } else {
                    self.switchMachine(.spectrum)
                    self.noteRecent(url)
                    self.states.programOpened(file: name)
                    if ext == "trd" || ext == "scl" { self.diskURLs[0] = url }
                    if ext == "tap" || ext == "tzx" { self.tapeURL = url } else if Self.tapeExtensions.contains(ext) || ext == "zip" { self.tapeURL = nil }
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
                    self.noteRecent(url)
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

    /// A warning that must be closed before the caller goes on.
    func alertNow(_ title: String, _ text: String) {
        let a = NSAlert()
        a.messageText = title; a.informativeText = text; a.alertStyle = .warning
        a.runModal()
    }

    // MARK: Tape recording (SAVE)

    /// "REC 2 blocks" for the status line, nil when nothing is recorded or recording.
    func recordingStatusText() -> String? {
        let n = status.recordedBlocks
        if n == 0 && status.recording == 0 { return nil }
        let blocks = n == 1 ? "1 block" : "\(n) blocks"
        switch status.recording {
        case 1: return "● REC \(blocks)"
        case 2: return "● REC \(blocks) (saving)"
        default: return "REC \(blocks)" + (status.recordedUnsaved > 0 ? " (unsaved)" : "")
        }
    }

    func toggleRecording() { recordArmed.toggle(); emulator.send(.setRecording(recordArmed)) }
    /// Clearing throws recorded blocks away, so ask when they have not been saved.
    func confirmClearRecorded() {
        if status.recordedUnsaved > 0 {
            let a = NSAlert()
            a.messageText = "Clear \(status.recordedBlocks) recorded block(s)?"
            a.informativeText = "\(status.recordedUnsaved) of them have not been saved."
            a.addButton(withTitle: "Cancel"); a.addButton(withTitle: "Clear")
            guard a.runModal() == .alertSecondButtonReturn else { return }
        }
        emulator.send(.clearRecorded)
    }

    func insertRecordedTape() {
        emulator.send(.insertRecordedTape { [weak self] err in
            Task { @MainActor in
                guard let self else { return }
                if let err { self.alert("Could not insert the recorded tape", err) } else { self.tapeURL = nil }
            }
        })
    }

    /// Tape > Save Recorded Tape As…: a save panel with a .tap / .tzx choice.
    func saveRecordedTape() {
        guard status.recordedBlocks > 0 else { alert("Nothing recorded", "SAVE something on the Spectrum first, or arm Tape > Record Tape Output for programs with their own saver."); return }
        let p = NSSavePanel()
        p.message = "Save the \(status.recordedBlocks) recorded block(s) as a tape file"
        p.nameFieldStringValue = "Recorded.tap"
        p.allowedContentTypes = ["tap", "tzx"].compactMap { UTType(filenameExtension: $0) }
        p.allowsOtherFileTypes = false
        let format = NSPopUpButton(frame: NSRect(x: 0, y: 0, width: 330, height: 26), pullsDown: false)
        format.addItems(withTitles: [".tap: standard blocks only (most compatible)", ".tzx: everything (turbo and custom savers)"])
        let box = NSView(frame: NSRect(x: 0, y: 0, width: 360, height: 40))
        format.frame.origin = NSPoint(x: 15, y: 7)
        box.addSubview(format)
        p.accessoryView = box
        let changer = FormatPicker(panel: p, popup: format)
        format.target = changer; format.action = #selector(FormatPicker.changed)
        guard p.runModal() == .OK, var chosen = p.url else { return }
        withExtendedLifetime(changer) {}
        let ext = chosen.pathExtension.lowercased()
        if ext != "tap" && ext != "tzx" { chosen.appendPathExtension(format.indexOfSelectedItem == 1 ? "tzx" : "tap") }
        let url = chosen
        let tzx = url.pathExtension.lowercased() == "tzx"
        emulator.send(.exportRecorded(tzx: tzx) { [weak self] data, err in
            Task { @MainActor in
                guard let self else { return }
                guard let data else { self.alert("Could not save the recorded tape", err ?? "Unknown error"); return }
                do {
                    try data.write(to: url)
                    self.emulator.send(.markRecordedSaved)
                } catch { self.alert("Could not save", error.localizedDescription) }
            }
        })
    }

    /// Tape > Append to Current Tape File: adds the recorded blocks to the end of the .tap/.tzx
    /// file that is inserted. Only on explicit request, after a confirmation.
    func appendToCurrentTape() {
        guard status.recordedBlocks > 0 else { alert("Nothing recorded", "There are no recorded blocks to append."); return }
        guard let url = tapeURL else { alert("No tape file", "Open a .tap or .tzx file first; recorded blocks can only be appended to those."); return }
        let a = NSAlert()
        a.messageText = "Append \(status.recordedBlocks) recorded block(s) to \(url.lastPathComponent)?"
        a.informativeText = "The file on disk will be modified. The recorded blocks are then removed from the recorder and the extended tape is inserted, positioned at the first new block."
        a.addButton(withTitle: "Cancel"); a.addButton(withTitle: "Append")
        guard a.runModal() == .alertSecondButtonReturn else { return }
        let tzx = url.pathExtension.lowercased() == "tzx"
        let firstNew = status.tapeBlockCount
        emulator.send(.exportRecorded(tzx: tzx) { [weak self] data, err in
            Task { @MainActor in
                guard let self else { return }
                guard let data else { self.alert("Could not append", err ?? "Unknown error"); return }
                do {
                    try Self.append(data, to: url, tzx: tzx)
                } catch { self.alert("Could not append to \(url.lastPathComponent)", error.localizedDescription); return }
                self.emulator.send(.clearRecorded)
                if let whole = try? Data(contentsOf: url) {
                    self.emulator.send(.insertTape(whole, name: url.lastPathComponent, block: firstNew) { [weak self] err in
                        if let err { Task { @MainActor in self?.alert("Appended, but could not reinsert the tape", err) } }
                    })
                }
            }
        })
    }

    nonisolated static func append(_ data: Data, to url: URL, tzx: Bool) throws {
        var payload = data
        if tzx {
            // a .tzx image starts with a 10-byte header; the existing file already has one
            let head = try FileHandle(forReadingFrom: url)
            defer { try? head.close() }
            guard let sig = try head.read(upToCount: 8), sig == Data("ZXTape!\u{1A}".utf8) else {
                throw NSError(domain: "ZXSim", code: 1, userInfo: [NSLocalizedDescriptionKey: "\(url.lastPathComponent) is not a valid .tzx file."])
            }
            payload = data.dropFirst(10)
        }
        let h = try FileHandle(forWritingTo: url)
        defer { try? h.close() }
        try h.seekToEnd()
        try h.write(contentsOf: payload)
    }

    var hasUnsavedRecording: Bool { status.recordedUnsaved > 0 }

    // MARK: Status

    private func tick() {
        status = emulator.status()
        updateGeometry()
        if let e = status.nes.saveError, shownSaveError == nil { shownSaveError = e; alert("Could not save the game", e) }
        if status.nes.saveError == nil { shownSaveError = nil }
        var parts = machine == .nes ? nesStatusParts() : []
        parts.append(String(format: "%.1f fps", status.fps))
        if status.turbo { parts.append("TURBO") }
        if status.paused { parts.append("PAUSED") }
        if machine == .spectrum && status.tapePresent {
            parts.append("TAPE \(status.tapePlaying ? "▶" : "■") \(min(status.tapeBlock + 1, max(status.tapeBlockCount, 1)))/\(status.tapeBlockCount)")
        }
        if machine == .spectrum, let rec = recordingStatusText() { parts.append(rec) }
        var disks = ""
        for d in 0..<4 where status.hasDisk[d] {
            let letter = String(UnicodeScalar(UInt8(65 + d)))
            disks += (status.diskActivity == d ? "[\(letter)●]" : "[\(letter)]")
        }
        if !disks.isEmpty { parts.append("DISK " + disks) }
        let title = "ZXSim — " + parts.joined(separator: "  ")
        if window.title != title { window.title = title }
        var ov = parts
        if machine == .nes && status.nes.hasCartridge { ov.append("mapper \(status.nes.mapper)") }
        let ms = Int(Double(status.audioLevel) / audio.sampleRate * 1000)
        ov.append(audio.started ? "audio \(ms)ms\(status.underruns > 0 ? " u\(status.underruns)" : "")" : "no audio")
        if let r = renderer { ov.append(String(format: "disp %.0fHz", r.displayFPS)) }
        gameView.setOverlay(ov.joined(separator: " | "), visible: prefs.showStatus)
        tapeWindow.update(status)
        if debugStatus {
            debugTick += 1
            if debugTick % 10 == 0, let r = renderer {
                logErr(String(format: "emu %.2f fps  disp %.1f Hz  audioPaced=%d level=%dms underruns=%d  frameDt min/max %.1f/%.1f ms  blendAlpha[min..max] %.2f..%.2f  gpu %.1fms",
                              status.fps, r.displayFPS, status.audioPaced ? 1 : 0,
                              Int(Double(status.audioLevel) / audio.sampleRate * 1000), status.underruns,
                              r.dtMin * 1000, r.dtMax * 1000, r.alphaMin, r.alphaMax, r.gpuTimes.take() * 1000))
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

/// Keeps the extension in a save panel's name field in step with its format pop-up.
@MainActor
final class FormatPicker: NSObject {
    let panel: NSSavePanel
    let popup: NSPopUpButton
    init(panel: NSSavePanel, popup: NSPopUpButton) { self.panel = panel; self.popup = popup }
    @objc func changed() {
        let base = (panel.nameFieldStringValue as NSString).deletingPathExtension
        panel.nameFieldStringValue = base + (popup.indexOfSelectedItem == 1 ? ".tzx" : ".tap")
    }
}
