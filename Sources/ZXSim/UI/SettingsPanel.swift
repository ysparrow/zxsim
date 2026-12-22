import AppKit

/// Sliders for every CRT effect. Changing anything switches the preset to "Custom"
/// (or marks the active display profile as modified).
@MainActor
final class SettingsPanel: NSObject {
    let window: NSPanel
    var onChange: (CRTSettings) -> Void = { _ in }
    private(set) var settings: CRTSettings
    private weak var model: AppModel?
    private var manager: ProfileManagerSheet?
    private let saveButton = NSButton(title: "Save as Profile…", target: nil, action: nil)
    private let updateButton = NSButton(title: "Update", target: nil, action: nil)
    private let revertButton = NSButton(title: "Revert", target: nil, action: nil)
    private let manageButton = NSButton(title: "Manage…", target: nil, action: nil)
    private var rows: [SliderRow] = []
    private var paletteRow: NSView!
    private var signalSection: NSTextField!
    private let presetPopup = NSPopUpButton()
    private let skinPopup = NSPopUpButton()
    private let palettePopup = NSPopUpButton()
    private let maskPopup = NSPopUpButton()
    private let palCheck = NSButton(checkboxWithTitle: "PAL composite chroma model", target: nil, action: nil)

    init(settings: CRTSettings, model: AppModel) {
        self.settings = settings
        self.model = model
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

        presetPopup.target = self; presetPopup.action = #selector(presetChanged)
        stack.addArrangedSubview(labeled("Preset", presetPopup))

        saveButton.action = #selector(saveProfile); updateButton.action = #selector(updateProfile)
        revertButton.action = #selector(revertProfile); manageButton.action = #selector(manageProfiles)
        saveButton.toolTip = "Store the current display settings as a named profile"
        updateButton.toolTip = "Store the current settings in the active profile"
        revertButton.toolTip = "Discard changes and go back to the stored profile"
        manageButton.toolTip = "Rename, delete, update, import and export profiles"
        let profileButtons = NSStackView(views: [saveButton, updateButton, revertButton, manageButton])
        profileButtons.orientation = .horizontal; profileButtons.spacing = 6
        for b in [saveButton, updateButton, revertButton, manageButton] { b.target = self; b.controlSize = .small; b.bezelStyle = .rounded; b.font = .systemFont(ofSize: 11) }
        stack.addArrangedSubview(profileButtons)

        // A display option, not a CRT setting: presets leave it alone, profiles store it.
        skinPopup.addItem(withTitle: "None")
        for s in Skin.all { skinPopup.addItem(withTitle: s.title); skinPopup.lastItem?.representedObject = s.id }
        skinPopup.target = self; skinPopup.action = #selector(skinChanged)
        skinPopup.toolTip = "The television or monitor around the picture"
        stack.addArrangedSubview(labeled("Skin", skinPopup))

        for p in PaletteKind.allCases { palettePopup.addItem(withTitle: p.title) }
        palettePopup.target = self; palettePopup.action = #selector(paletteChanged)
        paletteRow = labeled("Palette", palettePopup)
        stack.addArrangedSubview(paletteRow)

        palCheck.target = self; palCheck.action = #selector(palToggled)
        stack.addArrangedSubview(palCheck)

        func slider(_ title: String, _ kp: WritableKeyPath<CRTSettings, Float>, _ fmt: String = "%.2f") {
            let range = CRTSettings.range(of: kp)
            let r = SliderRow(title: title, keyPath: kp, min: range.lowerBound, max: range.upperBound, format: fmt) { [weak self] in self?.sliderChanged() }
            rows.append(r)
            stack.addArrangedSubview(r.view)
        }
        @discardableResult func section(_ t: String) -> NSTextField {
            let l = NSTextField(labelWithString: t.uppercased())
            l.font = .systemFont(ofSize: 10, weight: .semibold); l.textColor = .secondaryLabelColor
            stack.addArrangedSubview(l)
            return l
        }
        signalSection = section("PAL signal")
        slider("Chroma bandwidth (MHz)", \.chromaBandwidthMHz)
        slider("Luma bandwidth (MHz)", \.lumaBandwidthMHz)
        slider("Delay-line averaging", \.delayLine)
        slider("Dot crawl", \.dotCrawl)
        slider("Saturation", \.saturation)
        section("Phosphor")
        slider("Persistence", \.phosphorDecay)
        section("Beam")
        slider("Scanline strength", \.scanlines)
        slider("Beam width (dark)", \.beamMin)
        slider("Beam width (bright)", \.beamMax)
        slider("Horizontal spot", \.hSpot)
        section("Mask & glow")
        maskPopup.removeAllItems()
        for m in MaskType.allCases { maskPopup.addItem(withTitle: m.title) }
        maskPopup.target = self; maskPopup.action = #selector(maskChanged)
        stack.addArrangedSubview(labeled("Mask type", maskPopup))
        slider("Mask strength", \.maskStrength)
        slider("Mask scale (px)", \.maskScale, "%.1f")
        slider("Bloom", \.bloom)
        slider("Bloom radius", \.bloomRadius)
        section("Geometry")
        slider("Curvature", \.curvature)
        slider("Corner radius", \.corner)
        slider("Vignette", \.vignette)
        section("Worn TV")
        slider("Noise", \.noise)
        slider("Line jitter", \.jitter)
        slider("Hum bar", \.hum)
        section("Tone")
        slider("CRT gamma", \.crtGamma)
        slider("Brightness", \.brightness)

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
        refreshProfiles()
        palettePopup.selectItem(at: settings.palette.rawValue)
        maskPopup.selectItem(at: settings.maskType.rawValue)
        palCheck.state = settings.palEnabled ? .on : .off
        adapt()
    }

    /// Labels and controls that depend on the machine whose look is shown.
    private func adapt() {
        let nes = model?.lookMachine == .nes, pal = model?.nesPALRegion == true
        palCheck.title = nes ? "Composite video signal" : "PAL composite chroma model"
        signalSection.stringValue = nes ? "COMPOSITE SIGNAL" : "PAL SIGNAL"
        paletteRow.isHidden = nes
        for r in rows {
            if r.keyPath == \CRTSettings.dotCrawl { r.view.isHidden = !nes }
            if r.keyPath == \CRTSettings.delayLine { r.setEnabled(!nes || pal) }    // NTSC sets have none
        }
    }

    /// For tests.
    var signalControls: (checkbox: String, paletteHidden: Bool, dotCrawlHidden: Bool) {
        (palCheck.title, paletteRow.isHidden, rows.first { $0.keyPath == \CRTSettings.dotCrawl }?.view.isHidden ?? true)
    }

    private func markCustom() {
        settings.preset = .custom
        onChange(settings)
    }

    private func sliderChanged() {
        for r in rows { settings[keyPath: r.keyPath] = r.valueF }
        markCustom()
    }
    @objc private func presetChanged() {
        guard let tag = presetPopup.selectedItem?.representedObject as? String, let model else { return }
        if tag.hasPrefix("profile:"), let id = UUID(uuidString: String(tag.dropFirst(8))) {
            model.selectProfile(id)
        } else if tag.hasPrefix("preset:"), let p = Preset(rawValue: String(tag.dropFirst(7))) {
            if p == .custom {
                // Keep the sliders as they are, but no longer tied to a profile.
                model.detachProfile()
                settings.preset = .custom; onChange(settings)
            } else {
                model.selectBuiltIn(p)
            }
        }
        refreshProfiles()
    }

    // MARK: Profiles

    /// Rebuilds the preset popup (built-ins, user profiles, Custom), selects the active entry,
    /// shows "(modified)" and enables the profile buttons.
    func refreshProfiles() {
        guard let model else { return }
        let lib = model.profileLibrary, look = model.currentLook
        let menu = presetPopup.menu ?? NSMenu()
        func add(_ title: String, _ tag: String) {
            let i = NSMenuItem(title: title, action: nil, keyEquivalent: "")
            i.representedObject = tag
            menu.addItem(i)
        }
        menu.removeAllItems()
        for p in Preset.allCases where p != .custom {
            add(p.title(for: model.lookMachine, palRegion: model.nesPALRegion), "preset:" + p.rawValue)
        }
        if !lib.profiles.isEmpty {
            menu.addItem(.separator())
            for p in lib.profiles { add(lib.title(of: p, current: look), "profile:" + p.id.uuidString) }
        }
        menu.addItem(.separator())
        add(Preset.custom.title, "preset:custom")
        let wanted = lib.activeID.map { "profile:" + $0.uuidString } ?? "preset:" + model.settings.preset.rawValue
        if let i = menu.items.firstIndex(where: { ($0.representedObject as? String) == wanted }) { presetPopup.selectItem(at: i) }
        let modified = lib.isModified(current: look)
        updateButton.isEnabled = modified
        revertButton.isEnabled = modified
        skinPopup.selectItem(at: Skin.all.firstIndex { $0.id == model.prefs.skin }.map { $0 + 1 } ?? 0)
        manager?.reload()
    }

    /// Titles of the preset popup entries (separators excluded) and the selected one; used by tests.
    var popupTitles: [String] { presetPopup.itemArray.filter { !$0.isSeparatorItem }.map(\.title) }
    var skinTitles: (all: [String], selected: String?) { (skinPopup.itemTitles, skinPopup.titleOfSelectedItem) }
    var selectedPopupTitle: String? { presetPopup.titleOfSelectedItem }

    @objc private func saveProfile() { model?.saveProfileAs() }
    @objc private func updateProfile() { model?.updateActiveProfile() }
    @objc private func revertProfile() { model?.revertActiveProfile() }
    @objc private func manageProfiles() { model?.manageProfiles() }

    /// Shows the "Manage Profiles" sheet on the Display Settings window.
    func showProfileManager() {
        guard let model, manager == nil else { return }
        show()
        let m = ProfileManagerSheet(model: model)
        manager = m
        m.onDone = { [weak self] in
            guard let self, let m = self.manager else { return }
            self.window.endSheet(m.window)
            m.window.orderOut(nil)
            self.manager = nil
        }
        window.beginSheet(m.window)
    }
    @objc private func skinChanged() { model?.prefs.skin = skinPopup.selectedItem?.representedObject as? String }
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
    func setEnabled(_ on: Bool) { slider.isEnabled = on }
    func set(_ v: Float) { slider.doubleValue = Double(v); value.stringValue = String(format: format, v) }
    @objc private func moved() { value.stringValue = String(format: format, slider.doubleValue); changed() }
}
