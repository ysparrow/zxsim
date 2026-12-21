import XCTest
import AppKit
@testable import ZXSim

final class DisplayProfileTests: XCTestCase {
    private func look(_ tweak: (inout CRTSettings) -> Void = { _ in }, glare: Bool = true, aspect: Bool = true, blend: Bool = true) -> DisplayLook {
        var c = CRTSettings.make(.worn)
        tweak(&c)
        return DisplayLook(crt: c, glare: glare, aspectCorrection: aspect, frameBlending: blend)
    }

    private func suite() -> UserDefaults {
        let name = "ZXSimTests.profiles.\(UUID().uuidString)"
        let d = UserDefaults(suiteName: name)!
        addTeardownBlock {
            UserDefaults(suiteName: name)?.removePersistentDomain(forName: name)
            let plist = FileManager.default.homeDirectoryForCurrentUser.appendingPathComponent("Library/Preferences/\(name).plist")
            try? FileManager.default.removeItem(at: plist)
        }
        return d
    }

    // MARK: Encoding / decoding

    func testProfileRoundTrip() throws {
        let p = DisplayProfile(name: "My TV", look: look({ $0.scanlines = 0.5; $0.maskType = .shadow }, glare: false, aspect: false, blend: false))
        let d = try JSONEncoder().encode(p)
        let q = try JSONDecoder().decode(DisplayProfile.self, from: d)
        XCTAssertEqual(p, q)
        XCTAssertFalse(q.look.glare); XCTAssertFalse(q.look.aspectCorrection); XCTAssertFalse(q.look.frameBlending)
        XCTAssertEqual(q.look.crt.maskType, .shadow)
    }

    func testLookAlwaysCarriesCustomPreset() {
        XCTAssertEqual(look().crt.preset, .custom)
        XCTAssertEqual(DisplayLook().crt.preset, .custom)
    }

    func testDecodingJSONWithMissingFields() throws {
        // Only a name and one CRT value: everything else takes its default.
        let json = #"{"name":"Old","look":{"crt":{"scanlines":0.4}}}"#.data(using: .utf8)!
        let p = try JSONDecoder().decode(DisplayProfile.self, from: json)
        XCTAssertEqual(p.name, "Old")
        XCTAssertEqual(p.look.crt.scanlines, 0.4)
        XCTAssertEqual(p.look.crt.crtGamma, CRTSettings().crtGamma)
        XCTAssertEqual(p.look.crt.maskType, CRTSettings().maskType)
        XCTAssertTrue(p.look.glare); XCTAssertTrue(p.look.aspectCorrection); XCTAssertTrue(p.look.frameBlending)
    }

    func testDecodingEmptyObjectsAndUnknownFields() throws {
        let p = try JSONDecoder().decode(DisplayProfile.self, from: Data("{}".utf8))
        XCTAssertEqual(p.name, "Profile")
        XCTAssertTrue(p.look.matches(DisplayLook()))
        let q = try JSONDecoder().decode(DisplayLook.self, from: Data(#"{"glare":false,"futureField":{"a":1},"crt":{"someNewKnob":3}}"#.utf8))
        XCTAssertFalse(q.glare)
    }

    func testDecodingUnreadableValuesFallsBackToDefaults() throws {
        // An unknown enum value and a wrong type must not fail the whole profile.
        let json = #"{"name":"X","look":{"glare":"yes","crt":{"maskType":99,"palette":"?","bloom":0.5}}}"#
        let p = try JSONDecoder().decode(DisplayProfile.self, from: Data(json.utf8))
        XCTAssertEqual(p.look.crt.bloom, 0.5)
        XCTAssertEqual(p.look.crt.maskType, CRTSettings().maskType)
        XCTAssertTrue(p.look.glare)
    }

    func testOutOfRangeValuesAreClamped() throws {
        let json = #"{"look":{"crt":{"scanlines":5,"crtGamma":-3,"brightness":1e30}}}"#
        let c = try JSONDecoder().decode(DisplayProfile.self, from: Data(json.utf8)).look.crt
        XCTAssertEqual(c.scanlines, 1)
        XCTAssertEqual(c.crtGamma, 1.6)
        XCTAssertEqual(c.brightness, 1.8)
        var n = CRTSettings(); n.bloom = .nan
        XCTAssertEqual(n.sanitized().bloom, CRTSettings().bloom)
    }

    func testBuiltInPresetsAreWithinSliderRanges() {
        for p in Preset.allCases { XCTAssertEqual(CRTSettings.make(p).sanitized(), CRTSettings.make(p), "\(p)") }
    }

    func testCRTSettingsLegacyJSONStillDecodes() throws {
        // Settings saved before tolerant decoding existed are plain synthesized JSON.
        let s = CRTSettings.make(.sharp)
        XCTAssertEqual(try JSONDecoder().decode(CRTSettings.self, from: JSONEncoder().encode(s)), s)
        let partial = try JSONDecoder().decode(CRTSettings.self, from: Data(#"{"preset":"pal"}"#.utf8))
        XCTAssertEqual(partial, CRTSettings())
    }

    // MARK: Export format

    func testExportFileRoundTrip() throws {
        let p = DisplayProfile(name: "Shared", look: look(glare: false))
        let data = try DisplayProfileFile(p).encoded()
        let f = try DisplayProfileFile.decode(data)
        XCTAssertEqual(f.name, "Shared")
        XCTAssertTrue(f.look.matches(p.look))
        let text = String(decoding: data, as: UTF8.self)
        XCTAssertTrue(text.contains("zxsim-display-profile"))
        XCTAssertFalse(text.contains(p.id.uuidString), "the id is local and must not be exported")
    }

    func testImportRejectsOtherFiles() {
        XCTAssertThrowsError(try DisplayProfileFile.decode(Data("not json".utf8)))
        XCTAssertThrowsError(try DisplayProfileFile.decode(Data(#"{"name":"x"}"#.utf8))) { e in
            XCTAssertEqual(e as? DisplayProfileFile.ImportError, .notAProfile)
        }
        let newer = #"{"format":"zxsim-display-profile","version":99,"name":"x"}"#
        XCTAssertThrowsError(try DisplayProfileFile.decode(Data(newer.utf8))) { e in
            XCTAssertEqual(e as? DisplayProfileFile.ImportError, .newerVersion(99))
        }
        XCTAssertNoThrow(try DisplayProfileFile.decode(Data(#"{"format":"zxsim-display-profile","name":"ok"}"#.utf8)))
    }

    // MARK: Names

    func testNameValidation() {
        var lib = DisplayProfileLibrary()
        XCTAssertEqual(lib.validate(""), .failure(.empty))
        XCTAssertEqual(lib.validate("  \n\t "), .failure(.empty))
        XCTAssertEqual(lib.validate("  My TV \n"), .success("My TV"))
        XCTAssertEqual(lib.validate(String(repeating: "a", count: 61)), .failure(.tooLong))
        XCTAssertEqual(lib.validate(String(repeating: "a", count: 60)), .success(String(repeating: "a", count: 60)))
        XCTAssertEqual(lib.validate("pal tv"), .failure(.reserved))
        XCTAssertEqual(lib.validate("Custom"), .failure(.reserved))
        let p = lib.add(name: "My TV", look: look())
        XCTAssertEqual(lib.validate("my tv"), .failure(.duplicate(p.id)))
        XCTAssertEqual(lib.validate(" My TV "), .failure(.duplicate(p.id)))
        XCTAssertEqual(lib.validate("My TV", excluding: p.id), .success("My TV"), "a profile may keep its own name when renamed")
    }

    func testUniqueName() {
        var lib = DisplayProfileLibrary()
        XCTAssertEqual(lib.uniqueName(from: "  Foo "), "Foo")
        XCTAssertEqual(lib.uniqueName(from: ""), "Profile")
        XCTAssertEqual(lib.uniqueName(from: "PAL TV"), "PAL TV 2", "built-in names are reserved")
        lib.add(name: "Foo", look: look())
        lib.add(name: "Foo 2", look: look())
        XCTAssertEqual(lib.uniqueName(from: "foo"), "foo 3")
        let long = String(repeating: "x", count: 60)
        lib.add(name: long, look: look())
        let u = lib.uniqueName(from: long)
        XCTAssertLessThanOrEqual(u.count, 60)
        XCTAssertEqual(lib.validate(u), .success(u))
    }

    // MARK: Library operations

    func testAddRenameUpdateDelete() {
        var lib = DisplayProfileLibrary()
        let a = lib.add(name: "A", look: look())
        XCTAssertEqual(lib.activeID, a.id, "a new profile becomes active")
        let b = lib.add(name: "B", look: look({ $0.bloom = 0.9 }))
        XCTAssertEqual(lib.profiles.map(\.name), ["A", "B"])
        lib.rename(id: a.id, to: "A2")
        XCTAssertEqual(lib.profile(id: a.id)?.name, "A2")
        lib.update(id: a.id, look: look({ $0.noise = 0.7 }))
        XCTAssertEqual(lib.profile(id: a.id)?.look.crt.noise, 0.7)
        lib.delete(id: a.id)                       // not active (b is): active stays
        XCTAssertEqual(lib.activeID, b.id)
        XCTAssertEqual(lib.profiles.map(\.name), ["B"])
    }

    func testDeleteActiveClearsActive() {
        var lib = DisplayProfileLibrary()
        let a = lib.add(name: "A", look: look())
        let b = lib.add(name: "B", look: look())
        lib.activeID = a.id
        lib.delete(id: b.id)
        XCTAssertEqual(lib.activeID, a.id)
        lib.delete(id: a.id)
        XCTAssertNil(lib.activeID)
        XCTAssertTrue(lib.profiles.isEmpty)
    }

    func testActiveIDMustExist() {
        XCTAssertNil(DisplayProfileLibrary(profiles: [], activeID: UUID()).activeID)
    }

    // MARK: Modified state

    func testModifiedState() {
        var lib = DisplayProfileLibrary()
        let base = look()
        XCTAssertFalse(lib.isModified(current: base), "no active profile -> never modified")
        let p = lib.add(name: "My TV", look: base)
        XCTAssertFalse(lib.isModified(current: base))
        XCTAssertEqual(lib.title(of: p, current: base), "My TV")

        var changed = base; changed.crt.scanlines += 0.1
        XCTAssertTrue(lib.isModified(current: changed))
        XCTAssertEqual(lib.title(of: p, current: changed), "My TV (modified)")

        // Display options count too.
        var g = base; g.glare.toggle()
        XCTAssertTrue(lib.isModified(current: g))
        var a = base; a.aspectCorrection.toggle()
        XCTAssertTrue(lib.isModified(current: a))
        var f = base; f.frameBlending.toggle()
        XCTAssertTrue(lib.isModified(current: f))

        // The preset label does not matter; a change that is undone is no longer a modification.
        var relabelled = base; relabelled.crt.preset = .pal
        XCTAssertFalse(lib.isModified(current: relabelled))
        var back = changed; back.crt.scanlines = base.crt.scanlines
        XCTAssertFalse(lib.isModified(current: back))

        // Inactive profiles are never shown as modified.
        let other = lib.add(name: "Other", look: look({ $0.bloom = 0.9 }))
        XCTAssertEqual(lib.title(of: p, current: changed), "My TV")
        XCTAssertEqual(lib.title(of: other, current: other.look), "Other")

        // Updating the profile from the current settings clears the modified state.
        lib.activeID = p.id
        lib.update(id: p.id, look: changed)
        XCTAssertFalse(lib.isModified(current: changed))
    }

    // MARK: Persistence

    func testStoreRoundTripAndActive() {
        let d = suite()
        XCTAssertTrue(DisplayProfileStore.load(d).profiles.isEmpty)
        var lib = DisplayProfileLibrary()
        lib.add(name: "A", look: look())
        let b = lib.add(name: "B", look: look({ $0.vignette = 0.9 }, glare: false))
        DisplayProfileStore.save(lib, d)
        let loaded = DisplayProfileStore.load(d)
        XCTAssertEqual(loaded, lib)
        XCTAssertEqual(loaded.activeID, b.id)

        lib.delete(id: b.id)
        DisplayProfileStore.save(lib, d)
        XCTAssertNil(DisplayProfileStore.load(d).activeID)
        XCTAssertNil(d.string(forKey: DisplayProfileStore.activeKey))
    }

    func testStoreSkipsUnreadableEntries() {
        let d = suite()
        let id = UUID()
        let json = #"[7, {"id":"\#(id.uuidString)","name":"Good","look":{}}, "junk", {"name":"No id"}]"#
        d.set(Data(json.utf8), forKey: DisplayProfileStore.profilesKey)
        d.set(id.uuidString, forKey: DisplayProfileStore.activeKey)
        let lib = DisplayProfileStore.load(d)
        XCTAssertEqual(lib.profiles.map(\.name), ["Good", "No id"])
        XCTAssertEqual(lib.activeID, id)
    }

    func testStoreIgnoresGarbageAndStaleActive() {
        let d = suite()
        d.set(Data("not json".utf8), forKey: DisplayProfileStore.profilesKey)
        d.set(UUID().uuidString, forKey: DisplayProfileStore.activeKey)
        let lib = DisplayProfileStore.load(d)
        XCTAssertTrue(lib.profiles.isEmpty); XCTAssertNil(lib.activeID)
    }

    @MainActor
    func testFileNameSanitising() {
        XCTAssertEqual(AppModel.fileName(for: "My/TV: v2"), "My-TV- v2")
        XCTAssertEqual(AppModel.fileName(for: "  "), "Profile")
    }
}

/// Wiring between AppModel, the profile library and the Display Settings window (no emulator or renderer).
/// Note: AppModel persists to the test process's own UserDefaults domain, which is cleaned up here.
@MainActor
final class DisplayProfileModelTests: XCTestCase {
    private let keys = ["crt.settings.v1", "app.prefs.v1", DisplayProfileStore.profilesKey, DisplayProfileStore.activeKey]

    private func clean() { keys.forEach { UserDefaults.standard.removeObject(forKey: $0) } }
    override func setUp() async throws { await MainActor.run { clean() } }
    override func tearDown() async throws { await MainActor.run { clean() } }

    private func makeModel() -> (AppModel, SettingsPanel) {
        _ = NSApplication.shared
        let m = AppModel()
        let panel = SettingsPanel(settings: m.settings, model: m)
        m.settingsPanel = panel
        return (m, panel)
    }

    private func look(_ m: AppModel) -> DisplayLook { m.currentLook }

    func testSelectingAProfileAppliesSettingsAndDisplayOptions() {
        let (m, _) = makeModel()
        var l = DisplayLook()
        l.crt = CRTSettings.make(.worn); l.glare = false; l.aspectCorrection = false; l.frameBlending = false
        let p = m.profileLibrary.add(name: "Test", look: DisplayLook(crt: l.crt, glare: false, aspectCorrection: false, frameBlending: false))
        m.selectBuiltIn(.raw)
        XCTAssertNil(m.profileLibrary.activeID)

        m.selectProfile(p.id)
        XCTAssertEqual(m.profileLibrary.activeID, p.id)
        XCTAssertTrue(m.settings.sameLook(as: CRTSettings.make(.worn)))
        XCTAssertFalse(m.prefs.glare); XCTAssertFalse(m.prefs.aspectCorrection); XCTAssertFalse(m.prefs.frameBlending)
        XCTAssertFalse(m.activeProfileIsModified)
    }

    func testModifiedRevertUpdateAndBuiltIns() {
        let (m, panel) = makeModel()
        m.selectBuiltIn(.sharp)
        m.profileLibrary.add(name: "Mine", look: m.currentLook)
        XCTAssertFalse(m.activeProfileIsModified)

        m.prefs.glare.toggle()                                   // a display option counts
        XCTAssertTrue(m.activeProfileIsModified)
        XCTAssertTrue(popupTitles(panel).contains("Mine (modified)"))

        m.revertActiveProfile()
        XCTAssertFalse(m.activeProfileIsModified)
        XCTAssertTrue(popupTitles(panel).contains("Mine"))

        var s = m.settings; s.bloom = 0.77; s.preset = .custom; m.settings = s   // a "slider" change
        XCTAssertTrue(m.activeProfileIsModified)
        m.updateActiveProfile()
        XCTAssertFalse(m.activeProfileIsModified)
        XCTAssertEqual(m.profileLibrary.activeProfile?.look.crt.bloom, 0.77)

        m.selectBuiltIn(.pal)                                    // built-ins are read-only and detach the profile
        XCTAssertNil(m.profileLibrary.activeID)
        XCTAssertEqual(m.profileLibrary.activeProfile, nil)
        XCTAssertEqual(m.profileLibrary.profiles.count, 1)
        XCTAssertEqual(m.settings, CRTSettings.make(.pal))
    }

    func testPersistenceAcrossModels() {
        let (m, _) = makeModel()
        m.selectBuiltIn(.worn)
        let p = m.profileLibrary.add(name: "Persisted", look: m.currentLook)
        XCTAssertEqual(m.profileLibrary.activeID, p.id)
        let (m2, _) = makeModel()                                 // "next launch"
        XCTAssertEqual(m2.profileLibrary.profiles.map(\.name), ["Persisted"])
        XCTAssertEqual(m2.profileLibrary.activeID, p.id)
        XCTAssertFalse(m2.activeProfileIsModified, "settings and prefs are restored too")
    }

    func testPopupListsBuiltInsProfilesAndCustom() {
        let (m, panel) = makeModel()
        m.profileLibrary.add(name: "Zed", look: m.currentLook)
        XCTAssertEqual(popupTitles(panel), ["Raw pixels", "Sharp RGB monitor", "PAL TV", "Worn TV", "Zed", "Custom"])
        XCTAssertEqual(panel.selectedPopupTitle, "Zed")
        m.selectBuiltIn(.worn)
        XCTAssertEqual(panel.selectedPopupTitle, "Worn TV")
        m.deleteProfileForTest()
        XCTAssertEqual(popupTitles(panel), ["Raw pixels", "Sharp RGB monitor", "PAL TV", "Worn TV", "Custom"])
    }

    private func popupTitles(_ p: SettingsPanel) -> [String] { p.popupTitles }
}

extension AppModel {
    fileprivate func deleteProfileForTest() { if let p = profileLibrary.profiles.first { profileLibrary.delete(id: p.id) } }
}
