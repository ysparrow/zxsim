import AppKit

@MainActor
final class TapeBlockWindow: NSObject, NSTableViewDataSource, NSTableViewDelegate {
    let window: NSPanel
    private let table = NSTableView()
    private let header = NSTextField(labelWithString: "No tape")
    private var blocks: [String] = []
    private var current = -1
    private var generation = -1
    var onSeek: (Int) -> Void = { _ in }

    override init() {
        window = NSPanel(contentRect: NSRect(x: 0, y: 0, width: 420, height: 380),
                         styleMask: [.titled, .closable, .resizable, .utilityWindow], backing: .buffered, defer: false)
        super.init()
        window.title = "Tape Blocks"
        window.isReleasedWhenClosed = false
        window.hidesOnDeactivate = false
        window.setFrameAutosaveName("ZXSimTapeBlocks")

        let col0 = NSTableColumn(identifier: .init("n")); col0.title = "#"; col0.width = 40
        let col1 = NSTableColumn(identifier: .init("d")); col1.title = "Block"; col1.width = 340
        table.addTableColumn(col0); table.addTableColumn(col1)
        table.dataSource = self; table.delegate = self
        table.allowsEmptySelection = true
        table.doubleAction = #selector(doubleClicked)
        table.target = self
        table.rowHeight = 18
        let scroll = NSScrollView()
        scroll.documentView = table; scroll.hasVerticalScroller = true
        scroll.translatesAutoresizingMaskIntoConstraints = false
        header.translatesAutoresizingMaskIntoConstraints = false
        let v = NSView()
        v.addSubview(header); v.addSubview(scroll)
        NSLayoutConstraint.activate([
            header.leadingAnchor.constraint(equalTo: v.leadingAnchor, constant: 10),
            header.trailingAnchor.constraint(equalTo: v.trailingAnchor, constant: -10),
            header.topAnchor.constraint(equalTo: v.topAnchor, constant: 8),
            scroll.topAnchor.constraint(equalTo: header.bottomAnchor, constant: 6),
            scroll.leadingAnchor.constraint(equalTo: v.leadingAnchor), scroll.trailingAnchor.constraint(equalTo: v.trailingAnchor),
            scroll.bottomAnchor.constraint(equalTo: v.bottomAnchor),
        ])
        window.contentView = v
    }

    func show() { window.makeKeyAndOrderFront(nil) }

    func update(_ s: EmuStatus) {
        guard window.isVisible else { return }
        if generation != s.tapeGeneration || blocks != s.tapeBlocks {
            generation = s.tapeGeneration; blocks = s.tapeBlocks
            table.reloadData()
        }
        header.stringValue = s.tapePresent
            ? "\(blocks.count) blocks — \(s.tapePlaying ? "playing" : "stopped"), current block \(s.tapeBlock + 1). Double-click to seek."
            : "No tape inserted (File > Open…)"
        if s.tapeBlock != current {
            current = s.tapeBlock
            table.reloadData()
            if current >= 0, current < blocks.count { table.scrollRowToVisible(current) }
        }
    }

    func numberOfRows(in tableView: NSTableView) -> Int { blocks.count }

    func tableView(_ tableView: NSTableView, viewFor tableColumn: NSTableColumn?, row: Int) -> NSView? {
        let id = tableColumn?.identifier ?? .init("d")
        let cell = (tableView.makeView(withIdentifier: id, owner: self) as? NSTextField) ?? {
            let t = NSTextField(labelWithString: ""); t.identifier = id; t.lineBreakMode = .byTruncatingTail; return t
        }()
        let isCur = row == current
        cell.stringValue = id.rawValue == "n" ? "\(row + 1)" : blocks[row]
        cell.font = isCur ? .monospacedSystemFont(ofSize: 12, weight: .bold) : .monospacedSystemFont(ofSize: 12, weight: .regular)
        cell.textColor = isCur ? .controlAccentColor : .labelColor
        return cell
    }

    func tableView(_ tableView: NSTableView, rowViewForRow row: Int) -> NSTableRowView? {
        let rv = CurrentRowView()
        rv.isCurrent = row == current
        return rv
    }

    @objc private func doubleClicked() {
        let r = table.clickedRow
        if r >= 0 { onSeek(r) }
    }
}

private final class CurrentRowView: NSTableRowView {
    var isCurrent = false
    override func drawBackground(in dirtyRect: NSRect) {
        super.drawBackground(in: dirtyRect)
        if isCurrent { NSColor.controlAccentColor.withAlphaComponent(0.22).setFill(); bounds.fill() }
    }
}
