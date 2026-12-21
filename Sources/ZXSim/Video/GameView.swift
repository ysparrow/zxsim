import AppKit
import MetalKit

/// The emulator screen: an MTKView that also takes keyboard input and file drops.
@MainActor
final class GameView: MTKView {
    var input: InputManager?
    var onOpenURLs: (([URL]) -> Void)?
    private let overlay = NSTextField(labelWithString: "")

    override init(frame frameRect: NSRect, device: MTLDevice?) {
        super.init(frame: frameRect, device: device)
        registerForDraggedTypes([.fileURL])
        overlay.font = .monospacedSystemFont(ofSize: 11, weight: .medium)
        overlay.textColor = .white
        overlay.backgroundColor = NSColor.black.withAlphaComponent(0.55)
        overlay.drawsBackground = true
        overlay.isBordered = false
        overlay.translatesAutoresizingMaskIntoConstraints = false
        addSubview(overlay)
        NSLayoutConstraint.activate([
            overlay.leadingAnchor.constraint(equalTo: leadingAnchor, constant: 6),
            overlay.topAnchor.constraint(equalTo: topAnchor, constant: 6),
        ])
    }
    required init(coder: NSCoder) { fatalError() }

    func setOverlay(_ text: String, visible: Bool) {
        overlay.isHidden = !visible
        overlay.stringValue = " " + text + " "
    }

    override var acceptsFirstResponder: Bool { true }
    override func acceptsFirstMouse(for event: NSEvent?) -> Bool { true }
    override func mouseDown(with event: NSEvent) { window?.makeFirstResponder(self) }
    override func keyDown(with event: NSEvent) { input?.keyDown(event) }
    override func keyUp(with event: NSEvent) { input?.keyUp(event) }
    override func flagsChanged(with event: NSEvent) { input?.flagsChanged(event) }
    override func resignFirstResponder() -> Bool { input?.releaseAll(); return super.resignFirstResponder() }
    override func performKeyEquivalent(with event: NSEvent) -> Bool {
        // Command shortcuts go to the menu; everything else is the Spectrum's.
        if event.modifierFlags.contains(.command) { return super.performKeyEquivalent(with: event) }
        return false
    }

    override func viewDidMoveToWindow() {
        super.viewDidMoveToWindow()
        if let s = window?.screen { preferredFramesPerSecond = max(60, s.maximumFramesPerSecond) }
    }

    // MARK: drag & drop
    override func draggingEntered(_ sender: any NSDraggingInfo) -> NSDragOperation { .copy }
    override func performDragOperation(_ sender: any NSDraggingInfo) -> Bool {
        let urls = sender.draggingPasteboard.readObjects(forClasses: [NSURL.self], options: [.urlReadingFileURLsOnly: true]) as? [URL] ?? []
        guard !urls.isEmpty else { return false }
        onOpenURLs?(urls)
        return true
    }
}
