import AppKit
import CoreGraphics

final class FluidCore: NSObject {
    static var shared: FluidCore?

    let store = ConfigStore()
    let engine = MotionEngine()
    let hider = CursorHider()
    let tap = MouseTap()
    var renderer: FluidRenderer?
    var overlay: OverlayController?
    var menu: StatusMenuController?
    var tuner: TunerWindowController?
    var paused = false
    var frameTimer: Timer?
    var idleWatchTimer: Timer?
    var demoMode = false
    var demoRealInput = false
    var sampleCount = 0
    var maxSpeed: Float = 0
    var lastSnapshot = MotionSnapshot()
    var lastPolled = CGPoint(x: -1, y: -1)
    var lastMoveTime: Double = 0
    var lastRenderTime: Double = 0
    var demoStart: Double = 0
    var tickCount = 0
    var renderCount = 0
    var lastActive = false

    var config: AppConfig { store.config }
    var showArrow: Bool { config.hideSystemArrow && !paused }

    func start() {
        FluidCore.shared = self
        store.start { [weak self] _ in
            guard let self = self else { return }
            self.menu?.refresh()
            if self.paused { self.setPaused(false) }
        }
        guard let r = FluidRenderer() else {
            showFatal("Metal 初始化失败：无法创建设备或编译着色器。")
            return
        }
        renderer = r
        overlay = OverlayController(renderer: r)

        let menu = StatusMenuController()
        menu.install(core: self)
        self.menu = menu

        // 光标位置轮询驱动：CGEvent(source:) 不需要辅助功能权限，
        // 且位置是系统实时值（事件 tap 的 location 在批量投递时会拿到陈旧值，算不出速度）
        let pt = currentCursorPoint()
        engine.reset(x: Float(pt.x), y: Float(pt.y), now: CACurrentMediaTime())
        lastPolled = pt
        demoStart = CACurrentMediaTime()

        // 点击反馈：有权限时用 tap 拿按键状态（可选，纯增强）
        if MouseTap.hasAccessibility() {
            tap.onButton = { [weak self] down in
                DispatchQueue.main.async { self?.engine.setButton(down: down) }
            }
            _ = tap.start()
            tap.installHotKey()
        } else {
            tap.installHotKey()
        }

        installNotifications()

        ensureFrameTimer(1.0 / 60.0)
        writeStatus("driverStarted=true trusted=\(AXIsProcessTrusted())")
        if ProcessInfo.processInfo.arguments.contains("--debug") {
            let st = Timer.scheduledTimer(withTimeInterval: 2.0, repeats: true) { [weak self] _ in
                guard let self = self else { return }
                self.writeStatus("ticks=\(self.tickCount) renders=\(self.renderCount) idle=\(self.lastSnapshot.isIdle) active=\(self.lastActive) hidden=\(self.hider.hidden) cursorVisibleAfterHide=\(self.hider.lastVisibleAfterHide) morph=\(String(format: "%.2f", self.lastSnapshot.morph))")
            }
            RunLoop.main.add(st, forMode: .common)
        }
    }

    /// 全局快捷键 ⌃⌥M：InputTap 的 Carbon 回调只负责对 .fluidTogglePause 发通知，
    /// 必须在这里注册观察者才会真正调用 togglePause()。
    /// 屏幕参数变化（分辨率 / 缩放 / 主副屏排列 / 热插拔）：强制重建叠层。
    func installNotifications() {
        NotificationCenter.default.addObserver(self, selector: #selector(onTogglePauseNotification),
                                               name: .fluidTogglePause, object: nil)
        NotificationCenter.default.addObserver(forName: NSApplication.didChangeScreenParametersNotification,
                                               object: nil, queue: .main) { [weak self] _ in
            guard let self = self else { return }
            self.overlay?.rebuildScreensIfNeeded(force: true)
            if self.showArrow { self.hider.hide() }
        }
    }

    private func showFatal(_ msg: String) {
        let alert = NSAlert()
        alert.messageText = "FluidCursor 启动失败"
        alert.informativeText = msg
        alert.runModal()
        NSApp.terminate(nil)
    }

    func currentCursorPoint() -> CGPoint {
        if let e = CGEvent(source: nil) {
            return e.location
        }
        return NSEvent.mouseLocation
    }

    // MARK: frame loop
    private func ensureFrameTimer(_ interval: Double) {
        if frameTimer != nil && abs(frameTimer!.timeInterval - interval) < 1e-9 { return }
        frameTimer?.invalidate()
        let t = Timer(timeInterval: interval, repeats: true) { [weak self] _ in
            self?.tick()
        }
        RunLoop.main.add(t, forMode: .common)
        frameTimer = t
    }

    private func tick() {
        guard !paused else { return }
        let now = CACurrentMediaTime()
        tickCount += 1

        let p: CGPoint
        if demoMode && !demoRealInput {
            let t = now - demoStart
            let sz = NSScreen.screens[0].frame
            p = CGPoint(x: Double(sz.width) * 0.5 + 380.0 * sin(t * 2.6),
                        y: Double(sz.height) * 0.5 + 190.0 * sin(t * 4.1 + 1.0))
        } else {
            p = currentCursorPoint()
        }

        let dx = p.x - lastPolled.x
        let dy = p.y - lastPolled.y
        let moved = (dx * dx + dy * dy).squareRoot()
        if moved > 0.5 || demoMode {
            lastPolled = p
            lastMoveTime = now
            sampleCount += 1
            engine.pushSample(x: Float(p.x), y: Float(p.y), now: now)
        }

        let active = (now - lastMoveTime) < 0.4 || !lastSnapshot.isIdle
        lastActive = active
        if !active && (now - lastRenderTime) < 0.2 {
            return
        }
        renderFrame(now: now)
    }

    private func renderFrame(now: Double) {
        guard let overlay = overlay else { return }
        lastRenderTime = now
        renderCount += 1
        let snap = engine.step(now: now, cfg: config, showArrow: showArrow)
        lastSnapshot = snap
        maxSpeed = Swift.max(maxSpeed, snap.speed)
        overlay.rebuildScreensIfNeeded()
        overlay.update(snapshot: snap, showArrow: showArrow)
        if !overlay.isPresented { overlay.showWindows() }
        overlay.render()
        if showArrow {
            hider.keepHidden()
        } else {
            hider.show()
        }
    }

    func stopFrames() {
        frameTimer?.invalidate()
        frameTimer = nil
    }

    func writeStatus(_ line: String) {
        let path = "/tmp/fluidcursor-status.log"
        if !FileManager.default.fileExists(atPath: path) {
            try? "".write(toFile: path, atomically: true, encoding: .utf8)
        }
        if let h = FileHandle(forWritingAtPath: path) {
            h.seekToEndOfFile()
            h.write((line + "\n").data(using: .utf8)!)
            h.closeFile()
        }
    }

    // MARK: Pause / config
    @objc private func onTogglePauseNotification() {
        DispatchQueue.main.async { [weak self] in self?.togglePause() }
    }

    func togglePause() { setPaused(!paused) }

    func setPaused(_ p: Bool) {
        paused = p
        if p {
            stopFrames()
            overlay?.hideWindows()
            hider.show()
        } else {
            let pt = currentCursorPoint()
            lastPolled = pt
            engine.reset(x: Float(pt.x), y: Float(pt.y), now: CACurrentMediaTime())
            lastMoveTime = CACurrentMediaTime()
            if config.hideSystemArrow { hider.hide() }
            ensureFrameTimer(1.0 / 60.0)
            renderFrame(now: CACurrentMediaTime())
        }
        menu?.refresh()
    }

    func saveConfig(_ c: AppConfig) {
        store.save(c)
    }

    /// 调参面板拖动时实时生效（不写盘）
    func applyLive(_ c: AppConfig) {
        store.setLive(c)
        if paused { setPaused(false) }
    }

    func showTuner() {
        if tuner == nil { tuner = TunerWindowController() }
        tuner?.show(core: self)
    }
}

final class AppDelegate: NSObject, NSApplicationDelegate {
    var demoMode = false
    var demoRealInput = false

    func applicationDidFinishLaunching(_ notification: Notification) {
        let core = FluidCore()
        core.demoMode = demoMode
        core.demoRealInput = demoRealInput
        core.start()
        if ProcessInfo.processInfo.arguments.contains("--show-tuner") {
            DispatchQueue.main.asyncAfter(deadline: .now() + 0.4) { core.showTuner() }
        }
    }

    func applicationWillTerminate(_ notification: Notification) {
        FluidCore.shared?.hider.show()
        FluidCore.shared?.tap.stop()
    }
}
