import AppKit
import MetalKit
import XCTest
@testable import ZXSim

/// Skins: the bundled images, the layout, storage with looks and profiles, and drawing.
@MainActor
final class SkinTests: XCTestCase {
    private func suite() -> UserDefaults {
        let name = "zxsim-skins-\(UUID().uuidString)"
        addTeardownBlock { UserDefaults(suiteName: name)?.removePersistentDomain(forName: name) }
        return UserDefaults(suiteName: name)!
    }

    func testEveryBundledSkinMatchesItsImage() throws {
        XCTAssertEqual(Skin.all.count, 10)
        XCTAssertEqual(Set(Skin.all.map(\.id)).count, Skin.all.count)
        XCTAssertEqual(Set(Skin.all.map(\.title)).count, Skin.all.count)
        for s in Skin.all {
            let rep = try XCTUnwrap(NSBitmapImageRep(data: try Data(contentsOf: try XCTUnwrap(s.imageURL, s.id))))
            XCTAssertEqual(Float(rep.pixelsWide), s.width, s.id); XCTAssertEqual(Float(rep.pixelsHigh), s.height, s.id)
            func alpha(_ x: Float, _ y: Float) -> CGFloat { rep.colorAt(x: Int(x), y: Int(y))?.alphaComponent ?? -1 }
            let o = s.opening, cx = o[0] + o[2] / 2, cy = o[1] + o[3] / 2
            XCTAssertEqual(alpha(cx, cy), 0, "\(s.id): the glass is clear")
            // Just outside each side of the opening the frame is solid.
            for (x, y) in [(o[0] - 3, cy), (o[0] + o[2] + 3, cy), (cx, o[1] - 3), (cx, o[1] + o[3] + 3)] {
                XCTAssertEqual(alpha(x, y), 1, "\(s.id) at \(x),\(y)")
            }
        }
    }

    func testLayoutFitsThePictureIntoTheGlass() throws {
        for s in Skin.all {
            let picture = SIMD2<Float>(742, 592)
            let size = s.frameSize(picture: picture)
            let l = s.layout(in: size)
            XCTAssertEqual(l.frame.z, size.x, accuracy: 0.1); XCTAssertEqual(l.frame.w, size.y, accuracy: 0.1)
            XCTAssertGreaterThanOrEqual(l.glass.z, picture.x - 0.1); XCTAssertGreaterThanOrEqual(l.glass.w, picture.y - 0.1)
            XCTAssertLessThan(min(l.glass.z - picture.x, l.glass.w - picture.y), 0.1, "it touches two sides")
            let wide = s.layout(in: SIMD2(4000, 1000)).frame
            XCTAssertEqual(wide.w, 1000, accuracy: 0.1); XCTAssertEqual(wide.x, (4000 - wide.z) / 2, accuracy: 0.1)
        }
    }

    func testProfilesStoreTheSkin() throws {
        let m = AppModel(defaults: suite())
        m.prefs.skin = "vga-monitor"
        let a = m.profileLibrary.add(name: "Desk", look: m.currentLook)
        XCTAssertFalse(m.activeProfileIsModified)
        m.prefs.skin = "walnut-console"
        XCTAssertTrue(m.activeProfileIsModified)
        m.revertActiveProfile()
        XCTAssertEqual(m.prefs.skin, "vga-monitor")
        m.prefs.skin = nil
        XCTAssertTrue(m.activeProfileIsModified)
        m.selectProfile(a.id)
        XCTAssertEqual(m.prefs.skin, "vga-monitor")
        m.selectBuiltIn(.worn)
        XCTAssertEqual(m.prefs.skin, "vga-monitor", "presets leave the display options alone")

        let file = try DisplayProfileFile.decode(try DisplayProfileFile(a).encoded())
        XCTAssertEqual(file.look.skin, "vga-monitor")
        // A profile without a skin removes the frame; so does one of a future version, which keeps its id.
        let old = try DisplayProfileFile.decode(Data(#"{"format":"zxsim-display-profile","look":{"glare":true}}"#.utf8))
        XCTAssertNil(old.look.skin)
        let new = try DisplayProfileFile.decode(Data(#"{"format":"zxsim-display-profile","look":{"skin":"hologram"}}"#.utf8))
        XCTAssertEqual(new.look.skin, "hologram"); XCTAssertNil(Skin.find(new.look.skin))
        let bad = try DisplayProfileFile.decode(Data(#"{"format":"zxsim-display-profile","look":{"skin":7}}"#.utf8))
        XCTAssertNil(bad.look.skin)
    }

    func testEachMachineRemembersItsSkin() {
        let d = suite()
        let m = AppModel(defaults: d)
        m.prefs.skin = "rgb-monitor"
        m.swapLook(to: .nes)
        XCTAssertNil(m.prefs.skin)
        m.prefs.skin = "silver-flat"
        let again = AppModel(defaults: d)
        XCTAssertEqual(again.prefs.skin, "rgb-monitor")
        again.swapLook(to: .nes)
        XCTAssertEqual(again.prefs.skin, "silver-flat")
        again.prefs.skin = nil
        XCTAssertNil(MachineDisplayStore.load(.nes, d).skin)
        XCTAssertEqual(MachineDisplayStore.load(.spectrum, d).skin, "rgb-monitor")
    }

    func testWindowSizeAndPanelFollowTheSkin() throws {
        let m = AppModel(defaults: suite())
        let panel = SettingsPanel(settings: m.settings, model: m)
        m.settingsPanel = panel
        XCTAssertEqual(panel.skinTitles.all, ["None"] + Skin.all.map(\.title))
        XCTAssertEqual(panel.skinTitles.selected, "None")
        let plain = m.contentSize(scale: 2)
        let skin = try XCTUnwrap(Skin.find("broadcast-monitor"))
        m.prefs.skin = skin.id
        XCTAssertEqual(panel.skinTitles.selected, skin.title)
        let framed = m.contentSize(scale: 2)
        XCTAssertEqual(framed.width / framed.height, CGFloat(skin.width / skin.height), accuracy: 0.01)
        XCTAssertGreaterThan(framed.width, plain.width); XCTAssertGreaterThan(framed.height, plain.height)
        m.prefs.skin = "hologram"
        XCTAssertEqual(m.contentSize(scale: 2), plain)
        XCTAssertEqual(panel.skinTitles.selected, "None")
    }

    func testTheRendererDrawsPictureAndFrame() async throws {
        let mailbox = FrameMailbox()
        let pixels = [UInt8](repeating: 15, count: FrameMailbox.size)         // bright white
        pixels.withUnsafeBufferPointer { mailbox.publish($0.baseAddress!, timestamp: 1) }
        let skin = try XCTUnwrap(Skin.find("orange-portable"))
        for preset in [Preset.raw, .pal] {
            let path = FileManager.default.temporaryDirectory.appendingPathComponent("zxsim-skin-\(UUID().uuidString).png")
            defer { try? FileManager.default.removeItem(at: path) }
            setenv("ZXSIM_SNAPSHOT", path.path, 1); setenv("ZXSIM_SNAPSHOT_AFTER", "0", 1)
            defer { unsetenv("ZXSIM_SNAPSHOT"); unsetenv("ZXSIM_SNAPSHOT_AFTER") }
            let view = MTKView(frame: NSRect(x: 0, y: 0, width: 1024, height: 685), device: MTLCreateSystemDefaultDevice())
            guard let r = Renderer(view: view, mailbox: mailbox) else { throw XCTSkip("no Metal device") }
            view.isPaused = true
            r.settings = CRTSettings.make(preset)
            r.skin = skin
            let saved = expectation(description: "snapshot")
            r.onSnapshotSaved = { saved.fulfill() }
            view.draw()
            await fulfillment(of: [saved], timeout: 10)
            let rep = try XCTUnwrap(NSBitmapImageRep(data: try Data(contentsOf: path)))
            let l = skin.layout(in: SIMD2(Float(rep.pixelsWide), Float(rep.pixelsHigh)))
            func at(_ x: Float, _ y: Float) throws -> NSColor { try XCTUnwrap(rep.colorAt(x: Int(x), y: Int(y))) }
            XCTAssertGreaterThan(try at(l.glass.x + l.glass.z / 2, l.glass.y + l.glass.w / 2).greenComponent, 0.3, "\(preset): picture")
            let shell = try at(l.frame.x + l.frame.z / 2, l.frame.y + l.frame.w * 0.02)
            XCTAssertGreaterThan(shell.redComponent, 0.6, "\(preset): orange, right way up"); XCTAssertLessThan(shell.blueComponent, 0.4)
            XCTAssertLessThan(try at(0, 0).redComponent, 0.05, "\(preset): outside the rounded corner")
        }
    }
}
