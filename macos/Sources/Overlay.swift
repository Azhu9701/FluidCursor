import AppKit
import Metal

final class OverlayView: NSView {
    override var isFlipped: Bool { false }
    override var wantsUpdateLayer: Bool { true }

    override init(frame frameRect: NSRect) {
        super.init(frame: frameRect)
        wantsLayer = true
    }

    required init?(coder: NSCoder) {
        super.init(coder: coder)
        wantsLayer = true
    }

    override func makeBackingLayer() -> CALayer {
        let l = CAMetalLayer()
        l.isOpaque = false
        return l
    }

    var metalLayer: CAMetalLayer? { layer as? CAMetalLayer }

    func configure(device: MTLDevice, scale: CGFloat, size: CGSize) {
        wantsLayer = true
        guard let l = metalLayer else { return }
        l.device = device
        l.pixelFormat = .bgra8Unorm
        l.isOpaque = false
        l.contentsScale = scale
        l.framebufferOnly = true
        l.drawableSize = CGSize(width: size.width * scale, height: size.height * scale)
    }
}

final class ScreenOverlay {
    let displayID: CGDirectDisplayID
    let window: NSWindow
    let view: OverlayView
    let originGlobal: CGPoint   // global CG point (y down) of window top-left, in points
    let scale: CGFloat

    init(screen: NSScreen, device: MTLDevice) {
        let mainFrame = NSScreen.screens[0].frame
        let frame = screen.frame
        displayID = screen.deviceDescription[NSDeviceDescriptionKey("NSScreenNumber")] as? CGDirectDisplayID ?? 0
        originGlobal = CGPoint(x: frame.minX, y: mainFrame.maxY - frame.maxY)
        scale = screen.backingScaleFactor

        // 注意：带 screen: 的初始化把 contentRect 解释成该屏的坐标系，
        // 必须传屏内坐标（origin 归零），否则多屏会按屏原点再叠加一次导致窗口跑偏
        window = NSWindow(contentRect: NSRect(x: 0, y: 0, width: frame.width, height: frame.height),
                          styleMask: [.borderless],
                          backing: .buffered,
                          defer: false,
                          screen: screen)
        window.isOpaque = false
        window.backgroundColor = .clear
        window.hasShadow = false
        window.ignoresMouseEvents = true
        window.level = NSWindow.Level(rawValue: Int(CGWindowLevelForKey(.screenSaverWindow)))
        window.collectionBehavior = [.canJoinAllSpaces, .fullScreenAuxiliary, .stationary, .ignoresCycle]
        window.isReleasedWhenClosed = false

        view = OverlayView(frame: NSRect(x: 0, y: 0, width: frame.width, height: frame.height))
        window.contentView = view
        view.configure(device: device, scale: scale, size: CGSize(width: frame.width, height: frame.height))
    }

    var drawableSize: CGSize {
        guard let l = view.metalLayer else { return .zero }
        return l.drawableSize
    }
}

final class OverlayController {
    let renderer: FluidRenderer
    private(set) var overlays: [ScreenOverlay] = []
    private var latest: MotionSnapshot = MotionSnapshot()
    private var showArrow = true
    private let lock = NSLock()

    init(renderer: FluidRenderer) {
        self.renderer = renderer
    }

    /// 强制重建所有 overlay 窗口（授权后 / 连续拿不到 drawable 时自愈）
    func rebuildNow() {
        for o in overlays {
            o.window.orderOut(nil)
            o.window.contentView = nil
        }
        overlays.removeAll()
        nilDrawables = 0
        rebuildScreensIfNeeded(force: true)
    }

    private var nilDrawables = 0
    private var lastSignatures: [String] = []

    /// 叠层依赖的屏幕参数指纹：displayID + 全局 frame + 缩放 + 是否主屏 + 屏序。
    /// 只比 ID 集合会漏掉分辨率 / 缩放 / 主副屏排列变化（同一块屏换了缩放不会增删 ID）。
    private func signature(of s: NSScreen, index: Int, mainID: CGDirectDisplayID) -> String {
        let id = s.deviceDescription[NSDeviceDescriptionKey("NSScreenNumber")] as? CGDirectDisplayID ?? 0
        let f = s.frame
        let scale = s.backingScaleFactor
        return "\(id)|\(Int(f.origin.x.rounded())),\(Int(f.origin.y.rounded())),\(Int(f.width.rounded())),\(Int(f.height.rounded()))|\(String(format: "%.2f", scale))|\(id == mainID ? 1 : 0)|\(index)"
    }

    func rebuildScreensIfNeeded(force: Bool = false) {
        let screens = NSScreen.screens
        let mainID = CGMainDisplayID()
        let sigs = screens.enumerated().map { signature(of: $0.element, index: $0.offset, mainID: mainID) }
        guard force || sigs != lastSignatures else { return }
        lastSignatures = sigs
        for o in overlays {
            o.window.orderOut(nil)
            o.window.contentView = nil
        }
        overlays = screens.map { ScreenOverlay(screen: $0, device: renderer.device) }
    }

    func update(snapshot: MotionSnapshot, showArrow: Bool) {
        lock.lock()
        latest = snapshot
        self.showArrow = showArrow
        lock.unlock()
    }

    func showWindows() {
        for o in overlays {
            o.window.orderFrontRegardless()
        }
    }

    func hideWindows() {
        for o in overlays {
            o.window.orderOut(nil)
        }
    }

    var isPresented: Bool {
        overlays.contains { $0.window.isVisible }
    }

    /// Renders the latest snapshot into every screen overlay. Called on the main thread.
    func render() {
        rebuildScreensIfNeeded()
        lock.lock()
        let snap = latest
        let arrow = showArrow
        lock.unlock()
        guard FluidCore.shared != nil else { return }
        let core = FluidCore.shared!
        let cfg = core.config
        let theme = cfg.theme()
        for o in overlays {
            guard let layer = o.view.metalLayer else { continue }
            guard let drawable = layer.nextDrawable() else {
                nilDrawables += 1
                if nilDrawables > 240 {
                    nilDrawables = 0
                    DispatchQueue.main.async { [weak self] in self?.rebuildNow() }
                }
                continue
            }
            nilDrawables = 0
            let size = layer.drawableSize
            let u = renderer.uniforms(snapshot: snap,
                                      config: cfg,
                                      theme: theme,
                                      originGlobal: o.originGlobal,
                                      drawableSize: size,
                                      scale: o.scale,
                                      showArrow: arrow)
            let pass = MTLRenderPassDescriptor()
            pass.colorAttachments[0].texture = drawable.texture
            pass.colorAttachments[0].loadAction = .clear
            pass.colorAttachments[0].storeAction = .store
            pass.colorAttachments[0].clearColor = MTLClearColor(red: 0, green: 0, blue: 0, alpha: 0)
            renderer.draw(into: pass, drawable: drawable, uniforms: u)
        }
    }
}
