import AppKit
import Carbon.HIToolbox

/// Machine > NES Controls…: click a field, press the key or gamepad button it should have.
@MainActor
final class NESControlsWindow: NSObject, NSWindowDelegate {
    enum Device: Int, CaseIterable { case keyboard, gamepad }
    struct Field: Hashable {
        var device: Device
        var slot: NESControls.Slot
    }
    /// The order of the rows, and of "Set All".
    static let order: [NESButton] = [.up, .down, .left, .right, .a, .b, .select, .start]

    let window: NSPanel
    private(set) var controls: NESControls
    /// The field that waits for a key or button.
    private(set) var waiting: Field?
    private var settingAll = false
    private var pads: [PadButtons] = []
    private var padNames: [String] = []
    private let onChange: (NESControls) -> Void
    private var fields: [Field: NSButton] = [:]
    private let hint = NSTextField(wrappingLabelWithString: "")
    private let connected = NSTextField(wrappingLabelWithString: "")
    private static let idleHint = "Click a field to change it. Tab (warp speed), Esc, Caps Lock, Fn and ⌘ cannot be used as keys."
    private static let columns: [(player: Int, device: Device)] = [(0, .keyboard), (0, .gamepad), (1, .keyboard), (1, .gamepad)]

    init(controls: NESControls, onChange: @escaping (NESControls) -> Void) {
        self.controls = controls
        self.onChange = onChange
        let panel = KeyCapturePanel(contentRect: NSRect(x: 0, y: 0, width: 660, height: 420),
                                    styleMask: [.titled, .closable, .utilityWindow], backing: .buffered, defer: false)
        window = panel
        super.init()
        panel.capture = { [weak self] in self?.handle($0) ?? false }
        panel.title = "NES Controls"
        panel.isReleasedWhenClosed = false
        panel.delegate = self

        func label(_ s: String, bold: Bool = false) -> NSTextField {
            let t = NSTextField(labelWithString: s)
            if bold { t.font = .boldSystemFont(ofSize: NSFont.systemFontSize) }
            return t
        }
        let empty = NSGridCell.emptyContentView
        var rows: [[NSView]] = [
            [empty, label("Player 1", bold: true), empty, label("Player 2", bold: true), empty],
            [empty] + Self.columns.map { label($0.device == .keyboard ? "Keyboard" : "Gamepad") },
        ]
        for b in Self.order {
            rows.append([label(b.title)] + Self.columns.map { c in
                let f = Field(device: c.device, slot: .init(c.player, b))
                let v = NSButton(title: "", target: self, action: #selector(fieldClicked(_:)))
                v.bezelStyle = .rounded
                v.widthAnchor.constraint(equalToConstant: 132).isActive = true
                v.setAccessibilityLabel("Player \(c.player + 1) \(c.device == .keyboard ? "key" : "gamepad button") for \(b.title)")
                fields[f] = v
                return v
            })
        }
        rows.append([empty] + Self.columns.enumerated().map { i, _ in
            let v = NSButton(title: "Set All…", target: self, action: #selector(setAllClicked(_:)))
            v.tag = i
            return v
        })
        let grid = NSGridView(views: rows)
        for i in 1...4 { grid.column(at: i).xPlacement = .center }
        grid.column(at: 0).xPlacement = .trailing
        grid.column(at: 3).leadingPadding = 14
        grid.mergeCells(inHorizontalRange: NSRange(location: 1, length: 2), verticalRange: NSRange(location: 0, length: 1))
        grid.mergeCells(inHorizontalRange: NSRange(location: 3, length: 2), verticalRange: NSRange(location: 0, length: 1))
        grid.row(at: 10).topPadding = 6
        grid.rowAlignment = .firstBaseline
        grid.rowSpacing = 6; grid.columnSpacing = 8
        for t in [hint, connected] {
            t.font = .systemFont(ofSize: NSFont.smallSystemFontSize)
            t.textColor = .secondaryLabelColor
            t.alignment = .center
            t.widthAnchor.constraint(equalToConstant: 600).isActive = true
        }
        hint.heightAnchor.constraint(equalToConstant: 30).isActive = true
        let stack = NSStackView(views: [grid, hint, connected, NSButton(title: "Use Defaults", target: self, action: #selector(useDefaults))])
        stack.orientation = .vertical
        stack.spacing = 12
        stack.edgeInsets = NSEdgeInsets(top: 16, left: 20, bottom: 16, right: 20)
        panel.contentView = stack
        setGamepads([], swapped: false)
        refresh()
        panel.setContentSize(stack.fittingSize)
        panel.center()
        panel.setFrameAutosaveName("ZXSimNESControls")
    }

    func show() { refresh(); window.makeKeyAndOrderFront(nil) }
    func windowWillClose(_ notification: Notification) { stopWaiting() }
    func windowDidResignKey(_ notification: Notification) { stopWaiting() }

    /// Shows which gamepad plays for whom.
    func setGamepads(_ names: [String], swapped: Bool) {
        padNames = names
        let s = names.enumerated().map { i, n in
            "\(n): " + (NESInput.player(ofPad: i, swapped: swapped).map { "player \($0 + 1)" } ?? "not used")
        }
        connected.stringValue = names.isEmpty ? "No gamepad is connected."
            : "Gamepads — " + s.joined(separator: ";  ") + ".  Machine → Swap Controllers exchanges them."
    }

    // MARK: Actions

    @objc private func fieldClicked(_ s: NSButton) {
        guard let f = fields.first(where: { $0.value === s })?.key else { return }
        if waiting == f { stopWaiting() } else { settingAll = false; wait(for: f) }
    }
    @objc private func setAllClicked(_ s: NSButton) { setAll(player: Self.columns[s.tag].player, Self.columns[s.tag].device) }
    func setAll(player: Int, _ device: Device) {
        settingAll = true
        wait(for: Field(device: device, slot: .init(player, Self.order[0])))
    }
    @objc func useDefaults() {
        controls = .standard
        onChange(controls)
        stopWaiting()
    }

    func wait(for f: Field, note: String? = nil) {
        waiting = f
        let what = f.device == .keyboard ? "key" : "gamepad button"
        let missing = f.device == .gamepad && padNames.isEmpty ? "No gamepad is connected yet." : nil
        refresh([note, missing, "Press the \(what) for player \(f.slot.player + 1) \(f.slot.button.title). Esc cancels."]
            .compactMap { $0 }.joined(separator: " "))
    }

    private func stopWaiting() { waiting = nil; settingAll = false; refresh() }

    // MARK: Keys and gamepads

    /// True if the event was used up here.
    private func handle(_ e: NSEvent) -> Bool {
        guard waiting != nil else { return false }
        let code = Int(e.keyCode)
        switch e.type {
        case .keyDown:
            if e.modifierFlags.contains(.command) { return false }
            if !e.isARepeat { pressed(key: code) }
            return true
        case .flagsChanged:
            if InputManager.modifierKeys(e).contains(code) { pressed(key: code) }
            return true
        default: return false
        }
    }

    private func pressed(key code: Int) {
        guard let f = waiting else { return }
        if code == kVK_Escape { stopWaiting(); return }
        guard f.device == .keyboard else { return }
        guard NESControls.isUsable(code) else {
            NSSound.beep()
            wait(for: f, note: "That key cannot be used.")
            return
        }
        assigned(f, tookFrom: controls.assign(key: code, to: f.slot))
    }

    /// The state of all gamepads. True while a gamepad button is being chosen; any gamepad will do.
    func padsChanged(_ new: [PadButtons]) -> Bool {
        let old = pads
        pads = new
        guard let f = waiting, f.device == .gamepad else { return false }
        for (i, p) in new.enumerated() {
            let fresh = p.subtracting(i < old.count ? old[i] : [])
            if let b = PadButtons.named.first(where: { fresh.contains($0.button) })?.button {
                assigned(f, tookFrom: controls.assign(pad: b, to: f.slot))
                break
            }
        }
        return true
    }

    private func assigned(_ f: Field, tookFrom other: NESControls.Slot?) {
        onChange(controls)
        let note = other.map { o -> String in
            let now = title(Field(device: f.device, slot: o))
            return "Player \(o.player + 1) \(o.button.title) had that and now has \(now == "—" ? "none" : now)."
        }
        if settingAll, let i = Self.order.firstIndex(of: f.slot.button), i + 1 < Self.order.count {
            wait(for: Field(device: f.device, slot: .init(f.slot.player, Self.order[i + 1])), note: note)
        } else {
            waiting = nil; settingAll = false
            refresh(note)
        }
    }

    private func title(_ f: Field) -> String {
        switch f.device {
        case .keyboard: return controls.key(f.slot).map(KeyName.of) ?? "—"
        case .gamepad: return controls.pad(f.slot).name
        }
    }

    private func refresh(_ text: String? = nil) {
        for (f, v) in fields {
            v.title = waiting == f ? "Press…" : title(f)
            v.contentTintColor = waiting == f ? .controlAccentColor : nil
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
