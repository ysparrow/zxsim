import Foundation

/// One look per machine: swapping them on a machine switch, and the NES's overscan crop.
extension AppModel {
    /// The live look, as it would be put aside.
    var liveLook: MachineDisplay {
        MachineDisplay(crt: settings, glare: prefs.glare, aspectCorrection: prefs.aspectCorrection,
                       frameBlending: prefs.frameBlending, skin: prefs.skin, activeProfileID: profileLibrary.activeID,
                       cropOverscan: lookMachine == .nes ? cropOverscan : nil)
    }

    /// Puts the live look aside and takes `kind`'s. Nothing is written: both are stored already.
    func swapLook(to kind: MachineKind) {
        guard kind != lookMachine else { return }
        let leaving = liveLook
        var incoming = otherLook
        if let p = forcedPreset { incoming.crt = CRTSettings.make(p, for: kind); incoming.activeProfileID = nil }
        swappingLook = true
        lookMachine = kind
        otherLook = leaving
        prefs.glare = incoming.glare
        prefs.aspectCorrection = incoming.aspectCorrection
        prefs.frameBlending = incoming.frameBlending
        prefs.skin = incoming.skin
        settings = incoming.crt
        profileLibrary.activeID = profileLibrary.profile(id: incoming.activeProfileID)?.id
        swappingLook = false

        renderer?.settings = settings
        renderer?.glare = forcedGlare ?? prefs.glare
        renderer?.aspectCorrection = prefs.aspectCorrection
        renderer?.frameBlending = prefs.frameBlending
        renderer?.skin = Skin.find(prefs.skin)
        settingsPanel?.set(settings)
        onProfilesChanged?()
    }

    func savePrefs() {
        guard !suppressPersist else { return }
        MachineDisplayStore.savePrefs(prefs, live: lookMachine, other: otherLook, cropOverscan: cropOverscan, defaults)
    }

    /// Follows the region of the NES (titles of the presets, default crop).
    func updateRegion() {
        let pal = status.nes.region != .ntsc
        guard pal != nesPALRegion else { return }
        nesPALRegion = pal
        settingsPanel?.set(settings)
        onProfilesChanged?()
    }

    /// Source lines hidden at the top and at the bottom of `machine`'s picture.
    func cropLines(_ machine: MachineKind) -> Int {
        machine == .nes ? MachineDisplay.cropLines(cropOverscan, palRegion: nesPALRegion) : 0
    }

    var cropsOverscan: Bool { cropLines(.nes) > 0 }

    /// Display > Crop Overscan (offered while the NES is active).
    func toggleCropOverscan() {
        guard lookMachine == .nes else { return }
        cropOverscan = !cropsOverscan
        savePrefs()
        updateGeometry()
    }
}
