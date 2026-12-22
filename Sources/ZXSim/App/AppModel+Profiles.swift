import AppKit
import UniformTypeIdentifiers

/// Display Profiles: applying, saving, renaming, deleting, importing and exporting.
/// A profile = the complete CRTSettings + Screen Glare + Aspect Correction + Frame Blending + skin
/// (`DisplayLook`). Built-in presets only change the CRT settings and are never modified.
extension AppModel {
    /// The current look, as a profile would store it.
    var currentLook: DisplayLook {
        DisplayLook(crt: settings, glare: prefs.glare, aspectCorrection: prefs.aspectCorrection, frameBlending: prefs.frameBlending,
                    skin: prefs.skin)
    }

    var activeProfileIsModified: Bool { profileLibrary.isModified(current: currentLook) }

    func profilesChanged(persist: Bool) {
        if persist && !suppressPersist { DisplayProfileStore.save(profileLibrary, defaults, machine: lookMachine) }
        settingsPanel?.refreshProfiles()
        if persist { onProfilesChanged?() }
    }

    // MARK: Applying

    /// Selects a built-in preset (leaves any active profile; display options are untouched).
    func selectBuiltIn(_ p: Preset) {
        profileLibrary.activeID = nil
        settings = CRTSettings.make(p, for: lookMachine)
    }

    /// Keeps the current settings but detaches them from the active profile.
    func detachProfile() { profileLibrary.activeID = nil }

    func selectProfile(_ id: UUID) {
        guard let p = profileLibrary.profile(id: id) else { return }
        apply(p.look)
        profileLibrary.activeID = id
    }

    /// Re-applies the stored look of the active profile, discarding slider changes.
    func revertActiveProfile() {
        guard let id = profileLibrary.activeID else { return }
        selectProfile(id)
    }

    private func apply(_ look: DisplayLook) {
        if prefs.glare != look.glare { prefs.glare = look.glare }
        if prefs.aspectCorrection != look.aspectCorrection { prefs.aspectCorrection = look.aspectCorrection }
        if prefs.frameBlending != look.frameBlending { prefs.frameBlending = look.frameBlending }
        if prefs.skin != look.skin { prefs.skin = look.skin }
        settings = look.crt
    }

    // MARK: Saving

    /// "Save as Profile…": asks for a name, refuses empty names, offers to overwrite a duplicate.
    func saveProfileAs() {
        var text = profileLibrary.activeProfile?.name ?? ""
        var message = "Saves the current display settings (CRT sliders, skin, Screen Glare, Aspect Correction and Frame Blending) under a name."
        while true {
            guard let raw = promptName(title: "Save as Profile", message: message, initial: text, button: "Save") else { return }
            text = raw
            switch profileLibrary.validate(raw) {
            case .success(let name):
                profileLibrary.add(name: name, look: currentLook)
                return
            case .failure(.duplicate(let id)):
                let name = DisplayProfileLibrary.normalize(raw)
                if confirm("Replace the profile “\(name)”?", "A profile with this name already exists. Replacing it stores the current display settings in it.", ok: "Replace") {
                    profileLibrary.update(id: id, look: currentLook)
                    profileLibrary.activeID = id
                    return
                }
                message = "Choose a different name."
            case .failure(let e):
                message = e.message
            }
        }
    }

    /// Stores the current settings in the active profile.
    func updateActiveProfile() {
        guard let id = profileLibrary.activeID else { return }
        updateProfile(id)
    }

    func updateProfile(_ id: UUID) {
        profileLibrary.update(id: id, look: currentLook)
        profileLibrary.activeID = id   // the settings now equal this profile
    }

    // MARK: Managing

    func renameProfile(_ id: UUID) {
        guard let p = profileLibrary.profile(id: id) else { return }
        var text = p.name
        var message = "Enter a new name."
        while true {
            guard let raw = promptName(title: "Rename Profile", message: message, initial: text, button: "Rename") else { return }
            text = raw
            switch profileLibrary.validate(raw, excluding: id) {
            case .success(let name): profileLibrary.rename(id: id, to: name); return
            case .failure(let e): message = e.message
            }
        }
    }

    func deleteProfile(_ id: UUID) {
        guard let p = profileLibrary.profile(id: id) else { return }
        guard confirm("Delete the profile “\(p.name)”?", "This cannot be undone. The current display settings stay as they are.", ok: "Delete", destructive: true) else { return }
        removeProfile(id)
    }

    /// Deletes a profile; it may also be the other machine's active one.
    func removeProfile(_ id: UUID) {
        profileLibrary.delete(id: id)
        if otherLook.activeProfileID == id { otherLook.activeProfileID = nil }
    }

    func manageProfiles() { settingsPanel.showProfileManager() }

    // MARK: Import / export

    func exportProfile(_ id: UUID) {
        guard let p = profileLibrary.profile(id: id) else { return }
        let panel = NSSavePanel()
        panel.message = "Export the stored profile “\(p.name)”"
        panel.nameFieldStringValue = Self.fileName(for: p.name) + ".json"
        panel.allowedContentTypes = [.json]
        guard panel.runModal() == .OK, let url = panel.url else { return }
        do { try DisplayProfileFile(p).encoded().write(to: url, options: .atomic) } catch {
            alert("Could not export the profile", error.localizedDescription)
        }
    }

    /// Imports a profile file. Returns the id of the added profile.
    @discardableResult
    func importProfile() -> UUID? {
        let panel = NSOpenPanel()
        panel.message = "Choose a ZXSim display profile (.json)"
        panel.allowedContentTypes = [.json]
        panel.allowsMultipleSelection = false
        guard panel.runModal() == .OK, let url = panel.url else { return nil }
        let file: DisplayProfileFile
        do {
            file = try DisplayProfileFile.decode(try Data(contentsOf: url))
        } catch let e as DisplayProfileFile.ImportError {
            alert("Could not import the profile", e.message); return nil
        } catch {
            alert("Could not read the file", error.localizedDescription); return nil
        }
        return addImported(file)
    }

    func addImported(_ file: DisplayProfileFile) -> UUID? {
        let wanted = DisplayProfileLibrary.normalize(file.name)
        switch profileLibrary.validate(wanted) {
        case .failure(.duplicate(let id)):
            let alt = profileLibrary.uniqueName(from: wanted)
            let a = NSAlert()
            a.messageText = "A profile named “\(wanted)” already exists"
            a.informativeText = "Replace it with the imported one, or keep both (the imported one becomes “\(alt)”)?"
            a.addButton(withTitle: "Keep Both"); a.addButton(withTitle: "Replace"); a.addButton(withTitle: "Cancel")
            switch a.runModal() {
            case .alertFirstButtonReturn:
                let was = profileLibrary.activeID
                let p = profileLibrary.add(name: alt, look: file.look)
                profileLibrary.activeID = was
                return p.id
            case .alertSecondButtonReturn:
                profileLibrary.update(id: id, look: file.look)
                return id
            default: return nil
            }
        default:
            // Free, empty, too long or reserved: derive a valid free name.
            let was = profileLibrary.activeID
            let p = profileLibrary.add(name: profileLibrary.uniqueName(from: wanted), look: file.look)
            profileLibrary.activeID = was
            return p.id
        }
    }

    static func fileName(for name: String) -> String {
        let bad = CharacterSet(charactersIn: "/:\\").union(.controlCharacters)
        let s = name.components(separatedBy: bad).joined(separator: "-").trimmingCharacters(in: .whitespaces)
        return s.isEmpty ? "Profile" : s
    }

    // MARK: Dialogs

    private func promptName(title: String, message: String, initial: String, button: String) -> String? {
        let a = NSAlert()
        a.messageText = title
        a.informativeText = message
        let field = NSTextField(frame: NSRect(x: 0, y: 0, width: 260, height: 24))
        field.stringValue = initial
        field.placeholderString = "Profile name"
        a.accessoryView = field
        a.addButton(withTitle: button); a.addButton(withTitle: "Cancel")
        a.window.initialFirstResponder = field
        return a.runModal() == .alertFirstButtonReturn ? field.stringValue : nil
    }

    private func confirm(_ title: String, _ text: String, ok: String, destructive: Bool = false) -> Bool {
        let a = NSAlert()
        a.messageText = title; a.informativeText = text
        a.alertStyle = destructive ? .warning : .informational
        a.addButton(withTitle: ok); a.addButton(withTitle: "Cancel")
        return a.runModal() == .alertFirstButtonReturn
    }
}
