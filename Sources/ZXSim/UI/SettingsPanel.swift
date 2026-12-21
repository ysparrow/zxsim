import AppKit

/// Sliders for every CRT effect. Changing anything switches the preset to "Custom".
@MainActor
final class SettingsPanel: NSObject {
    let window: NSPanel
    var onChange: (CRTSettings) -> Void = { _ in }
    private(set) var settings: CRTSettings
    private var rows: [SliderRow] = []
    private let presetPopup = NSPopUpButton()
    private let palettePopup = NSPopUpButton()
    private let maskPopup = NSPopUpButton()
    private let palCheck = NSButton(checkboxWithTitle: "PAL composite chroma model", target: nil, action: nil)

    init(settings: CRTSettings) {
        self.settings = settings
        window = NSPanel(contentRect: NSRect(x: 0, y: 0, width: 420, height: 640),
                         styleMask: [.titled, .closable, .resizable, .utilityWindow], backing: .buffered, defer: false)
        super.init()
        window.title = "Display Settings"
        window.isReleasedWhenClosed = false
        window.hidesOnDeactivate = false
        window.setFrameAutosaveName("ZXSimDisplaySettings")
        build()
        sync()
    }

    func show() { window.makeKeyAndOrderFront(nil) }

    func set(_ s: CRTSettings) { settings = s; sync() }

    private func build() {
        let stack = NSStackView()
        stack.orientation = .vertical
        stack.alignment = .leading
        stack.spacing = 6
        stack.edgeInsets = NSEdgeInsets(top: 12, left: 14, bottom: 12, right: 14)

        for p in Preset.allCases where p != .custom { presetPopup.addItem(withTitle: p.title); presetPopup.lastItem?.representedObject = p.rawValue }
        presetPopup.addItem(withTitle: Preset.custom.title); presetPopup.lastItem?.representedObject = Preset.custom.rawValue
        presetPopup.target = self; presetPopup.action = #selector(presetChanged)
        stack.addArrangedSubview(labeled("Preset", presetPopup))

        for p in PaletteKind.allCases { palettePopup.addItem(withTitle: p.title) }
        palettePopup.target = self; palettePopup.action = #selector(paletteChanged)
        stack.addArrangedSubview(labeled("Palette", palettePopup))

        palCheck.target = self; palCheck.action = #selector(palToggled)
        stack.addArrangedSubview(palCheck)

        func slider(_ title: String, _ kp: WritableKeyPath<CRTSettings, Float>, _ lo: Float, _ hi: Float, _ fmt: String = "%.2f") {
            let r = SliderRow(title: title, keyPath: kp, min: lo, max: hi, format: fmt) { [weak self] in self?.sliderChanged() }
            rows.append(r)
            stack.addArrangedSubview(r.view)
        }
        func section(_ t: String) {
            let l = NSTextField(labelWithString: t.uppercased())
            l.font = .systemFont(ofSize: 10, weight: .semibold); l.textColor = .secondaryLabelColor
            stack.addArrangedSubview(l)
        }
        section("PAL signal")
        slider("Chroma bandwidth (MHz)", \.chromaBandwidthMHz, 0.3, 4.0)
        slider("Luma bandwidth (MHz)", \.lumaBandwidthMHz, 1.5, 7.0)
        slider("Delay-line averaging", \.delayLine, 0, 1)
        slider("Saturation", \.saturation, 0, 1.6)
        section("Phosphor")
        slider("Persistence", \.phosphorDecay, 0, 0.9)
        section("Beam")
        slider("Scanline strength", \.scanlines, 0, 1)
        slider("Beam width (dark)", \.beamMin, 0.15, 0.7)
        slider("Beam width (bright)", \.beamMax, 0.15, 0.8)
        slider("Horizontal spot", \.hSpot, 0.15, 1.0)
        section("Mask & glow")
        maskPopup.removeAllItems()
        for m in MaskType.allCases { maskPopup.addItem(withTitle: m.title) }
        maskPopup.target = self; maskPopup.action = #selector(maskChanged)
        stack.addArrangedSubview(labeled("Mask type", maskPopup))
        slider("Mask strength", \.maskStrength, 0, 1)
        slider("Mask scale (px)", \.maskScale, 0.5, 4, "%.1f")
        slider("Bloom", \.bloom, 0, 1)
        slider("Bloom radius", \.bloomRadius, 0.5, 4)
        section("Geometry")
        slider("Curvature", \.curvature, 0, 0.4)
        slider("Corner radius", \.corner, 0, 0.3)
        slider("Vignette", \.vignette, 0, 1)
        section("Worn TV")
        slider("Noise", \.noise, 0, 1)
        slider("Line jitter", \.jitter, 0, 1.5)
        slider("Hum bar", \.hum, 0, 1)
        section("Tone")
        slider("CRT gamma", \.crtGamma, 1.6, 3.0)
        slider("Brightness", \.brightness, 0.4, 1.8)

        let doc = FlippedView()
        doc.translatesAutoresizingMaskIntoConstraints = false
        stack.translatesAutoresizingMaskIntoConstraints = false
        doc.addSubview(stack)
        NSLayoutConstraint.activate([
            stack.topAnchor.constraint(equalTo: doc.topAnchor), stack.leadingAnchor.constraint(equalTo: doc.leadingAnchor),
            stack.trailingAnchor.constraint(equalTo: doc.trailingAnchor), stack.bottomAnchor.constraint(equalTo: doc.bottomAnchor),
        ])
        let scroll = NSScrollView()
        scroll.hasVerticalScroller = true
        scroll.documentView = doc
        scroll.drawsBackground = false
        window.contentView = scroll
        doc.widthAnchor.constraint(equalTo: scroll.contentView.widthAnchor).isActive = true
    }

    private func labeled(_ t: String, _ c: NSView) -> NSView {
        let l = NSTextField(labelWithString: t); l.frame.size.width = 120
        l.widthAnchor.constraint(equalToConstant: 140).isActive = true
        let s = NSStackView(views: [l, c]); s.orientation = .horizontal; s.spacing = 8
        return s
    }

    private func sync() {
        for r in rows { r.set(settings[keyPath: r.keyPath]) }
        if let i = presetPopup.itemArray.firstIndex(where: { ($0.representedObject as? String) == settings.preset.rawValue }) { presetPopup.selectItem(at: i) }
        palettePopup.selectItem(at: settings.palette.rawValue)
        maskPopup.selectItem(at: settings.maskType.rawValue)
        palCheck.state = settings.palEnabled ? .on : .off
    }

    private func markCustom() {
        settings.preset = .custom
        if let i = presetPopup.itemArray.firstIndex(where: { ($0.representedObject as? String) == "custom" }) { presetPopup.selectItem(at: i) }
        onChange(settings)
    }

    private func sliderChanged() {
        for r in rows { settings[keyPath: r.keyPath] = r.valueF }
        markCustom()
    }
    @objc private func presetChanged() {
        guard let raw = presetPopup.selectedItem?.representedObject as? String, let p = Preset(rawValue: raw) else { return }
        if p == .custom { settings.preset = .custom } else { settings = CRTSettings.make(p) }
        sync(); onChange(settings)
    }
    @objc private func paletteChanged() { settings.palette = PaletteKind(rawValue: palettePopup.indexOfSelectedItem) ?? .ideal; markCustom() }
    @objc private func maskChanged() { settings.maskType = MaskType(rawValue: maskPopup.indexOfSelectedItem) ?? .none; markCustom() }
    @objc private func palToggled() { settings.palEnabled = palCheck.state == .on; markCustom() }
}

private final class FlippedView: NSView { override var isFlipped: Bool { true } }

@MainActor
private final class SliderRow: NSObject {
    let keyPath: WritableKeyPath<CRTSettings, Float>
    let view: NSView
    private let slider = NSSlider()
    private let value = NSTextField(labelWithString: "")
    private let format: String
    private let changed: () -> Void

    init(title: String, keyPath: WritableKeyPath<CRTSettings, Float>, min: Float, max: Float, format: String, changed: @escaping () -> Void) {
        self.keyPath = keyPath; self.format = format; self.changed = changed
        let l = NSTextField(labelWithString: title)
        l.widthAnchor.constraint(equalToConstant: 160).isActive = true
        l.font = .systemFont(ofSize: 12)
        slider.minValue = Double(min); slider.maxValue = Double(max)
        slider.controlSize = .small
        slider.widthAnchor.constraint(greaterThanOrEqualToConstant: 130).isActive = true
        value.widthAnchor.constraint(equalToConstant: 44).isActive = true
        value.alignment = .right
        value.font = .monospacedDigitSystemFont(ofSize: 11, weight: .regular)
        let s = NSStackView(views: [l, slider, value]); s.orientation = .horizontal; s.spacing = 8
        view = s
        super.init()
        slider.target = self; slider.action = #selector(moved)
    }
    var valueF: Float { Float(slider.doubleValue) }
    func set(_ v: Float) { slider.doubleValue = Double(v); value.stringValue = String(format: format, v) }
    @objc private func moved() { value.stringValue = String(format: format, slider.doubleValue); changed() }
}
