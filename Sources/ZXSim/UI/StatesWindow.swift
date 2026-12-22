import AppKit

/// The "States…" browser: saved states with a thumbnail, program name and date.
/// Double-click or Return loads one; Delete moves it to the Trash.
@MainActor
final class StatesWindow: NSObject, NSTableViewDataSource, NSTableViewDelegate, NSWindowDelegate {
    let window: NSPanel
    private let table = StatesTableView()
    private let empty = NSTextField(wrappingLabelWithString: "")
    private let loadButton = NSButton(title: "Load", target: nil, action: nil)
    private let deleteButton = NSButton(title: "Move to Trash", target: nil, action: nil)
    private let finderButton = NSButton(title: "Show in Finder", target: nil, action: nil)
    private var entries: [StateEntry] = []
    private var images: [URL: NSImage] = [:]
    var provider: () -> [StateEntry] = { [] }
    var onLoad: (StateEntry) -> Void = { _ in }
    var onDelete: (StateEntry) -> Void = { _ in }

    private static let dateFormat: DateFormatter = {
        let f = DateFormatter(); f.dateStyle = .medium; f.timeStyle = .short; return f
    }()

    override init() {
        window = NSPanel(contentRect: NSRect(x: 0, y: 0, width: 640, height: 440),
                         styleMask: [.titled, .closable, .resizable, .utilityWindow], backing: .buffered, defer: false)
        super.init()
        window.title = "Saved States"
        window.isReleasedWhenClosed = false
        window.hidesOnDeactivate = false
        window.minSize = NSSize(width: 420, height: 240)
        window.setFrameAutosaveName("ZXSimStates")
        window.delegate = self

        let c0 = NSTableColumn(identifier: .init("program")); c0.title = "Program"; c0.width = 230; c0.minWidth = 160
        let c1 = NSTableColumn(identifier: .init("kind")); c1.title = "Kind"; c1.width = 90; c1.minWidth = 70
        let c2 = NSTableColumn(identifier: .init("date")); c2.title = "Saved"; c2.width = 190; c2.minWidth = 150
        let cm = NSTableColumn(identifier: .init("machine")); cm.title = "Machine"; cm.width = 70; cm.minWidth = 60
        [c0, cm, c1, c2].forEach { table.addTableColumn($0) }
        table.columnAutoresizingStyle = .firstColumnOnlyAutoresizingStyle
        table.dataSource = self; table.delegate = self
        table.rowHeight = 74
        table.allowsEmptySelection = true
        table.allowsMultipleSelection = false
        table.doubleAction = #selector(doubleClicked); table.target = self
        table.onReturn = { [weak self] in self?.loadSelected() }
        table.onDelete = { [weak self] in self?.deleteSelected() }
        table.setAccessibilityLabel("Saved states")

        let scroll = NSScrollView()
        scroll.documentView = table; scroll.hasVerticalScroller = true
        scroll.translatesAutoresizingMaskIntoConstraints = false

        empty.alignment = .center
        empty.textColor = .secondaryLabelColor
        empty.stringValue = "No saved states yet.\nFile ▸ Save State (⌘S) keeps the current game; Save State As… stores a named copy."
        empty.translatesAutoresizingMaskIntoConstraints = false

        loadButton.target = self; loadButton.action = #selector(loadSelected); loadButton.keyEquivalent = "\r"
        deleteButton.target = self; deleteButton.action = #selector(deleteSelected)
        finderButton.target = self; finderButton.action = #selector(showInFinder)
        let buttons = NSStackView(views: [finderButton, NSView(), deleteButton, loadButton])
        buttons.orientation = .horizontal
        buttons.translatesAutoresizingMaskIntoConstraints = false

        let v = NSView()
        v.addSubview(scroll); v.addSubview(empty); v.addSubview(buttons)
        NSLayoutConstraint.activate([
            scroll.topAnchor.constraint(equalTo: v.topAnchor),
            scroll.leadingAnchor.constraint(equalTo: v.leadingAnchor), scroll.trailingAnchor.constraint(equalTo: v.trailingAnchor),
            scroll.bottomAnchor.constraint(equalTo: buttons.topAnchor, constant: -8),
            buttons.leadingAnchor.constraint(equalTo: v.leadingAnchor, constant: 12),
            buttons.trailingAnchor.constraint(equalTo: v.trailingAnchor, constant: -12),
            buttons.bottomAnchor.constraint(equalTo: v.bottomAnchor, constant: -10),
            empty.centerXAnchor.constraint(equalTo: scroll.centerXAnchor), empty.centerYAnchor.constraint(equalTo: scroll.centerYAnchor),
            empty.widthAnchor.constraint(lessThanOrEqualTo: scroll.widthAnchor, constant: -40),
        ])
        window.contentView = v
        updateButtons()
    }

    func show() {
        reload()
        window.makeKeyAndOrderFront(nil)
    }

    var isVisible: Bool { window.isVisible }

    func reload() {
        let keep = selectedEntry?.url
        entries = provider()
        images = images.filter { img in entries.contains { $0.url == img.key } }
        table.reloadData()
        if let keep, let i = entries.firstIndex(where: { $0.url == keep }) { table.selectRowIndexes([i], byExtendingSelection: false) }
        empty.isHidden = !entries.isEmpty
        updateButtons()
    }

    func windowDidBecomeKey(_ notification: Notification) { reload() }

    private var selectedEntry: StateEntry? {
        let r = table.selectedRow
        return r >= 0 && r < entries.count ? entries[r] : nil
    }

    private func updateButtons() {
        let has = selectedEntry != nil
        loadButton.isEnabled = has; deleteButton.isEnabled = has; finderButton.isEnabled = has
    }

    @objc private func doubleClicked() {
        let r = table.clickedRow
        if r >= 0, r < entries.count { onLoad(entries[r]) }
    }
    @objc private func loadSelected() { if let e = selectedEntry { onLoad(e) } }
    @objc private func deleteSelected() { if let e = selectedEntry { onDelete(e) } }
    @objc private func showInFinder() { if let e = selectedEntry { NSWorkspace.shared.activateFileViewerSelecting([e.url]) } }

    // MARK: table

    func numberOfRows(in tableView: NSTableView) -> Int { entries.count }
    func tableViewSelectionDidChange(_ notification: Notification) { updateButtons() }

    private func image(for e: StateEntry) -> NSImage? {
        if let i = images[e.url] { return i }
        guard let d = e.summary.thumbnail, let i = NSImage(data: d) else { return nil }
        images[e.url] = i
        return i
    }

    func tableView(_ tableView: NSTableView, viewFor tableColumn: NSTableColumn?, row: Int) -> NSView? {
        let e = entries[row]
        switch tableColumn?.identifier.rawValue {
        case "program":
            let cell = StateCell()
            cell.configure(title: e.summary.title.isEmpty ? e.url.deletingPathExtension().lastPathComponent : e.summary.title,
                           detail: e.summary.machine == .nes ? Self.played(e.summary.frames, fps: 60.1)
                               : e.contents.isEmpty ? e.url.lastPathComponent : e.contents + " · " + Self.played(e.summary.frames),
                           image: image(for: e))
            return cell
        case "machine": return Self.label(e.summary.machine == .nes ? "NES" : "Spectrum", secondary: true)
        case "kind": return Self.label(e.kind.rawValue, secondary: true)
        default: return Self.label(Self.dateFormat.string(from: e.date), secondary: true)
        }
    }

    private static func label(_ s: String, secondary: Bool) -> NSView {
        let l = NSTextField(labelWithString: s)
        l.textColor = secondary ? .secondaryLabelColor : .labelColor
        l.lineBreakMode = .byTruncatingTail
        let cell = NSTableCellView()
        cell.addSubview(l)
        l.translatesAutoresizingMaskIntoConstraints = false
        NSLayoutConstraint.activate([l.leadingAnchor.constraint(equalTo: cell.leadingAnchor, constant: 2),
                                     l.trailingAnchor.constraint(equalTo: cell.trailingAnchor, constant: -2),
                                     l.centerYAnchor.constraint(equalTo: cell.centerYAnchor)])
        return cell
    }

    /// "12 min of play" from the frame counter (50.08 frames/s).
    private static func played(_ frames: UInt64, fps: Double = 50.08) -> String {
        let s = Int(Double(frames) / fps)
        if s < 90 { return "\(s) s emulated" }
        return "\(s / 60) min emulated"
    }
}

private final class StateCell: NSTableCellView {
    private let thumb = NSImageView()
    private let title = NSTextField(labelWithString: "")
    private let detail = NSTextField(labelWithString: "")

    override init(frame frameRect: NSRect) {
        super.init(frame: frameRect)
        thumb.imageScaling = .scaleProportionallyUpOrDown
        thumb.wantsLayer = true
        thumb.layer?.borderWidth = 1
        thumb.layer?.borderColor = NSColor.separatorColor.cgColor
        thumb.layer?.backgroundColor = NSColor.black.cgColor
        title.font = .systemFont(ofSize: 13, weight: .semibold)
        title.lineBreakMode = .byTruncatingTail
        detail.font = .systemFont(ofSize: 11)
        detail.textColor = .secondaryLabelColor
        detail.lineBreakMode = .byTruncatingTail
        [thumb, title, detail].forEach { $0.translatesAutoresizingMaskIntoConstraints = false; addSubview($0) }
        NSLayoutConstraint.activate([
            thumb.leadingAnchor.constraint(equalTo: leadingAnchor, constant: 4),
            thumb.centerYAnchor.constraint(equalTo: centerYAnchor),
            thumb.widthAnchor.constraint(equalToConstant: 80), thumb.heightAnchor.constraint(equalToConstant: 66),
            title.leadingAnchor.constraint(equalTo: thumb.trailingAnchor, constant: 10),
            title.trailingAnchor.constraint(equalTo: trailingAnchor, constant: -4),
            title.bottomAnchor.constraint(equalTo: centerYAnchor, constant: -1),
            detail.leadingAnchor.constraint(equalTo: title.leadingAnchor),
            detail.trailingAnchor.constraint(equalTo: trailingAnchor, constant: -4),
            detail.topAnchor.constraint(equalTo: centerYAnchor, constant: 2),
        ])
    }
    required init?(coder: NSCoder) { fatalError() }

    func configure(title t: String, detail d: String, image: NSImage?) {
        title.stringValue = t
        detail.stringValue = d
        thumb.image = image
        thumb.setAccessibilityLabel("Thumbnail of \(t)")
    }
}

/// Table that reports Return and Delete.
private final class StatesTableView: NSTableView {
    var onReturn: () -> Void = {}
    var onDelete: () -> Void = {}
    override func keyDown(with event: NSEvent) {
        switch event.keyCode {
        case 51, 117: onDelete()            // delete, forward delete
        case 36, 76: onReturn()             // return, enter
        default: super.keyDown(with: event)
        }
    }
}

/// A short message that fades out over the game screen ("State saved").
@MainActor
final class Toast {
    private var label: NSTextField?
    private var generation = 0

    func show(_ text: String, in view: NSView) {
        generation += 1
        let g = generation
        let l = label ?? {
            let t = NSTextField(labelWithString: "")
            t.font = .systemFont(ofSize: 15, weight: .semibold)
            t.textColor = .white
            t.backgroundColor = NSColor.black.withAlphaComponent(0.7)
            t.drawsBackground = true
            t.isBordered = false
            t.alignment = .center
            t.wantsLayer = true
            t.layer?.cornerRadius = 6
            t.translatesAutoresizingMaskIntoConstraints = false
            view.addSubview(t)
            NSLayoutConstraint.activate([t.centerXAnchor.constraint(equalTo: view.centerXAnchor),
                                         t.bottomAnchor.constraint(equalTo: view.bottomAnchor, constant: -24)])
            label = t
            return t
        }()
        l.stringValue = "  " + text + "  "
        l.alphaValue = 1
        l.isHidden = false
        l.setAccessibilityLabel(text)
        DispatchQueue.main.asyncAfter(deadline: .now() + 1.6) { [weak self] in
            guard let self, self.generation == g, let l = self.label else { return }
            NSAnimationContext.runAnimationGroup({ $0.duration = 0.5; l.animator().alphaValue = 0 },
                                                 completionHandler: { MainActor.assumeIsolated { if self.generation == g { l.isHidden = true } } })
        }
    }
}
