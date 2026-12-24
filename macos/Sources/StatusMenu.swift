import AppKit

final class StatusMenuController: NSObject {
    private var statusItem: NSStatusItem?
    weak var core: FluidCore?

    func install(core: FluidCore) {
        self.core = core
        let item = NSStatusBar.system.statusItem(withLength: NSStatusItem.variableLength)
        if let button = item.button {
            if let img = NSImage(systemSymbolName: "cursorarrow.motionlines", accessibilityDescription: "FluidCursor") {
                button.image = img
            } else {
                button.title = "△"
            }
        }
        let menu = NSMenu()
        menu.delegate = self
        item.menu = menu
        item.isVisible = true
        statusItem = item
        if ProcessInfo.processInfo.arguments.contains("--debug") {
            DispatchQueue.main.asyncAfter(deadline: .now() + 2) {
                let ok = item.button != nil
                let frame = item.button?.window?.frame ?? .zero
                print("statusItem button=\(ok) visible=\(item.isVisible) frame=\(frame)\n", to: &statusLogStream)
            }
        }
    }

    func refresh() {
        guard let core = core, let item = statusItem else { return }
        guard let menu = item.menu else { return }
        menu.removeAllItems()

        let status = core.paused ? "⏸ 已暂停" : "✓ 运行中"
        let s = NSMenuItem(title: status, action: nil, keyEquivalent: "")
        s.isEnabled = false
        menu.addItem(s)
        menu.addItem(.separator())

        let pause = NSMenuItem(title: core.paused ? "恢复效果" : "暂停效果",
                               action: #selector(togglePause), keyEquivalent: "m")
        pause.keyEquivalentModifierMask = [.control, .option]
        pause.target = self
        menu.addItem(pause)

        let themeItem = NSMenuItem(title: "主题", action: nil, keyEquivalent: "")
        let themeMenu = NSMenu()
        for p in ThemePreset.allCases {
            let mi = NSMenuItem(title: p.displayName, action: #selector(setPreset(_:)), keyEquivalent: "")
            mi.target = self
            mi.representedObject = p.rawValue
            mi.state = core.config.preset == p ? .on : .off
            themeMenu.addItem(mi)
        }
        themeItem.submenu = themeMenu
        menu.addItem(themeItem)

        let hide = NSMenuItem(title: "隐藏系统箭头（自绘光标）",
                              action: #selector(toggleHideArrow), keyEquivalent: "")
        hide.target = self
        hide.state = core.config.hideSystemArrow ? .on : .off
        menu.addItem(hide)

        menu.addItem(.separator())
        let tunerItem = NSMenuItem(title: "调参面板…",
                                   action: #selector(openTuner), keyEquivalent: "t")
        tunerItem.target = self
        menu.addItem(tunerItem)

        let cfgItem = NSMenuItem(title: "打开配置文件 (config.json)",
                                 action: #selector(openConfig), keyEquivalent: "")
        cfgItem.target = self
        menu.addItem(cfgItem)

        let cursorItem = NSMenuItem(title: "恢复系统光标（应急）",
                                    action: #selector(restoreCursor), keyEquivalent: "")
        cursorItem.target = self
        menu.addItem(cursorItem)


        menu.addItem(.separator())
        let quit = NSMenuItem(title: "退出 FluidCursor", action: #selector(quit), keyEquivalent: "q")
        quit.target = self
        menu.addItem(quit)
    }

    @objc func togglePause() { core?.togglePause() }

    @objc func setPreset(_ sender: NSMenuItem) {
        guard let raw = sender.representedObject as? String,
              let p = ThemePreset(rawValue: raw), let core = core else { return }
        var c = core.config
        c.preset = p
        core.saveConfig(c)
    }

    @objc func toggleHideArrow() {
        guard let core = core else { return }
        var c = core.config
        c.hideSystemArrow.toggle()
        core.saveConfig(c)
    }

    @objc func openTuner() {
        core?.showTuner()
    }

    @objc func openConfig() {
        NSWorkspace.shared.open(ConfigStore.fileURL)
    }

    @objc func restoreCursor() {
        guard let core = core else { return }
        // 顺序有讲究：
        // 1) 先关「隐藏系统箭头」并落盘（此刻还没暂停，热加载回调不会自动恢复特效）；
        // 2) 再暂停特效停掉帧循环——否则下一帧 keepHidden() 会立刻把光标又藏回去；
        // 3) 最后还原系统光标。
        if core.config.hideSystemArrow {
            var c = core.config
            c.hideSystemArrow = false
            core.saveConfig(c)
        }
        core.setPaused(true)
        core.hider.show()
    }

    @objc func openAccessibility() {
        let url = URL(string: "x-apple.systempreferences:com.apple.preference.security?Privacy_Accessibility")!
        NSWorkspace.shared.open(url)
    }

    @objc func quit() {
        NSApp.terminate(nil)
    }
}

extension StatusMenuController: NSMenuDelegate {
    func menuWillOpen(_ menu: NSMenu) { refresh() }
}
