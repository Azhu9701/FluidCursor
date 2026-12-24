import Foundation
import simd

enum ThemePreset: String, CaseIterable {
    case mist, skydive, obsidian, pure
    case neon, aurora, ember, cyber, prism, nebula

    var displayName: String {
        switch self {
        case .mist: return "极简雾白"
        case .skydive: return "Skydive 冰蓝清透"
        case .obsidian: return "墨曜暗灰 (高对比)"
        case .pure: return "极轻幽影 (深色专注)"
        case .neon: return "霓虹品红 (赛博)"
        case .aurora: return "极光青蓝 (流动)"
        case .ember: return "熔金余烬 (暖)"
        case .cyber: return "赛博青洋红 (硬科技)"
        case .prism: return "棱镜彩虹 (渐变)"
        case .nebula: return "星云紫粉 (梦幻)"
        }
    }
}

struct ThemeColors {
    var arrowFill: SIMD4<Float> = SIMD4<Float>(1, 1, 1, 1)
    var arrowRim: SIMD4<Float> = SIMD4<Float>(0, 0, 0, 0)
    var arrowShadow: SIMD4<Float> = SIMD4<Float>(0, 0, 0, 0)
    var trailCore: SIMD4<Float> = SIMD4<Float>(1, 1, 1, 1)
    var trailEdge: SIMD4<Float> = SIMD4<Float>(0, 0, 0, 0)
    /// 拖尾末端颜色：从 trailCore 渐变到 trailCoreEnd（沿长度）
    var trailCoreEnd: SIMD4<Float> = SIMD4<Float>(1, 1, 1, 1)
    var trailEdgeEnd: SIMD4<Float> = SIMD4<Float>(0, 0, 0, 0)
    /// 发光强度 0=普通 1=强发光（加宽外晕）
    var glowMode: Float = 0
    /// 速度分级配色：越快越往这个「白热色」上混合
    var trailHot: SIMD4<Float> = SIMD4<Float>(1, 1, 1, 1)
    /// 主题级拖尾粗细系数（1 = 跟随全局 trailWidth）
    var trailWidthScale: Float = 1.0
    var trailAlphaScale: Float = 1.0
    var glowBoost: Float = 0.0
}

func clampf(_ v: Float, _ lo: Float, _ hi: Float) -> Float {
    return Swift.min(Swift.max(v, lo), hi)
}

struct AppConfig {
    var preset: ThemePreset = .mist
    var arrowSize: Float = 22.0
    var trailWidth: Float = 10.5
    var trailDurationMs: Float = 175.0
    var trailOpacity: Float = 0.42
    var arrowOpacity: Float = 0.94
    var morphStartSpeed: Float = 240.0
    var morphFullSpeed: Float = 1050.0
    var morphInMs: Float = 42.0
    var morphOutMs: Float = 105.0
    /// macOS 26/27 上后台进程无法用公开接口隐藏系统光标（CGDisplayHideCursor 返回成功但实际无效），
    /// 因此默认只叠加拖尾（overlay 模式）；改成 true 会尝试自绘光标 + 隐藏原生箭头。
    var hideSystemArrow: Bool = false
    var pauseInFullscreen: Bool = true
    var clickPulse: Bool = true
    var glowStrength: Float = 0.18
    /// 边缘锐度：越小越锐（0.35 极锐 / 1.2 最柔）
    var edgeSharpness: Float = 0.5
    /// 速度分级配色强度：0 = 关闭（与之前版本一致），越大越快越亮，建议 0.6~1.2
    var speedTint: Float = 0.8
    /// 空间斩击刀光强度：0 = 关闭，1 = 默认，1.5 = 更夸张（只在高速出现）
    var slashAmount: Float = 1.0
    /// 火花粒子强度：0 = 关闭，1 = 默认，2 = 更密
    var particleAmount: Float = 0.7

    func theme() -> ThemeColors {
        var t = ThemeColors()
        switch preset {
        case .mist:
            t.arrowFill = SIMD4<Float>(0.89, 0.91, 0.95, arrowOpacity)
            t.arrowRim = SIMD4<Float>(0.20, 0.23, 0.30, 0.56)
            t.arrowShadow = SIMD4<Float>(0.04, 0.05, 0.08, 0.32)
            t.trailCore = SIMD4<Float>(0.66, 0.70, 0.76, 1.0)
            t.trailEdge = SIMD4<Float>(0.16, 0.19, 0.25, 0.22)
            t.trailAlphaScale = 1.0
            t.trailHot = SIMD4<Float>(1.00, 1.00, 1.00, 1.0)
            t.trailWidthScale = 1.00
            t.glowBoost = glowStrength
        case .skydive:
            t.arrowFill = SIMD4<Float>(0.95, 0.98, 1.00, arrowOpacity)
            t.arrowRim = SIMD4<Float>(0.28, 0.64, 0.98, 0.82)
            t.arrowShadow = SIMD4<Float>(0.18, 0.56, 0.98, 0.42)
            t.trailCore = SIMD4<Float>(0.72, 0.89, 1.00, 1.0)
            t.trailEdge = SIMD4<Float>(0.22, 0.62, 1.00, 0.48)
            t.trailAlphaScale = 1.25
            t.trailHot = SIMD4<Float>(0.88, 0.97, 1.00, 1.0)
            t.trailWidthScale = 1.00
            t.glowBoost = Swift.max(glowStrength, 0.42)
        case .obsidian:
            t.arrowFill = SIMD4<Float>(0.13, 0.14, 0.18, Swift.min(1.0, arrowOpacity + 0.04))
            t.arrowRim = SIMD4<Float>(0.96, 0.97, 1.00, 0.90)
            t.arrowShadow = SIMD4<Float>(0.02, 0.03, 0.06, 0.34)
            t.trailCore = SIMD4<Float>(0.26, 0.29, 0.36, 1.0)
            t.trailEdge = SIMD4<Float>(0.90, 0.93, 0.98, 0.34)
            t.trailAlphaScale = 1.15
            t.trailHot = SIMD4<Float>(1.00, 1.00, 1.00, 1.0)
            t.trailWidthScale = 0.95
            t.glowBoost = glowStrength * 0.6
        case .pure:
            t.arrowFill = SIMD4<Float>(0.82, 0.84, 0.88, Swift.min(arrowOpacity, 0.82))
            t.arrowRim = SIMD4<Float>(0.98, 0.99, 1.00, 0.28)
            t.arrowShadow = SIMD4<Float>(0.02, 0.03, 0.05, 0.22)
            t.trailCore = SIMD4<Float>(0.76, 0.79, 0.84, 1.0)
            t.trailEdge = SIMD4<Float>(0.08, 0.10, 0.14, 0.10)
            t.trailAlphaScale = 0.62
            t.trailHot = SIMD4<Float>(0.96, 0.98, 1.00, 1.0)
            t.trailWidthScale = 0.92
            t.glowBoost = glowStrength * 0.45
        case .neon:
            t.arrowFill = SIMD4<Float>(1.0, 0.55, 0.92, arrowOpacity)
            t.arrowRim = SIMD4<Float>(1.0, 0.30, 0.75, 0.85)
            t.arrowShadow = SIMD4<Float>(0.85, 0.10, 0.55, 0.40)
            t.trailCore = SIMD4<Float>(1.00, 0.35, 0.80, 1.0)
            t.trailCoreEnd = SIMD4<Float>(0.50, 0.30, 1.00, 1.0)
            t.trailEdge = SIMD4<Float>(1.00, 0.45, 0.90, 0.55)
            t.trailEdgeEnd = SIMD4<Float>(0.55, 0.40, 1.00, 0.55)
            t.trailAlphaScale = 1.35
            t.trailHot = SIMD4<Float>(1.00, 0.82, 1.00, 1.0)
            t.trailWidthScale = 0.72
            t.glowBoost = Swift.max(glowStrength, 0.55)
            t.glowMode = 1.0
        case .aurora:
            t.arrowFill = SIMD4<Float>(0.85, 1.0, 0.97, arrowOpacity)
            t.arrowRim = SIMD4<Float>(0.30, 0.95, 0.80, 0.80)
            t.arrowShadow = SIMD4<Float>(0.15, 0.85, 0.70, 0.36)
            t.trailCore = SIMD4<Float>(0.40, 1.00, 0.82, 1.0)
            t.trailCoreEnd = SIMD4<Float>(0.35, 0.55, 1.00, 1.0)
            t.trailEdge = SIMD4<Float>(0.30, 0.95, 0.85, 0.50)
            t.trailEdgeEnd = SIMD4<Float>(0.40, 0.60, 1.00, 0.50)
            t.trailAlphaScale = 1.25
            t.trailHot = SIMD4<Float>(0.82, 1.00, 0.97, 1.0)
            t.trailWidthScale = 0.84
            t.glowBoost = Swift.max(glowStrength, 0.45)
            t.glowMode = 1.0
        case .ember:
            t.arrowFill = SIMD4<Float>(1.0, 0.92, 0.80, arrowOpacity)
            t.arrowRim = SIMD4<Float>(1.0, 0.62, 0.28, 0.85)
            t.arrowShadow = SIMD4<Float>(1.0, 0.40, 0.10, 0.35)
            t.trailCore = SIMD4<Float>(1.00, 0.82, 0.40, 1.0)
            t.trailCoreEnd = SIMD4<Float>(1.00, 0.28, 0.08, 1.0)
            t.trailEdge = SIMD4<Float>(1.00, 0.55, 0.15, 0.48)
            t.trailEdgeEnd = SIMD4<Float>(0.85, 0.18, 0.05, 0.48)
            t.trailAlphaScale = 1.20
            t.trailHot = SIMD4<Float>(1.00, 0.96, 0.78, 1.0)
            t.trailWidthScale = 0.86
            t.glowBoost = Swift.max(glowStrength, 0.42)
            t.glowMode = 1.0
        case .cyber:
            t.arrowFill = SIMD4<Float>(0.90, 1.0, 1.0, arrowOpacity)
            t.arrowRim = SIMD4<Float>(0.15, 1.00, 1.00, 0.90)
            t.arrowShadow = SIMD4<Float>(0.10, 0.95, 1.00, 0.40)
            t.trailCore = SIMD4<Float>(0.25, 1.00, 1.00, 1.0)
            t.trailCoreEnd = SIMD4<Float>(0.95, 0.25, 1.00, 1.0)
            t.trailEdge = SIMD4<Float>(0.20, 1.00, 1.00, 0.58)
            t.trailEdgeEnd = SIMD4<Float>(1.00, 0.30, 0.95, 0.58)
            t.trailAlphaScale = 1.30
            t.trailHot = SIMD4<Float>(0.88, 1.00, 1.00, 1.0)
            t.trailWidthScale = 0.72
            t.glowBoost = Swift.max(glowStrength, 0.60)
            t.glowMode = 1.0
        case .prism:
            t.arrowFill = SIMD4<Float>(1.0, 0.97, 0.92, arrowOpacity)
            t.arrowRim = SIMD4<Float>(1.0, 0.55, 0.35, 0.80)
            t.arrowShadow = SIMD4<Float>(0.60, 0.30, 1.00, 0.40)
            t.trailCore = SIMD4<Float>(1.00, 0.35, 0.35, 1.0)
            t.trailCoreEnd = SIMD4<Float>(0.30, 0.85, 1.00, 1.0)
            t.trailEdge = SIMD4<Float>(1.00, 0.55, 0.30, 0.50)
            t.trailEdgeEnd = SIMD4<Float>(0.40, 0.75, 1.00, 0.50)
            t.trailAlphaScale = 1.28
            t.trailHot = SIMD4<Float>(1.00, 0.99, 0.95, 1.0)
            t.trailWidthScale = 0.78
            t.glowBoost = Swift.max(glowStrength, 0.50)
            t.glowMode = 1.0
        case .nebula:
            t.arrowFill = SIMD4<Float>(0.95, 0.90, 1.0, arrowOpacity)
            t.arrowRim = SIMD4<Float>(0.70, 0.40, 1.00, 0.85)
            t.arrowShadow = SIMD4<Float>(0.55, 0.25, 0.95, 0.40)
            t.trailCore = SIMD4<Float>(0.70, 0.42, 1.00, 1.0)
            t.trailCoreEnd = SIMD4<Float>(1.00, 0.48, 0.78, 1.0)
            t.trailEdge = SIMD4<Float>(0.65, 0.40, 1.00, 0.50)
            t.trailEdgeEnd = SIMD4<Float>(1.00, 0.50, 0.80, 0.50)
            t.trailAlphaScale = 1.20
            t.trailHot = SIMD4<Float>(1.00, 0.90, 1.00, 1.0)
            t.trailWidthScale = 0.84
            t.glowBoost = Swift.max(glowStrength, 0.50)
            t.glowMode = 1.0
        }
        return t
    }

    mutating func clampAll() {
        arrowSize = clampf(arrowSize, 12, 56)
        trailWidth = clampf(trailWidth, 3, 32)
        trailDurationMs = clampf(trailDurationMs, 60, 600)
        trailOpacity = clampf(trailOpacity, 0.05, 1.0)
        arrowOpacity = clampf(arrowOpacity, 0.2, 1.0)
        morphStartSpeed = clampf(morphStartSpeed, 40, 1200)
        morphFullSpeed = clampf(morphFullSpeed, morphStartSpeed + 120, 4000)
        morphInMs = clampf(morphInMs, 15, 300)
        morphOutMs = clampf(morphOutMs, 30, 500)
        glowStrength = clampf(glowStrength, 0.0, 1.0)
        edgeSharpness = clampf(edgeSharpness, 0.35, 1.2)
        speedTint = clampf(speedTint, 0.0, 1.5)
        slashAmount = clampf(slashAmount, 0.0, 1.5)
        particleAmount = clampf(particleAmount, 0.0, 2.0)
    }

    static func jsonString(_ c: AppConfig) -> String {
        var s = "{\n"
        s += "  \"preset\": \"" + c.preset.rawValue + "\",\n"
        s += "  \"arrowSize\": " + String(format: "%.2f", c.arrowSize) + ",\n"
        s += "  \"trailWidth\": " + String(format: "%.2f", c.trailWidth) + ",\n"
        s += "  \"trailDurationMs\": " + String(format: "%.2f", c.trailDurationMs) + ",\n"
        s += "  \"trailOpacity\": " + String(format: "%.2f", c.trailOpacity) + ",\n"
        s += "  \"arrowOpacity\": " + String(format: "%.2f", c.arrowOpacity) + ",\n"
        s += "  \"morphStartSpeed\": " + String(format: "%.2f", c.morphStartSpeed) + ",\n"
        s += "  \"morphFullSpeed\": " + String(format: "%.2f", c.morphFullSpeed) + ",\n"
        s += "  \"morphInMs\": " + String(format: "%.2f", c.morphInMs) + ",\n"
        s += "  \"morphOutMs\": " + String(format: "%.2f", c.morphOutMs) + ",\n"
        s += "  \"hideSystemArrow\": " + (c.hideSystemArrow ? "true" : "false") + ",\n"
        s += "  \"pauseInFullscreen\": " + (c.pauseInFullscreen ? "true" : "false") + ",\n"
        s += "  \"clickPulse\": " + (c.clickPulse ? "true" : "false") + ",\n"
        s += "  \"glowStrength\": " + String(format: "%.2f", c.glowStrength) + ",\n"
        s += "  \"edgeSharpness\": " + String(format: "%.2f", c.edgeSharpness) + ",\n"
        s += "  \"speedTint\": " + String(format: "%.2f", c.speedTint) + ",\n"
        s += "  \"slashAmount\": " + String(format: "%.2f", c.slashAmount) + ",\n"
        s += "  \"particleAmount\": " + String(format: "%.2f", c.particleAmount) + "\n"
        s += "}\n"
        return s
    }
}

final class ConfigStore {
    /// 仅测试用：指向临时目录，避免验证 watcher 时动到真实配置
    static var supportDirOverride: URL?
    static var supportDir: URL {
        if let o = supportDirOverride { return o }
        let base = FileManager.default.urls(for: .applicationSupportDirectory, in: .userDomainMask).first
            ?? URL(fileURLWithPath: NSHomeDirectory()).appendingPathComponent("Library/Application Support")
        return base.appendingPathComponent("FluidCursor", isDirectory: true)
    }
    static var fileURL: URL { supportDir.appendingPathComponent("config.json") }

    private(set) var config = AppConfig()
    private var source: DispatchSourceFileSystemObject?
    private var fileSource: DispatchSourceFileSystemObject?
    private var onChange: ((AppConfig) -> Void)?

    func start(onChange: @escaping (AppConfig) -> Void) {
        self.onChange = onChange
        let fm = FileManager.default
        try? fm.createDirectory(at: ConfigStore.supportDir, withIntermediateDirectories: true)
        if !fm.fileExists(atPath: ConfigStore.fileURL.path) {
            writeTemplate()
        }
        config = load()
        watchDirectory()
        watchFile()
    }

    /// 读盘并把最新配置广播出去（目录事件 / 文件事件共用）
    private func reloadAndNotify() {
        let reloaded = load()
        self.config = reloaded
        self.onChange?(reloaded)
    }

    private func writeTemplate() {
        try? AppConfig.jsonString(AppConfig()).write(to: ConfigStore.fileURL, atomically: true, encoding: .utf8)
    }

    func load() -> AppConfig {
        var c = AppConfig()
        guard let data = try? Data(contentsOf: ConfigStore.fileURL),
              let obj = try? JSONSerialization.jsonObject(with: data) as? [String: Any] else {
            return c
        }
        if let p = obj["preset"] as? String, let preset = ThemePreset(rawValue: p.lowercased()) {
            c.preset = preset
        }
        func f(_ key: String, _ fallback: Float) -> Float {
            if let n = obj[key] as? NSNumber { return n.floatValue }
            if let s = obj[key] as? String, let v = Float(s) { return v }
            return fallback
        }
        func b(_ key: String, _ fallback: Bool) -> Bool {
            if let n = obj[key] as? NSNumber { return n.boolValue }
            if let v = obj[key] as? Bool { return v }
            return fallback
        }
        c.arrowSize = f("arrowSize", c.arrowSize)
        c.trailWidth = f("trailWidth", c.trailWidth)
        c.trailDurationMs = f("trailDurationMs", c.trailDurationMs)
        c.trailOpacity = f("trailOpacity", c.trailOpacity)
        c.arrowOpacity = f("arrowOpacity", c.arrowOpacity)
        c.morphStartSpeed = f("morphStartSpeed", c.morphStartSpeed)
        c.morphFullSpeed = f("morphFullSpeed", c.morphFullSpeed)
        c.morphInMs = f("morphInMs", c.morphInMs)
        c.morphOutMs = f("morphOutMs", c.morphOutMs)
        c.hideSystemArrow = b("hideSystemArrow", c.hideSystemArrow)
        c.pauseInFullscreen = b("pauseInFullscreen", c.pauseInFullscreen)
        c.clickPulse = b("clickPulse", c.clickPulse)
        c.glowStrength = f("glowStrength", c.glowStrength)
        c.edgeSharpness = f("edgeSharpness", c.edgeSharpness)
        c.speedTint = f("speedTint", c.speedTint)
        c.slashAmount = f("slashAmount", c.slashAmount)
        c.particleAmount = f("particleAmount", c.particleAmount)
        c.clampAll()
        return c
    }

    /// 只更新内存里的配置（调参面板实时预览用，不落盘）
    func setLive(_ c: AppConfig) {
        config = c
    }

    func save(_ c: AppConfig) {
        config = c
        try? AppConfig.jsonString(c).write(to: ConfigStore.fileURL, atomically: true, encoding: .utf8)
    }

    private func watchDirectory() {
        let dir = ConfigStore.supportDir
        let fd = open(dir.path, O_EVTONLY)
        guard fd >= 0 else { return }
        let src = DispatchSource.makeFileSystemObjectSource(fileDescriptor: fd, eventMask: [.write], queue: .main)
        src.setEventHandler { [weak self] in
            self?.reloadAndNotify()
        }
        src.setCancelHandler { close(fd) }
        src.resume()
        source = src
    }

    /// 监听 config.json 文件本身：只盯目录 vnode 时，编辑器对已存在文件的原地写入
    /// （write(2) / truncate 后写入）不会改变目录项，事件不会到达。文件级 vnode
    /// 能收到 .write / .extend；原子替换（tmp + rename）则表现为旧 inode 的
    /// .delete / .rename / .link，收到后要把监听重挂到新文件上。
    private func watchFile() {
        if fileSource != nil {
            fileSource?.cancel()
            fileSource = nil
        }
        let path = ConfigStore.fileURL.path
        let fd = open(path, O_EVTONLY)
        guard fd >= 0 else { return }
        let src = DispatchSource.makeFileSystemObjectSource(fileDescriptor: fd,
                                                             eventMask: [.write, .extend, .delete, .rename, .link],
                                                             queue: .main)
        src.setEventHandler { [weak self] in
            guard let self = self else { return }
            let events = src.data
            let replaced = !events.intersection([.delete, .rename, .link]).isEmpty
            self.reloadAndNotify()
            if replaced {
                // 原子替换后旧 fd 指向已删除 inode，重挂到新文件
                self.watchFile()
            }
        }
        src.setCancelHandler { close(fd) }
        src.resume()
        fileSource = src
    }

    deinit {
        source?.cancel()
        fileSource?.cancel()
    }
}
