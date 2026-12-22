import AppKit
import UniformTypeIdentifiers

@MainActor
final class AppDelegate: NSObject, NSApplicationDelegate, NSMenuDelegate, NSMenuItemValidation {
    let model = AppModel()
    private var pendingURLs: [URL] = []
    private var launched = false
    private let recentMenu = NSMenu(title: "Open Recent")

    func applicationDidFinishLaunching(_ notification: Notification) {
        NSApp.setActivationPolicy(.regular)
        buildMenus()

        let args = CommandLine.arguments.dropFirst().filter { !$0.hasPrefix("-") }
        pendingURLs += args.map { URL(fileURLWithPath: $0) }
        // AppKit may deliver a command-line file through application(_:open:) as well.
        var seen = Set<String>()
        pendingURLs = pendingURLs.filter { seen.insert($0.standardizedFileURL.path).inserted }
        // A NES file needs no Spectrum ROM.
        let onlyNES = !pendingURLs.isEmpty && pendingURLs.allSatisfy(FileRouter.isNES)

        var rom = RomManager.find("48.rom")
        if rom == nil && !onlyNES {
            var nesOnly = false
            switch RomManager.promptAtLaunch() {
            case .rom(let d): rom = d
            case .nesOnly: nesOnly = true
            case .quit: break
            }
            if rom == nil, ProcessInfo.processInfo.environment["ZXSIM_ALLOW_NO_ROM"] != nil {
                logErr("no ROM: running with a blank ROM (ZXSIM_ALLOW_NO_ROM)")
                rom = Data(count: 16384)
            }
            if rom == nil && !nesOnly { NSApp.terminate(nil); return }
        }
        model.launch(rom: rom, initial: onlyNES ? .nes : .spectrum)
        launched = true
        NSApp.activate(ignoringOtherApps: true)

        if !pendingURLs.isEmpty { model.open(urls: pendingURLs); pendingURLs = [] }
        else if ProcessInfo.processInfo.environment["ZXSIM_SNAPSHOT"] == nil {
            DispatchQueue.main.async { [model] in model.states.offerResume() }
        }
        model.states.installTestHooks()
    }

    func application(_ application: NSApplication, open urls: [URL]) {
        if launched { model.open(urls: urls) } else { pendingURLs += urls }
    }

    func applicationShouldTerminateAfterLastWindowClosed(_ sender: NSApplication) -> Bool { true }

    func applicationShouldTerminate(_ sender: NSApplication) -> NSApplication.TerminateReply {
        guard launched else { return .terminateNow }
        let dirty = model.emulator.status().dirty
        if let d = dirty.firstIndex(of: true), ProcessInfo.processInfo.environment["ZXSIM_SNAPSHOT"] == nil {
            let a = NSAlert()
            a.messageText = "Disk \(Character(UnicodeScalar(65 + d)!)) has unsaved changes"
            a.informativeText = "Use File > Save Disk As… first, or quit and lose the changes."
            a.addButton(withTitle: "Cancel"); a.addButton(withTitle: "Quit Anyway")
            if a.runModal() == .alertFirstButtonReturn { return .terminateCancel }
        }
        if model.hasUnsavedRecording, ProcessInfo.processInfo.environment["ZXSIM_SNAPSHOT"] == nil {
            let n = model.status.recordedUnsaved
            let a = NSAlert()
            a.messageText = "\(n) recorded tape block\(n == 1 ? " has" : "s have") not been saved"
            a.informativeText = "Use Tape > Save Recorded Tape As… (or Append to Current Tape File) first, or quit and lose them."
            a.addButton(withTitle: "Cancel"); a.addButton(withTitle: "Quit Anyway")
            if a.runModal() == .alertFirstButtonReturn { return .terminateCancel }
        }
        if let error = model.flushNESBattery() {
            logErr(error)
            if ProcessInfo.processInfo.environment["ZXSIM_SNAPSHOT"] == nil {
                let a = NSAlert()
                a.messageText = "The NES game could not be saved"
                a.informativeText = error
                a.addButton(withTitle: "Cancel"); a.addButton(withTitle: "Quit Anyway")
                if a.runModal() == .alertFirstButtonReturn { return .terminateCancel }
            }
        }
        model.states.autoSaveOnQuit()
        return .terminateNow
    }

    func applicationWillTerminate(_ notification: Notification) { if launched { model.shutdown() } }
    func applicationDidResignActive(_ notification: Notification) { if launched { model.input.releaseAll() } }

    // MARK: Menus

    private func item(_ title: String, _ action: Selector?, _ key: String = "", _ mods: NSEvent.ModifierFlags = [.command], tag: Int = 0) -> NSMenuItem {
        let i = NSMenuItem(title: title, action: action, keyEquivalent: key)
        i.keyEquivalentModifierMask = mods
        i.target = (action != nil && action != #selector(NSWindow.toggleFullScreen(_:)) && action != #selector(NSApplication.terminate(_:))
                    && action != #selector(NSApplication.hide(_:)) && action != #selector(NSApplication.hideOtherApplications(_:))
                    && action != #selector(NSApplication.unhideAllApplications(_:)) && action != #selector(NSWindow.performMiniaturize(_:))
                    && action != #selector(NSWindow.performClose(_:)) && action != #selector(NSApplication.orderFrontStandardAboutPanel(_:))) ? self : nil
        i.tag = tag
        return i
    }

    private func submenu(_ title: String, _ items: [NSMenuItem]) -> NSMenuItem {
        let m = NSMenu(title: title)
        items.forEach { m.addItem($0) }
        m.delegate = self
        let i = NSMenuItem(title: title, action: nil, keyEquivalent: "")
        i.submenu = m
        return i
    }

    private func driveItems(_ title: String, _ action: Selector) -> [NSMenuItem] {
        (0..<4).map { item("\(title) \(String(UnicodeScalar(UInt8(65 + $0))))…", action, "", [], tag: $0) }
    }

    private func buildMenus() {
        let main = NSMenu()

        // App
        let app = NSMenu(title: "ZXSim")
        app.addItem(item("About ZXSim", #selector(NSApplication.orderFrontStandardAboutPanel(_:))))
        app.addItem(.separator())
        app.addItem(item("Display Settings…", #selector(showSettings), ",", [.command]))
        app.addItem(.separator())
        app.addItem(item("Hide ZXSim", #selector(NSApplication.hide(_:)), "h"))
        app.addItem(item("Hide Others", #selector(NSApplication.hideOtherApplications(_:)), "h", [.command, .option]))
        app.addItem(item("Show All", #selector(NSApplication.unhideAllApplications(_:))))
        app.addItem(.separator())
        app.addItem(item("Quit ZXSim", #selector(NSApplication.terminate(_:)), "q"))
        let appItem = NSMenuItem(); appItem.submenu = app; main.addItem(appItem)

        // File
        let recent = NSMenuItem(title: "Open Recent", action: nil, keyEquivalent: "")
        recentMenu.delegate = self
        recent.submenu = recentMenu
        var fileItems: [NSMenuItem] = [item("Open…", #selector(openFile), "o"), recent, .separator(),
                                       item("Save State", #selector(saveState), "s"),
                                       item("Load State", #selector(loadState), "l"),
                                       item("Save State As…", #selector(saveStateAs), "s", [.command, .shift]),
                                       item("Export Snapshot (.z80)…", #selector(exportSnapshot), "e", [.command, .option]),
                                       item("States…", #selector(showStates), "s", [.command, .option]),
                                       item("Auto-Save on Quit and Offer to Resume", #selector(toggleAutoSave)),
                                       .separator()]
        let insert = submenu("Insert Disk", driveItems("Insert Disk into", #selector(insertDisk(_:))))
        let save = submenu("Save Disk As (TRD)", (0..<4).map { item("Save Drive \(String(UnicodeScalar(UInt8(65 + $0)))) As…", #selector(saveDisk(_:)), "", [], tag: $0) })
        let eject = submenu("Eject Disk", (0..<4).map { item("Eject Drive \(String(UnicodeScalar(UInt8(65 + $0))))", #selector(ejectDisk(_:)), "", [], tag: $0) })
        fileItems += [insert, save, eject, .separator(), item("Eject Tape", #selector(ejectTape)), .separator(),
                      item("Load TR-DOS ROM…", #selector(loadTRDOSROM)), .separator(),
                      item("Close Window", #selector(NSWindow.performClose(_:)), "w")]
        main.addItem(submenu("File", fileItems))

        // Machine
        main.addItem(submenu("Machine", [
            item("ZX Spectrum 48K", #selector(selectSpectrum), "", []),
            item("NES / Famicom", #selector(selectNES), "", []),
            submenu("NES Region", NESRegionChoice.allCases.enumerated().map { item($0.element.title, #selector(setNESRegion(_:)), "", [], tag: $0.offset) }),
            item("NES Controls…", #selector(showNESControls), "", []),
            item("Swap Controllers", #selector(swapControllers), "", []),
            .separator(),
            item("Reset", #selector(resetMachine), "r"),
            item("Power Cycle", #selector(powerCycle), "", []),
            item("Pause", #selector(togglePause), "p", [.command, .option]),
            item("Turbo (toggle; hold Tab for warp)", #selector(toggleTurbo), "t", [.command, .shift]),
            .separator(),
            item("Fast Load (ROM trap)", #selector(toggleFastLoad)),
            item("Fast Save (ROM trap)", #selector(toggleFastSave)),
            item("Auto-Type LOAD \"\" When a Tape Is Opened", #selector(toggleAutoLoad)),
            item("Auto Tape Start", #selector(toggleAutoTape)),
            item("Tape Sound", #selector(toggleTapeSound)),
            item("Mute", #selector(toggleMute), "m", [.command, .shift]),
            .separator(),
            submenu("Joystick / Arrow Keys", JoystickMode.allCases.map { item($0.title, #selector(setJoystick(_:)), "", [], tag: $0.rawValue) }),
            item("Show Spectrum Keyboard", #selector(showKeyboard), "k", [.command, .option]),
        ]))

        // Tape
        main.addItem(submenu("Tape", [
            item("Play / Stop", #selector(tapePlayStop), "j", [.command]),
            item("Rewind", #selector(tapeRewind), "j", [.command, .shift]),
            item("Block List…", #selector(showTapeBlocks), "l", [.command, .option]),
            .separator(),
            item("Record Tape Output (custom savers)", #selector(toggleRecording)),
            item("Save Recorded Tape As…", #selector(saveRecorded)),
            item("Append to Current Tape File…", #selector(appendRecorded)),
            item("Insert Recorded Tape for Loading", #selector(insertRecorded)),
            item("Clear Recorded Tape", #selector(clearRecorded)),
        ]))

        // Display
        var disp: [NSMenuItem] = []
        for (i, p) in Preset.allCases.enumerated() where p != .custom {
            disp.append(item(p.title, #selector(setPreset(_:)), String(i + 5), [.command, .option], tag: i))
        }
        let anchor = NSMenuItem.separator(); anchor.tag = Self.profileAnchorTag   // user profiles are inserted after this
        disp += [anchor, .separator(),
                 item("Save as Profile…", #selector(saveProfileAs)),
                 item("Update Profile", #selector(updateProfile)),
                 item("Revert to Stored Profile", #selector(revertProfile)),
                 item("Manage Profiles…", #selector(manageProfiles)),
                 .separator(), item("Settings…", #selector(showSettings)), .separator()]
        for n in 1...6 { disp.append(item("Window Size \(n)x", #selector(setScale(_:)), String(n), [.command], tag: n)) }
        disp += [item("Enter Full Screen", #selector(NSWindow.toggleFullScreen(_:)), "f", [.command, .control]), .separator(),
                 item("Screen Glare", #selector(toggleGlare), "g", [.command]),
                 item("Aspect Correction (PAL pixel shape)", #selector(toggleAspect)),
                 item("Blend Frames to Display Rate", #selector(toggleBlend)),
                 item("Show Status Overlay", #selector(toggleStatus))]
        disp.insert(item("Crop Overscan (NES)", #selector(toggleCrop)), at: disp.firstIndex { $0.action == #selector(toggleAspect) }!)
        let skins = submenu("Skin", [item("None", #selector(setSkin(_:))), .separator()] + Skin.all.map {
            let i = item($0.title, #selector(setSkin(_:))); i.representedObject = $0.id; return i
        })
        disp.insert(contentsOf: [skins, .separator()], at: disp.firstIndex { $0.action == #selector(toggleGlare) }!)
        let displayItem = submenu("Display", disp)
        main.addItem(displayItem)
        model.onProfilesChanged = { [weak self] in self?.rebuildProfileMenu() }
        rebuildProfileMenu(displayItem.submenu)

        // Window
        let win = NSMenu(title: "Window")
        win.addItem(item("Minimize", #selector(NSWindow.performMiniaturize(_:)), "m"))
        let winItem = NSMenuItem(title: "Window", action: nil, keyEquivalent: ""); winItem.submenu = win; main.addItem(winItem)
        NSApp.windowsMenu = win

        // Help
        let help = submenu("Help", [item("Keyboard Mapping", #selector(showHelp), "?", [.command])])
        main.addItem(help)
        NSApp.helpMenu = help.submenu

        NSApp.mainMenu = main
    }

    private static let profileAnchorTag = 9001

    /// Rebuilds the user-profile items of the Display menu (after the built-in presets).
    /// The first two profiles get ⌥⌘9 and ⌥⌘0.
    private func rebuildProfileMenu(_ menu: NSMenu? = nil) {
        guard let menu = menu ?? NSApp.mainMenu?.item(withTitle: "Display")?.submenu,
              let a = menu.items.firstIndex(where: { $0.tag == Self.profileAnchorTag }) else { return }
        while a + 1 < menu.items.count, menu.items[a + 1].action == #selector(selectProfile(_:)) { menu.removeItem(at: a + 1) }
        let profiles = model.profileLibrary.profiles
        menu.items[a].isHidden = profiles.isEmpty
        for (n, p) in profiles.enumerated() {
            let i = item(p.name, #selector(selectProfile(_:)), n == 0 ? "9" : n == 1 ? "0" : "", [.command, .option])
            i.representedObject = p.id
            menu.insertItem(i, at: a + 1 + n)
        }
    }

    // MARK: Menu delegate / validation

    func menuNeedsUpdate(_ menu: NSMenu) {
        guard menu === recentMenu else { return }
        menu.removeAllItems()
        let urls = NSDocumentController.shared.recentDocumentURLs
        for u in urls {
            let i = NSMenuItem(title: u.lastPathComponent, action: #selector(openRecent(_:)), keyEquivalent: "")
            i.target = self; i.representedObject = u
            menu.addItem(i)
        }
        if !urls.isEmpty { menu.addItem(.separator()) }
        let clear = NSMenuItem(title: "Clear Menu", action: #selector(clearRecent), keyEquivalent: "")
        clear.target = self; clear.isEnabled = !urls.isEmpty
        menu.addItem(clear)
    }

    func validateMenuItem(_ menuItem: NSMenuItem) -> Bool {
        guard launched, let a = menuItem.action else { return true }
        let s = model.status
        func check(_ on: Bool) { menuItem.state = on ? .on : .off }
        let nes = model.machine == .nes
        let usable = !(nes ? Self.spectrumOnly : Self.nesOnly).contains(a)
        switch a {
        case #selector(selectSpectrum): check(!nes)
        case #selector(selectNES): check(nes)
        case #selector(setNESRegion(_:)):
            let choice = NESRegionChoice.allCases[menuItem.tag]
            if choice == .auto { menuItem.title = s.nes.hasCartridge ? "Auto (detected: \(s.nes.detectedRegion.title))" : "Auto" }
            check(s.nes.regionChoice == choice)
            return usable
        case #selector(powerCycle): return usable && s.nes.hasCartridge
        case #selector(swapControllers): check(model.prefs.swapControllers); return usable
        case #selector(saveState), #selector(saveStateAs): return model.states.canSave
        case #selector(resetMachine): return !nes || s.nes.hasCartridge
        case #selector(togglePause): check(model.paused)
        case #selector(toggleTurbo): check(model.turboToggled)
        case #selector(toggleFastLoad): check(model.prefs.fastLoad); return usable
        case #selector(toggleFastSave): check(model.prefs.fastSave); return usable
        case #selector(toggleRecording): check(model.recordArmed); return usable
        case #selector(saveRecorded), #selector(insertRecorded), #selector(clearRecorded): return usable && s.recordedBlocks > 0
        case #selector(appendRecorded): return usable && s.recordedBlocks > 0 && model.tapeURL != nil
        case #selector(toggleAutoTape): check(model.prefs.autoTape); return usable
        case #selector(toggleAutoLoad): check(model.prefs.autoLoadTape); return usable
        case #selector(toggleTapeSound): check(model.prefs.tapeSound); return usable
        case #selector(toggleMute): check(model.prefs.muted)
        case #selector(setJoystick(_:)): check(model.prefs.joystick.rawValue == menuItem.tag); return usable
        case #selector(setPreset(_:)):
            let p = Preset.allCases[menuItem.tag]
            menuItem.title = p.title(for: model.lookMachine, palRegion: model.nesPALRegion)
            check(model.profileLibrary.activeID == nil && p == model.settings.preset)
        case #selector(selectProfile(_:)):
            if let id = menuItem.representedObject as? UUID, let p = model.profileLibrary.profile(id: id) {
                menuItem.title = model.profileLibrary.title(of: p, current: model.currentLook)
                check(id == model.profileLibrary.activeID)
            }
        case #selector(updateProfile), #selector(revertProfile):
            let lib = model.profileLibrary
            if let p = lib.activeProfile {
                menuItem.title = (a == #selector(updateProfile) ? "Update Profile “\(p.name)”" : "Revert to Stored Profile “\(p.name)”")
            } else {
                menuItem.title = a == #selector(updateProfile) ? "Update Profile" : "Revert to Stored Profile"
            }
            return model.activeProfileIsModified
        case #selector(setScale(_:)): check(model.prefs.windowScale == menuItem.tag)
        case #selector(toggleAspect):
            menuItem.title = "Aspect Correction (\(nes ? "TV" : "PAL") pixel shape)"
            check(model.prefs.aspectCorrection)
        case #selector(toggleCrop): check(nes && model.cropsOverscan); return usable
        case #selector(toggleBlend): check(model.prefs.frameBlending)
        case #selector(toggleStatus): check(model.prefs.showStatus)
        case #selector(setSkin(_:)): check(Skin.find(model.prefs.skin)?.id == menuItem.representedObject as? String)
        case #selector(toggleGlare): check(model.prefs.glare)
        case #selector(toggleAutoSave): check(model.prefs.autoSaveOnQuit)
        case #selector(loadState): return model.states.hasQuickState
        case #selector(ejectTape), #selector(tapeRewind): return usable && s.tapePresent
        case #selector(tapePlayStop): menuItem.title = s.tapePlaying ? "Stop" : "Play"; return usable && s.tapePresent
        case #selector(saveDisk(_:)), #selector(ejectDisk(_:)): return usable && s.hasDisk[menuItem.tag]
        case #selector(insertDisk(_:)):
            check(s.hasDisk[menuItem.tag]); return usable
        default: break
        }
        return usable
    }

    private static let spectrumOnly: Set<Selector> = [
        #selector(toggleFastLoad), #selector(toggleFastSave), #selector(toggleAutoLoad), #selector(toggleAutoTape),
        #selector(toggleTapeSound), #selector(setJoystick(_:)), #selector(showKeyboard),
        #selector(tapePlayStop), #selector(tapeRewind), #selector(showTapeBlocks), #selector(toggleRecording),
        #selector(saveRecorded), #selector(appendRecorded), #selector(insertRecorded), #selector(clearRecorded),
        #selector(insertDisk(_:)), #selector(saveDisk(_:)), #selector(ejectDisk(_:)), #selector(ejectTape),
        #selector(loadTRDOSROM), #selector(exportSnapshot),
    ]
    private static let nesOnly: Set<Selector> = [#selector(setNESRegion(_:)), #selector(powerCycle), #selector(swapControllers),
                                                 #selector(toggleCrop)]

    // MARK: Actions

    @objc func selectSpectrum() { model.switchMachine(.spectrum) }
    @objc func selectNES() { model.switchMachine(.nes) }
    @objc func setNESRegion(_ s: NSMenuItem) { model.setNESRegion(NESRegionChoice.allCases[s.tag]) }
    @objc func powerCycle() { model.powerCycle() }
    @objc func showNESControls() { model.showNESControls() }
    @objc func swapControllers() { model.prefs.swapControllers.toggle() }

    @objc func openFile() {
        let p = NSOpenPanel()
        p.message = "Open a tape, disk image, snapshot, NES ROM or saved state"
        p.allowedContentTypes = AppModel.fileExtensions.sorted().compactMap { UTType(filenameExtension: $0) }
        p.allowsOtherFileTypes = true
        p.allowsMultipleSelection = false
        if p.runModal() == .OK { model.open(urls: p.urls) }
    }
    @objc func openRecent(_ s: NSMenuItem) { if let u = s.representedObject as? URL { model.open(url: u) } }
    @objc func clearRecent() { NSDocumentController.shared.clearRecentDocuments(nil) }
    @objc func insertDisk(_ s: NSMenuItem) { model.chooseDisk(drive: s.tag) }
    @objc func saveDisk(_ s: NSMenuItem) { model.saveDisk(drive: s.tag) }
    @objc func ejectDisk(_ s: NSMenuItem) { model.emulator.send(.ejectDisk(s.tag)) }
    @objc func ejectTape() { model.ejectTape() }
    @objc func loadTRDOSROM() { model.chooseTRDOSROM() }

    @objc func saveState() { model.states.quickSave() }
    @objc func loadState() { model.states.quickLoad() }
    @objc func saveStateAs() { model.states.saveAs() }
    @objc func exportSnapshot() { model.states.exportZ80() }
    @objc func showStates() { model.states.showStates() }
    @objc func toggleAutoSave() { model.prefs.autoSaveOnQuit.toggle() }

    @objc func resetMachine() { model.reset() }
    @objc func togglePause() { model.setPaused(!model.paused) }
    @objc func toggleTurbo() { model.toggleTurbo() }
    @objc func toggleFastLoad() { model.prefs.fastLoad.toggle() }
    @objc func toggleFastSave() { model.prefs.fastSave.toggle() }
    @objc func toggleAutoTape() { model.prefs.autoTape.toggle() }
    @objc func toggleAutoLoad() { model.prefs.autoLoadTape.toggle() }
    @objc func toggleTapeSound() { model.prefs.tapeSound.toggle() }
    @objc func toggleMute() { model.prefs.muted.toggle() }
    @objc func setJoystick(_ s: NSMenuItem) { model.prefs.joystick = JoystickMode(rawValue: s.tag) ?? .keyboard }
    @objc func showKeyboard() { model.keyboardOverlay.show() }

    @objc func tapePlayStop() { model.tapePlayStop() }
    @objc func tapeRewind() { model.tapeRewind() }
    @objc func showTapeBlocks() { model.tapeWindow.show() }
    @objc func toggleRecording() { model.toggleRecording() }
    @objc func saveRecorded() { model.saveRecordedTape() }
    @objc func appendRecorded() { model.appendToCurrentTape() }
    @objc func insertRecorded() { model.insertRecordedTape() }
    @objc func clearRecorded() { model.confirmClearRecorded() }

    @objc func setPreset(_ s: NSMenuItem) { model.selectBuiltIn(Preset.allCases[s.tag]) }
    @objc func selectProfile(_ s: NSMenuItem) { if let id = s.representedObject as? UUID { model.selectProfile(id) } }
    @objc func saveProfileAs() { model.saveProfileAs() }
    @objc func updateProfile() { model.updateActiveProfile() }
    @objc func revertProfile() { model.revertActiveProfile() }
    @objc func manageProfiles() { model.manageProfiles() }
    @objc func showSettings() { model.settingsPanel.show() }
    @objc func setScale(_ s: NSMenuItem) { model.prefs.windowScale = s.tag; model.applyWindowScale() }
    @objc func toggleCrop() { model.toggleCropOverscan() }
    @objc func toggleAspect() { model.prefs.aspectCorrection.toggle() }
    @objc func toggleBlend() { model.prefs.frameBlending.toggle() }
    @objc func toggleStatus() { model.prefs.showStatus.toggle() }
    @objc func setSkin(_ s: NSMenuItem) { model.prefs.skin = s.representedObject as? String }
    @objc func toggleGlare() { model.prefs.glare.toggle() }

    @objc func showHelp() {
        let controls = model.prefs.nesControls
        func nesKeys(_ player: Int) -> String {
            let k = NESControlsWindow.order.compactMap { b in
                controls.key(.init(player, b)).map { "\(b.title) = \(KeyName.of($0))" }
            }
            return k.isEmpty ? "no keys" : k.joined(separator: ", ")
        }
        let a = NSAlert()
        a.messageText = "Keyboard mapping"
        a.informativeText = """
        Letters, digits, Space, Return = the same Spectrum keys.
        Left Shift = CAPS SHIFT.  Right Shift, Control, Right Option = SYMBOL SHIFT.
        Backspace = CAPS+0 (DELETE).  Esc = CAPS+SPACE (BREAK).
        Arrows = CAPS+5/6/7/8, or a joystick (Machine > Joystick).
        Punctuation , . / ; ' - = [ ] \\ are sent as SYMBOL SHIFT combinations;
        Shift with them gives < > ? : " _ + { } |.
        Tab (hold) = turbo.  ⌥⌘K shows an on-screen keyboard.
        Left Option = joystick fire in joystick modes.
        Gamepads work as a Kempston joystick.
        Drop .tap .tzx .wav .trd .scl .sna .z80 .zxstate .nes .nesstate or .zip files on the window.

        NES player 1: \(nesKeys(0)).
        NES player 2: \(nesKeys(1)).
        Machine > NES Controls… changes the keys and gamepad buttons of both players.
        Tab (hold) = turbo.  ⌘R = the reset button; Machine > Power Cycle switches off and on.
        The first gamepad is player 1, the second player 2 (Machine > Swap Controllers exchanges them).
        """
        a.runModal()
    }
}
