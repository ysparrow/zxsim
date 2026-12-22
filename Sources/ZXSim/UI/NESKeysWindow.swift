import AppKit
import Carbon.HIToolbox

/// Machine > NES Keys…: click a button, press the key it should have.
@MainActor
final class NESKeysWindow: NSObject, NSWindowDelegate {
    /// The order of the rows, and of "Set All".
    static let order: [NESKeyMap.Button] = [.up, .down, .left, .right, .a, .b, .select, .start]

    let window: NSPanel
    private(set) var map: NESKeyMap
    /// The button that waits for a key.
    private(set) var waiting: NESKeyMap.Button?
    private var settingAll = false
    private let onChange: (NESKeyMap) -> Void
    private var keyButtons: [NESKeyMap.Button: NSButton] = [:]
    private let hint = NSTextField(wrappingLabelWithString: "")
    private static let idleHint = "Click a key to change it. Tab (warp speed), Esc, Caps Lock, Fn and ⌘ cannot be used."

    init(map: NESKeyMap, onChange: @escaping (NESKeyMap) -> Void) {
        self.map = map
        self.onChange = onChange
        let panel = KeyCapturePanel(contentRect: NSRect(x: 0, y: 0, width: 300, height: 380),
                                    styleMask: [.titled, .closable, .utilityWindow], backing: .buffered, defer: false)
        window = panel
        super.init()
        panel.capture = { [weak self] in self?.handle($0) ?? false }
        panel.title = "NES Keys (Player 1)"
        panel.isReleasedWhenClosed = false
        panel.delegate = self

        let rows: [[NSView]] = Self.order.map { b in
            let key = NSButton(title: "", target: self, action: #selector(keyClicked(_:)))
            key.bezelStyle = .rounded
            key.tag = b.rawValue
            key.setAccessibilityLabel("Key for \(b.title)")
            key.widthAnchor.constraint(equalToConstant: 150).isActive = true
            keyButtons[b] = key
            return [NSTextField(labelWithString: b.title), key]
        }
        let grid = NSGridView(views: rows)
        grid.column(at: 0).xPlacement = .trailing
        grid.rowAlignment = .firstBaseline
        grid.rowSpacing = 6; grid.columnSpacing = 10
        hint.font = .systemFont(ofSize: NSFont.smallSystemFontSize)
        hint.textColor = .secondaryLabelColor
        hint.alignment = .center
        let buttons = NSStackView(views: [NSButton(title: "Set All…", target: self, action: #selector(setAll)),
                                          NSButton(title: "Use Defaults", target: self, action: #selector(useDefaults))])
        let stack = NSStackView(views: [grid, hint, buttons])
        stack.orientation = .vertical
        stack.spacing = 14
        stack.edgeInsets = NSEdgeInsets(top: 16, left: 20, bottom: 16, right: 20)
        NSLayoutConstraint.activate([hint.widthAnchor.constraint(equalToConstant: 260),
                                     hint.heightAnchor.constraint(equalToConstant: 44)])
        panel.contentView = stack
        panel.setContentSize(stack.fittingSize)
        panel.center()
        panel.setFrameAutosaveName("ZXSimNESKeys")
        refresh()
    }

    func show() { refresh(); window.makeKeyAndOrderFront(nil) }
    func windowWillClose(_ notification: Notification) { stopWaiting() }
    func windowDidResignKey(_ notification: Notification) { stopWaiting() }

    // MARK: Actions

    @objc private func keyClicked(_ s: NSButton) {
        guard let b = NESKeyMap.Button(rawValue: s.tag) else { return }
        if waiting == b { stopWaiting() } else { settingAll = false; wait(for: b) }
    }
    @objc func setAll() { settingAll = true; wait(for: Self.order[0]) }
    @objc func useDefaults() {
        map = .standard
        onChange(map)
        stopWaiting()
    }

    func wait(for b: NESKeyMap.Button) {
        waiting = b
        refresh("Press the key for \(b.title). Esc cancels.")
    }

    private func stopWaiting() { waiting = nil; settingAll = false; refresh() }

    // MARK: Keys

    /// True if the event was used up here.
    private func handle(_ e: NSEvent) -> Bool {
        guard waiting != nil else { return false }
        let code = Int(e.keyCode)
        switch e.type {
        case .keyDown:
            if e.modifierFlags.contains(.command) { return false }
            if !e.isARepeat { pressed(code) }
            return true
        case .flagsChanged:
            if InputManager.modifierKeys(e).contains(code) { pressed(code) }
            return true
        default: return false
        }
    }

    func pressed(_ code: Int) {
        guard let b = waiting else { return }
        if code == kVK_Escape { stopWaiting(); return }
        guard NESKeyMap.isUsable(code) else {
            NSSound.beep()
            refresh("That key cannot be used. Press another key for \(b.title), or Esc.")
            return
        }
        let swapped = map.assign(code, to: b)
        onChange(map)
        let note = swapped.map { "\($0.title) had that key and now has \(KeyName.of(map.key($0)))." }
        if settingAll, let i = Self.order.firstIndex(of: b), i + 1 < Self.order.count {
            waiting = Self.order[i + 1]
            refresh([note, "Press the key for \(Self.order[i + 1].title). Esc cancels."].compactMap { $0 }.joined(separator: " "))
        } else {
            waiting = nil; settingAll = false
            refresh(note)
        }
    }

    private func refresh(_ text: String? = nil) {
        for (b, v) in keyButtons {
            v.title = waiting == b ? "Press a key…" : KeyName.of(map.key(b))
            v.contentTintColor = waiting == b ? .controlAccentColor : nil
        }
        hint.stringValue = text ?? Self.idleHint
    }
}

/// Sees key events before the buttons in the window do (Space and Return would press them).
private final class KeyCapturePanel: NSPanel {
    var capture: (NSEvent) -> Bool = { _ in false }
    override func sendEvent(_ event: NSEvent) {
        if event.type == .keyDown || event.type == .flagsChanged, capture(event) { return }
        super.sendEvent(event)
    }
}
