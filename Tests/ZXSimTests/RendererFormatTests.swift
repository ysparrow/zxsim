import AppKit
import MetalKit
import XCTest
@testable import ZXSim

/// Draws into an offscreen MTKView and reads the result back through the snapshot hook.
@MainActor
final class RendererFormatTests: XCTestCase {
    /// Renders the mailbox's newest frame and returns the centre pixel and a corner pixel.
    private func render(_ mailbox: FrameMailbox, preset: Preset, crop: Int = 0) async throws -> (centre: NSColor, corner: NSColor) {
        let path = FileManager.default.temporaryDirectory.appendingPathComponent("zxsim-render-\(UUID().uuidString).png")
        defer { try? FileManager.default.removeItem(at: path) }
        setenv("ZXSIM_SNAPSHOT", path.path, 1); setenv("ZXSIM_SNAPSHOT_AFTER", "0", 1)
        defer { unsetenv("ZXSIM_SNAPSHOT"); unsetenv("ZXSIM_SNAPSHOT_AFTER") }
        let view = MTKView(frame: NSRect(x: 0, y: 0, width: 640, height: 480), device: MTLCreateSystemDefaultDevice())
        guard let r = Renderer(view: view, mailbox: mailbox) else { throw XCTSkip("no Metal device") }
        view.isPaused = true
        XCTAssertTrue(r.crtAvailable, r.shaderStatus)
        r.settings = CRTSettings.make(preset)
        r.cropLines = [.nes: crop]
        let saved = expectation(description: "snapshot")
        r.onSnapshotSaved = { saved.fulfill() }
        view.draw()
        await fulfillment(of: [saved], timeout: 5)
        let rep = try XCTUnwrap(NSBitmapImageRep(data: try Data(contentsOf: path)))
        return (try XCTUnwrap(rep.colorAt(x: rep.pixelsWide / 2, y: rep.pixelsHigh / 2)),
                try XCTUnwrap(rep.colorAt(x: 0, y: 0)))
    }

    func testNESFormatFramesRender() async throws {
        let mailbox = FrameMailbox()
        // Level 2, emphasis bits set: an index above 255, so both bytes and the whole palette matter.
        let pixels = [UInt16](repeating: 0x1E1, count: 256 * 240)
        pixels.withUnsafeBytes { mailbox.publish($0.baseAddress!, format: .nesNTSC, timestamp: 1) }
        for preset in [Preset.raw, .sharp, .pal] {
            let c = try await render(mailbox, preset: preset, crop: preset == .pal ? 8 : 0)
            XCTAssertGreaterThan(c.centre.greenComponent, 0.3, "\(preset): the frame is visible")
        }
    }

    func testSpectrumFramesRender() async throws {
        let mailbox = FrameMailbox()
        let pixels = [UInt8](repeating: 15, count: FrameMailbox.size)         // bright white
        pixels.withUnsafeBufferPointer { mailbox.publish($0.baseAddress!, timestamp: 1) }
        let c = try await render(mailbox, preset: .raw)
        XCTAssertGreaterThan(c.centre.greenComponent, 0.9)
        XCTAssertLessThan(c.corner.greenComponent, 0.1, "outside the picture")
    }
}
