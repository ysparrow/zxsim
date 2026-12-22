import XCTest
@testable import ZXSim

/// One look per machine: storage, migration, switching, profiles and the overscan crop.
@MainActor
final class MachineDisplayTests: XCTestCase {
    private func suite() -> UserDefaults {
        let name = "zxsim-looks-\(UUID().uuidString)"
        addTeardownBlock { UserDefaults(suiteName: name)?.removePersistentDomain(forName: name) }
        return UserDefaults(suiteName: name)!
    }

    private func stored<T: Decodable>(_ type: T.Type, _ key: String, _ d: UserDefaults) throws -> T {
        try JSONDecoder().decode(T.self, from: XCTUnwrap(d.data(forKey: key)))
    }

    /// Preferences of the version before the NES had a look of its own.
    private func oldDefaults() -> UserDefaults {
        let d = suite()
        d.set(Data(#"{"preset":"custom","scanlines":0.2,"delayLine":0.1}"#.utf8), forKey: "crt.settings.v1")
        d.set(Data(#"{"windowScale":3,"glare":false,"aspectCorrection":false,"frameBlending":false}"#.utf8), forKey: "app.prefs.v1")
        return d
    }

    func testExistingSettingsStayTheSpectrumsAndTheNESStartsWithItsDefaults() {
        let d = oldDefaults()
        let zx = MachineDisplayStore.load(.spectrum, d)
        XCTAssertEqual(zx.crt.scanlines, 0.2); XCTAssertEqual(zx.crt.delayLine, 0.1)
        XCTAssertFalse(zx.glare); XCTAssertFalse(zx.aspectCorrection); XCTAssertFalse(zx.frameBlending)
        let nes = MachineDisplayStore.load(.nes, d)
        XCTAssertEqual(nes, .nesDefault)
        XCTAssertEqual(nes.crt, CRTSettings.make(.pal, for: .nes))
        XCTAssertTrue(nes.glare && nes.aspectCorrection && nes.frameBlending)
        XCTAssertNil(nes.cropOverscan)
    }

    func testEachMachineKeepsItsLook() throws {
        let d = oldDefaults()
        let m = AppModel(defaults: d)
        let zx = m.liveLook
        m.swapLook(to: .nes)
        XCTAssertEqual(m.settings, CRTSettings.make(.pal, for: .nes))
        XCTAssertTrue(m.prefs.glare)
        XCTAssertEqual(m.prefs.windowScale, 3, "the window scale is shared")
        m.selectBuiltIn(.worn)
        m.prefs.frameBlending = false
        m.prefs.windowScale = 4
        m.toggleCropOverscan()

        // What the files hold: the Spectrum's untouched, the NES's apart.
        XCTAssertEqual(try stored(CRTSettings.self, "crt.settings.v1", d).scanlines, 0.2)
        let prefs = try stored(AppPrefs.self, "app.prefs.v1", d)
        XCTAssertFalse(prefs.glare); XCTAssertFalse(prefs.aspectCorrection); XCTAssertFalse(prefs.frameBlending)
        XCTAssertEqual(prefs.windowScale, 4)
        XCTAssertEqual(try stored(CRTSettings.self, "nes.crt.settings.v1", d).preset, .worn)

        m.swapLook(to: .spectrum)
        XCTAssertEqual(m.liveLook, zx)
        XCTAssertEqual(m.prefs.windowScale, 4)

        let again = AppModel(defaults: d)
        XCTAssertEqual(again.liveLook, zx)
        again.swapLook(to: .nes)
        XCTAssertEqual(again.settings.preset, .worn)
        XCTAssertFalse(again.prefs.frameBlending); XCTAssertTrue(again.prefs.glare)
        XCTAssertEqual(again.cropOverscan, false)
    }

    func testEachMachineHasItsActiveProfileOfASharedLibrary() {
        let d = suite()
        let m = AppModel(defaults: d)
        var look = m.currentLook; look.crt.scanlines = 0.11
        let a = m.profileLibrary.add(name: "For the Spectrum", look: look)
        m.swapLook(to: .nes)
        XCTAssertNil(m.profileLibrary.activeID)
        XCTAssertEqual(m.profileLibrary.profiles.map(\.id), [a.id])
        look.crt.scanlines = 0.22
        let b = m.profileLibrary.add(name: "For the NES", look: look)
        m.swapLook(to: .spectrum)
        XCTAssertEqual(m.profileLibrary.activeID, a.id)

        let again = AppModel(defaults: d)
        XCTAssertEqual(again.profileLibrary.activeID, a.id)
        again.swapLook(to: .nes)
        XCTAssertEqual(again.profileLibrary.activeID, b.id)
        again.swapLook(to: .spectrum)
        again.removeProfile(b.id)                   // the other machine's active profile
        again.swapLook(to: .nes)
        XCTAssertNil(again.profileLibrary.activeID)
    }

    func testProfilesWithAndWithoutDotCrawl() throws {
        let old = #"{"format":"zxsim-display-profile","version":1,"name":"Old","look":{"crt":{"scanlines":0.4}}}"#
        XCTAssertEqual(try DisplayProfileFile.decode(Data(old.utf8)).look.crt.dotCrawl, CRTSettings().dotCrawl)
        var look = DisplayLook(); look.crt.dotCrawl = 3
        let file = DisplayProfileFile(DisplayProfile(name: "N", look: DisplayLook(crt: look.crt, glare: true,
                                                                                aspectCorrection: true, frameBlending: true)))
        let back = try DisplayProfileFile.decode(try file.encoded())
        XCTAssertEqual(back.look.crt.dotCrawl, 1, "clamped")
        XCTAssertTrue(DisplayProfileLibrary.isReserved("ntsc tv"))
    }

    func testCropDefaultsFollowTheRegionUnlessChosen() {
        XCTAssertEqual(MachineDisplay.cropLines(nil, palRegion: false), 8)
        XCTAssertEqual(MachineDisplay.cropLines(nil, palRegion: true), 0)
        XCTAssertEqual(MachineDisplay.cropLines(true, palRegion: true), 8)
        XCTAssertEqual(MachineDisplay.cropLines(false, palRegion: false), 0)
        let m = AppModel(defaults: suite())
        XCTAssertEqual(m.cropLines(.spectrum), 0)
        XCTAssertEqual(m.cropLines(.nes), 8)
        m.toggleCropOverscan()
        XCTAssertEqual(m.cropLines(.nes), 8, "not offered while the Spectrum is shown")
        m.swapLook(to: .nes)
        m.toggleCropOverscan()
        XCTAssertEqual(m.cropLines(.nes), 0)
        XCTAssertEqual(m.contentSize(scale: 1).height, 296, "the Spectrum is still the active machine")
    }

    func testPanelAndTitlesAdaptToTheMachine() {
        let m = AppModel(defaults: suite())
        let panel = SettingsPanel(settings: m.settings, model: m)
        m.settingsPanel = panel
        XCTAssertEqual(panel.signalControls.checkbox, "PAL composite chroma model")
        XCTAssertTrue(panel.signalControls.dotCrawlHidden); XCTAssertFalse(panel.signalControls.paletteHidden)
        XCTAssertTrue(panel.popupTitles.contains("PAL TV"))
        m.swapLook(to: .nes)
        XCTAssertEqual(panel.signalControls.checkbox, "Composite video signal")
        XCTAssertFalse(panel.signalControls.dotCrawlHidden); XCTAssertTrue(panel.signalControls.paletteHidden)
        XCTAssertEqual(panel.selectedPopupTitle, "NTSC TV")
        m.status.nes.region = .pal
        m.updateRegion()
        XCTAssertEqual(panel.selectedPopupTitle, "PAL TV")
    }

    func testForcedPresetAppliesToBothMachines() {
        let m = AppModel(defaults: suite())
        m.suppressPersist = true
        m.forcedPreset = .sharp
        m.swapLook(to: .nes)
        XCTAssertEqual(m.settings, CRTSettings.make(.sharp, for: .nes))
    }
}
