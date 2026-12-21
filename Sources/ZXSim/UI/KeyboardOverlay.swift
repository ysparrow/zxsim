import AppKit

/// On-screen Spectrum keyboard drawn in code. Click to press; the two shift keys latch.
@MainActor
final class KeyboardOverlay {
    let window: NSPanel
    private let view = SpectrumKeyboardView()
    var onKeys: (Set<MatrixKey>) -> Void = { _ in }

    init() {
        window = NSPanel(contentRect: NSRect(x: 0, y: 0, width: 760, height: 290),
                         styleMask: [.titled, .closable, .utilityWindow, .nonactivatingPanel], backing: .buffered, defer: false)
        window.title = "Spectrum Keyboard"
        window.isReleasedWhenClosed = false
        window.hidesOnDeactivate = false
        window.becomesKeyOnlyIfNeeded = true
        window.contentView = view
        window.setFrameAutosaveName("ZXSimKeyboard")
        view.onKeys = { [weak self] k in self?.onKeys(k) }
    }

    func show() { window.orderFront(nil) }
    func highlight(_ keys: Set<MatrixKey>) { view.highlight = keys; view.needsDisplay = true }
}

private struct KeyCap {
    let label: String
    let keyword: String
    let sym: String
    let key: MatrixKey
    var width: CGFloat = 1
}

@MainActor
private final class SpectrumKeyboardView: NSView {
    var onKeys: (Set<MatrixKey>) -> Void = { _ in }
    var highlight: Set<MatrixKey> = []
    private var latched: Set<MatrixKey> = []
    private var pressed: MatrixKey?
    private var rects: [(NSRect, MatrixKey)] = []

    private let rows: [[KeyCap]] = [
        [KeyCap(label: "1", keyword: "EDIT", sym: "!", key: .k1), KeyCap(label: "2", keyword: "CAPS LOCK", sym: "@", key: .k2),
         KeyCap(label: "3", keyword: "TRUE VID", sym: "#", key: .k3), KeyCap(label: "4", keyword: "INV VID", sym: "$", key: .k4),
         KeyCap(label: "5", keyword: "←", sym: "%", key: .k5), KeyCap(label: "6", keyword: "↓", sym: "&", key: .k6),
         KeyCap(label: "7", keyword: "↑", sym: "'", key: .k7), KeyCap(label: "8", keyword: "→", sym: "(", key: .k8),
         KeyCap(label: "9", keyword: "GRAPHICS", sym: ")", key: .k9), KeyCap(label: "0", keyword: "DELETE", sym: "_", key: .k0)],
        [KeyCap(label: "Q", keyword: "PLOT", sym: "<=", key: .q), KeyCap(label: "W", keyword: "DRAW", sym: "<>", key: .w),
         KeyCap(label: "E", keyword: "REM", sym: ">=", key: .e), KeyCap(label: "R", keyword: "RUN", sym: "<", key: .r),
         KeyCap(label: "T", keyword: "RAND", sym: ">", key: .t), KeyCap(label: "Y", keyword: "RETURN", sym: "[", key: .y),
         KeyCap(label: "U", keyword: "IF", sym: "]", key: .u), KeyCap(label: "I", keyword: "INPUT", sym: "©", key: .i),
         KeyCap(label: "O", keyword: "POKE", sym: ";", key: .o), KeyCap(label: "P", keyword: "PRINT", sym: "\"", key: .p)],
        [KeyCap(label: "A", keyword: "NEW", sym: "~", key: .a), KeyCap(label: "S", keyword: "SAVE", sym: "|", key: .s),
         KeyCap(label: "D", keyword: "DIM", sym: "\\", key: .d), KeyCap(label: "F", keyword: "FOR", sym: "{", key: .f),
         KeyCap(label: "G", keyword: "GOTO", sym: "}", key: .g), KeyCap(label: "H", keyword: "GOSUB", sym: "^", key: .h),
         KeyCap(label: "J", keyword: "LOAD", sym: "-", key: .j), KeyCap(label: "K", keyword: "LIST", sym: "+", key: .k),
         KeyCap(label: "L", keyword: "LET", sym: "=", key: .l), KeyCap(label: "ENTER", keyword: "", sym: "", key: .enter, width: 1.4)],
        [KeyCap(label: "CAPS SHIFT", keyword: "", sym: "", key: .caps, width: 1.5),
         KeyCap(label: "Z", keyword: "COPY", sym: ":", key: .z), KeyCap(label: "X", keyword: "CLEAR", sym: "£", key: .x),
         KeyCap(label: "C", keyword: "CONT", sym: "?", key: .c), KeyCap(label: "V", keyword: "CLS", sym: "/", key: .v),
         KeyCap(label: "B", keyword: "BORDER", sym: "*", key: .b), KeyCap(label: "N", keyword: "NEXT", sym: ",", key: .n),
         KeyCap(label: "M", keyword: "PAUSE", sym: ".", key: .m),
         KeyCap(label: "SYMBOL SHIFT", keyword: "", sym: "", key: .sym, width: 1.5),
         KeyCap(label: "SPACE", keyword: "BREAK", sym: "", key: .space, width: 1.6)],
    ]

    override var isFlipped: Bool { true }
    override var acceptsFirstResponder: Bool { false }

    private func layoutKeys() {
        rects.removeAll()
        let margin: CGFloat = 12, gap: CGFloat = 6
        let units = rows.map { $0.reduce(0) { $0 + $1.width } }
        let maxUnits = units.max() ?? 10
        let unit = (bounds.width - 2 * margin - gap * 10) / maxUnits
        let rowH = (bounds.height - 2 * margin - gap * 3) / 4
        for (r, row) in rows.enumerated() {
            let indent = r == 1 ? unit * 0.25 : r == 2 ? unit * 0.5 : 0
            var x = margin + indent
            let y = margin + CGFloat(r) * (rowH + gap)
            for k in row {
                let w = unit * k.width
                rects.append((NSRect(x: x, y: y, width: w, height: rowH), k.key))
                x += w + gap
            }
        }
    }

    override func draw(_ dirtyRect: NSRect) {
        NSColor(calibratedWhite: 0.13, alpha: 1).setFill()
        bounds.fill()
        layoutKeys()
        var i = 0
        for row in rows {
            for k in row {
                let (rect, key) = rects[i]; i += 1
                let on = highlight.contains(key) || latched.contains(key) || pressed == key
                let path = NSBezierPath(roundedRect: rect, xRadius: 7, yRadius: 7)
                (on ? NSColor.systemOrange : NSColor(calibratedWhite: 0.88, alpha: 1)).setFill()
                path.fill()
                NSColor(calibratedWhite: 0.3, alpha: 1).setStroke(); path.lineWidth = 1; path.stroke()
                let big = k.label.count > 2 ? NSFont.systemFont(ofSize: 11, weight: .bold) : NSFont.systemFont(ofSize: 20, weight: .bold)
                draw(k.label, in: NSRect(x: rect.minX, y: rect.midY - (k.label.count > 2 ? 7 : 12), width: rect.width, height: 26), font: big, color: .black, align: .center)
                if !k.keyword.isEmpty {
                    draw(k.keyword, in: NSRect(x: rect.minX, y: rect.minY + 3, width: rect.width, height: 12),
                         font: .systemFont(ofSize: 8, weight: .semibold), color: NSColor(calibratedRed: 0.1, green: 0.3, blue: 0.7, alpha: 1), align: .center)
                }
                if !k.sym.isEmpty {
                    draw(k.sym, in: NSRect(x: rect.minX, y: rect.maxY - 17, width: rect.width - 7, height: 14),
                         font: .systemFont(ofSize: 11, weight: .bold), color: NSColor(calibratedRed: 0.8, green: 0.1, blue: 0.1, alpha: 1), align: .right)
                }
            }
        }
    }

    private func draw(_ s: String, in r: NSRect, font: NSFont, color: NSColor, align: NSTextAlignment) {
        let p = NSMutableParagraphStyle(); p.alignment = align
        (s as NSString).draw(in: r, withAttributes: [.font: font, .foregroundColor: color, .paragraphStyle: p])
    }

    private func key(at p: NSPoint) -> MatrixKey? { rects.first { $0.0.contains(p) }?.1 }
    private func publish() { onKeys(latched.union(pressed.map { [$0] } ?? [])) }

    override func mouseDown(with event: NSEvent) {
        layoutKeys()
        guard let k = key(at: convert(event.locationInWindow, from: nil)) else { return }
        if k == .caps || k == .sym {
            if latched.contains(k) { latched.remove(k) } else { latched.insert(k) }
        } else { pressed = k }
        publish(); needsDisplay = true
    }

    override func mouseUp(with event: NSEvent) {
        if pressed != nil { pressed = nil; latched.removeAll(); publish(); needsDisplay = true }
    }
}
