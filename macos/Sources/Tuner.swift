import AppKit

/// 实时调参面板：拖动滑块立即生效，点「保存」写回 config.json
final class TunerWindowController: NSObject, NSWindowDelegate {
    private weak var core: FluidCore?
    private var window: NSWindow?
    private var draft = AppConfig()
    private var valueLabels: [String: NSTextField] = [:]
    private var sliders: [String: NSSlider] = [:]
    private var popup: NSPopUpButton?

    struct Row {
        let key: String
        let title: String
        let min: Double
        let max: Double
        let decimals: Int
        let get: (AppConfig) -> Double
        let set: (inout AppConfig, Double) -> Void
    }

    private let rows: [Row] = [
        Row(key: "arrowSize", title: "箭头大小", min: 12, max: 56, decimals: 0,
            get: { Double($0.arrowSize) }, set: { $0.arrowSize = Float($1) }),
        Row(key: "trailWidth", title: "拖尾粗细", min: 3, max: 32, decimals: 1,
            get: { Double($0.trailWidth) }, set: { $0.trailWidth = Float($1) }),
        Row(key: "trailDurationMs", title: "拖尾时长(ms)", min: 60, max: 400, decimals: 0,
            get: { Double($0.trailDurationMs) }, set: { $0.trailDurationMs = Float($1) }),
        Row(key: "trailOpacity", title: "拖尾浓度", min: 0.05, max: 1, decimals: 2,
            get: { Double($0.trailOpacity) }, set: { $0.trailOpacity = Float($1) }),
        Row(key: "morphStartSpeed", title: "变形阈值", min: 40, max: 1200, decimals: 0,
            get: { Double($0.morphStartSpeed) }, set: { $0.morphStartSpeed = Float($1) }),
        Row(key: "morphFullSpeed", title: "全速阈值", min: 200, max: 4000, decimals: 0,
            get: { Double($0.morphFullSpeed) }, set: { $0.morphFullSpeed = Float($1) }),
        Row(key: "glowStrength", title: "柔光强度", min: 0, max: 1, decimals: 2,
            get: { Double($0.glowStrength) }, set: { $0.glowStrength = Float($1) }),
        Row(key: "edgeSharpness", title: "边缘锐度", min: 0.35, max: 1.2, decimals: 2,
            get: { Double($0.edgeSharpness) }, set: { $0.edgeSharpness = Float($1) }),
        Row(key: "arrowOpacity", title: "箭头不透明度", min: 0.2, max: 1, decimals: 2,
            get: { Double($0.arrowOpacity) }, set: { $0.arrowOpacity = Float($1) }),
        Row(key: "speedTint", title: "越快越亮", min: 0, max: 1.5, decimals: 2,
            get: { Double($0.speedTint) }, set: { $0.speedTint = Float($1) }),
        Row(key: "slashAmount", title: "空间斩击", min: 0, max: 1.5, decimals: 2,
            get: { Double($0.slashAmount) }, set: { $0.slashAmount = Float($1) }),
        Row(key: "particleAmount", title: "火花粒子", min: 0, max: 2, decimals: 2,
            get: { Double($0.particleAmount) }, set: { $0.particleAmount = Float($1) }),
    ]

    func show(core: FluidCore) {
        self.core = core
        if let w = window {
            w.makeKeyAndOrderFront(nil)
            NSApp.activate(ignoringOtherApps: true)
            return
        }
        draft = core.config

        let w = NSWindow(contentRect: NSRect(x: 0, y: 0, width: 500, height: 660),
                         styleMask: [.titled, .closable],
                         backing: .buffered,
                         defer: false)
        w.title = "FluidCursor 调参"
        w.isReleasedWhenClosed = false
        w.delegate = self
        w.center()
        // 浮在最上层，并能出现在全屏应用所在的空间里
        w.level = .floating
        w.collectionBehavior = [.canJoinAllSpaces, .fullScreenAuxiliary]

        let content = NSView(frame: NSRect(x: 0, y: 0, width: 500, height: 660))
        w.contentView = content

        // 主题选择
        let themeLabel = NSTextField(labelWithString: "主题")
        themeLabel.frame = NSRect(x: 16, y: 612, width: 60, height: 20)
        content.addSubview(themeLabel)
        let popupBtn = NSPopUpButton(frame: NSRect(x: 80, y: 608, width: 300, height: 26))
        for p in ThemePreset.allCases { popupBtn.addItem(withTitle: p.displayName) }
        popupBtn.selectItem(at: ThemePreset.allCases.firstIndex(of: draft.preset) ?? 0)
        popupBtn.target = self
        popupBtn.action = #selector(themeChanged(_:))
        content.addSubview(popupBtn)
        popup = popupBtn

        var y = 570.0
        for row in rows {
            let label = NSTextField(labelWithString: row.title)
            label.frame = NSRect(x: 16, y: y + 2, width: 96, height: 18)
            content.addSubview(label)

            let value = Double(row.get(draft))
            let slider = NSSlider(value: value, minValue: row.min, maxValue: row.max, target: self, action: #selector(sliderChanged(_:)))
            slider.frame = NSRect(x: 118, y: y, width: 280, height: 22)
            slider.identifier = NSUserInterfaceItemIdentifier(row.key)
            slider.isContinuous = true
            content.addSubview(slider)
            sliders[row.key] = slider

            let vLabel = NSTextField(labelWithString: format(row, value))
            vLabel.frame = NSRect(x: 406, y: y + 2, width: 78, height: 18)
            vLabel.alignment = .right
            content.addSubview(vLabel)
            valueLabels[row.key] = vLabel
            y -= 34
        }

        let saveBtn = NSButton(title: "保存到 config.json", target: self, action: #selector(saveTapped))
        saveBtn.bezelStyle = .rounded
        saveBtn.frame = NSRect(x: 16, y: 16, width: 180, height: 30)
        content.addSubview(saveBtn)

        let resetBtn = NSButton(title: "恢复默认", target: self, action: #selector(resetTapped))
        resetBtn.bezelStyle = .rounded
        resetBtn.frame = NSRect(x: 210, y: 16, width: 120, height: 30)
        content.addSubview(resetBtn)

        let note = NSTextField(labelWithString: "拖动即时生效 · 保存后永久生效 · 关闭面板不影响后台")
        note.frame = NSRect(x: 16, y: 54, width: 470, height: 18)
        note.textColor = .secondaryLabelColor
        note.font = NSFont.systemFont(ofSize: 11)
        content.addSubview(note)

        window = w
        w.makeKeyAndOrderFront(nil)
        NSApp.activate(ignoringOtherApps: true)
    }

    private func format(_ row: Row, _ value: Double) -> String {
        return String(format: "%." + String(row.decimals) + "f", value)
    }

    @objc private func themeChanged(_ sender: NSPopUpButton) {
        let all = ThemePreset.allCases
        let idx = sender.indexOfSelectedItem
        guard idx >= 0 && idx < all.count else { return }
        draft.preset = all[idx]
        core?.applyLive(draft)
    }

    @objc private func sliderChanged(_ sender: NSSlider) {
        guard let key = sender.identifier?.rawValue,
              let row = rows.first(where: { $0.key == key }) else { return }
        let v = sender.doubleValue
        row.set(&draft, v)
        valueLabels[key]?.stringValue = format(row, v)
        core?.applyLive(draft)
    }

    @objc private func saveTapped() {
        core?.saveConfig(draft)
    }

    @objc private func resetTapped() {
        draft = AppConfig()
        draft.clampAll()
        core?.applyLive(draft)
        popup?.selectItem(at: ThemePreset.allCases.firstIndex(of: draft.preset) ?? 0)
        for row in rows {
            let v = Double(row.get(draft))
            sliders[row.key]?.doubleValue = v
            valueLabels[row.key]?.stringValue = format(row, v)
        }
    }

    func windowWillClose(_ notification: Notification) {
        window = nil
    }
}
