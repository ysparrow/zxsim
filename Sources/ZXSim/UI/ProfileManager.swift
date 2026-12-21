import AppKit

/// "Manage Profiles…" sheet of the Display Settings window: rename, delete, update from the
/// current settings, import and export. All logic lives in AppModel (AppModel+Profiles.swift).
@MainActor
final class ProfileManagerSheet: NSObject, NSTableViewDataSource, NSTableViewDelegate {
    let window: NSWindow
    var onDone: () -> Void = {}
    private weak var model: AppModel?
    private let table = NSTableView()
    private let empty = NSTextField(wrappingLabelWithString: "No profiles yet. Choose “Save as Profile…” to keep the current display settings under a name.")
    private let renameB = NSButton(title: "Rename…", target: nil, action: nil)
    private let deleteB = NSButton(title: "Delete…", target: nil, action: nil)
    private let updateB = NSButton(title: "Update from Current Settings", target: nil, action: nil)
    private let exportB = NSButton(title: "Export…", target: nil, action: nil)
    private let importB = NSButton(title: "Import…", target: nil, action: nil)
    private let doneB = NSButton(title: "Done", target: nil, action: nil)

    init(model: AppModel) {
        self.model = model
        window = NSWindow(contentRect: NSRect(x: 0, y: 0, width: 380, height: 330),
                          styleMask: [.titled], backing: .buffered, defer: false)
        window.title = "Manage Profiles"
        window.isReleasedWhenClosed = false
        super.init()
        build()
        reload()
    }

    private func build() {
        let col = NSTableColumn(identifier: NSUserInterfaceItemIdentifier("name"))
        col.title = "Profile"
        col.isEditable = false
        table.addTableColumn(col)
        table.headerView = nil
        table.dataSource = self; table.delegate = self
        table.allowsMultipleSelection = false
        table.target = self; table.doubleAction = #selector(rename)
        let scroll = NSScrollView()
        scroll.documentView = table
        scroll.hasVerticalScroller = true
        scroll.borderType = .bezelBorder
        scroll.heightAnchor.constraint(equalToConstant: 170).isActive = true

        empty.font = .systemFont(ofSize: 11); empty.textColor = .secondaryLabelColor
        let hint = NSTextField(wrappingLabelWithString: "Profiles store every Display Settings slider plus Screen Glare, Aspect Correction and Frame Blending. “Update from Current Settings” and “Export…” use the selected profile.")
        hint.font = .systemFont(ofSize: 11); hint.textColor = .secondaryLabelColor

        let actions: [(NSButton, Selector)] = [(renameB, #selector(rename)), (deleteB, #selector(remove)), (updateB, #selector(update)),
                                               (exportB, #selector(export)), (importB, #selector(importFile)), (doneB, #selector(done))]
        for (b, a) in actions { b.target = self; b.action = a; b.bezelStyle = .rounded; b.controlSize = .small }
        doneB.keyEquivalent = "\r"
        let row1 = NSStackView(views: [renameB, deleteB, exportB, importB]); row1.spacing = 6
        let row2 = NSStackView(views: [updateB, NSView(), doneB]); row2.spacing = 6

        let stack = NSStackView(views: [scroll, empty, row1, row2, hint])
        stack.orientation = .vertical; stack.alignment = .leading; stack.spacing = 8
        stack.edgeInsets = NSEdgeInsets(top: 14, left: 16, bottom: 14, right: 16)
        for v in [scroll, hint, row2] { v.widthAnchor.constraint(equalTo: stack.widthAnchor, constant: -32).isActive = true }
        window.contentView = stack
    }

    private var profiles: [DisplayProfile] { model?.profileLibrary.profiles ?? [] }
    private var selectedID: UUID? {
        let r = table.selectedRow
        return profiles.indices.contains(r) ? profiles[r].id : nil
    }

    /// Reloads the list (keeping the selection) and enables the buttons that apply.
    func reload() {
        let keep = selectedID
        table.reloadData()
        if let keep, let i = profiles.firstIndex(where: { $0.id == keep }) { table.selectRowIndexes([i], byExtendingSelection: false) }
        else if table.selectedRow < 0, !profiles.isEmpty { table.selectRowIndexes([0], byExtendingSelection: false) }
        empty.isHidden = !profiles.isEmpty
        updateButtons()
    }

    private func updateButtons() {
        let has = selectedID != nil
        for b in [renameB, deleteB, updateB, exportB] { b.isEnabled = has }
    }

    // MARK: Table

    func numberOfRows(in tableView: NSTableView) -> Int { profiles.count }

    func tableView(_ tableView: NSTableView, objectValueFor tableColumn: NSTableColumn?, row: Int) -> Any? {
        guard let model, profiles.indices.contains(row) else { return nil }
        let p = profiles[row]
        let lib = model.profileLibrary
        let title = lib.title(of: p, current: model.currentLook)
        return p.id == lib.activeID ? title + "  ✓ active" : title
    }

    func tableViewSelectionDidChange(_ notification: Notification) { updateButtons() }

    // MARK: Actions

    @objc private func rename() { if let id = selectedID { model?.renameProfile(id) } }
    @objc private func remove() { if let id = selectedID { model?.deleteProfile(id) } }
    @objc private func update() { if let id = selectedID { model?.updateProfile(id) } }
    @objc private func export() { if let id = selectedID { model?.exportProfile(id) } }
    @objc private func importFile() {
        if let id = model?.importProfile(), let i = profiles.firstIndex(where: { $0.id == id }) {
            table.selectRowIndexes([i], byExtendingSelection: false)
            table.scrollRowToVisible(i)
        }
    }
    @objc private func done() { onDone() }
}
