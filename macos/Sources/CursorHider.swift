import Foundation
import AppKit
import CoreGraphics
import Darwin

typealias CursorVisibleFn = @convention(c) () -> Bool
typealias CGSHideCursorFn = @convention(c) (CGDirectDisplayID, Bool) -> Int32

/// macOS 上隐藏系统光标。要点（实测）：
/// 1) CGDisplayHideCursor 必须对**每一块活动屏**调用，只调主屏在副屏上无效；
/// 2) 系统（前台应用设置光标图时）会立刻把光标显示回来，所以必须**每帧重申**，
///    不能只在状态切换时调一次；
/// 3) 额外用 SkyLight 的 CGSHideCursor 压制，成功率更高（私有符号，缺失时自动跳过）。
final class CursorHider {
    private(set) var hidden = false
    private var counts: [CGDirectDisplayID: Int] = [:]
    private var nsHid = false
    private var cgsHide: CGSHideCursorFn?
    private(set) var lastVisibleAfterHide: Bool = true
    private let visibleFn: CursorVisibleFn?

    init() {
        let h = dlopen("/System/Library/Frameworks/CoreGraphics.framework/CoreGraphics", RTLD_NOW)
        if let s = dlsym(h, "CGCursorIsVisible") {
            visibleFn = unsafeBitCast(s, to: CursorVisibleFn.self)
        } else {
            visibleFn = nil
        }
        if let s = dlsym(h, "CGSHideCursor") {
            cgsHide = unsafeBitCast(s, to: CGSHideCursorFn.self)
        }
    }

    private func activeDisplays() -> [CGDirectDisplayID] {
        var count: UInt32 = 0
        CGGetActiveDisplayList(0, nil, &count)
        guard count > 0 else { return [CGMainDisplayID()] }
        var ids = [CGDirectDisplayID](repeating: 0, count: Int(count))
        var real: UInt32 = 0
        CGGetActiveDisplayList(count, &ids, &real)
        return Array(ids.prefix(Int(real)))
    }

    /// CGDisplayHideCursor 是引用计数的：每次调用都要配一次 CGDisplayShowCursor 才恢复。
    /// keepHidden() 每帧都调，如果无条件累加，跑久了挂起计数会涨到几十万，show() 时既卡顿
    /// 又可能因为中途被系统重置而恢复失败。这里做去重 + 封顶：首次隐藏计 1 次；之后只有
    /// 可见性探针报告光标又被系统显示出来时，才补一次（总数不超过 maxPending）。
    static let maxPending = 32

    func hide() {
        let visibleAgain = visibleFn?() ?? false
        for d in activeDisplays() {
            let pending = counts[d] ?? 0
            if pending == 0 || (visibleAgain && pending < CursorHider.maxPending) {
                CGDisplayHideCursor(d)
                counts[d] = pending + 1
            }
            if let fn = cgsHide {
                _ = fn(d, true)
            }
        }
        if !nsHid {
            NSCursor.hide()
            nsHid = true
        }
        hidden = true
    }

    /// 每帧调用：把被系统重新显示出来的光标再压回去
    /// 注意不能写成 `guard hidden else { return }`——首次调用时 hidden 还是 false，
    /// 那样就永远进不去，光标一次都不会被隐藏。
    func keepHidden() {
        hide()
        if let v = visibleFn {
            lastVisibleAfterHide = v()
        }
    }

    var isCursorVisible: Bool {
        return visibleFn?() ?? true
    }

    /// 当前未配对的 CGDisplayHideCursor 挂起计数总和（诊断/自检用）
    var pendingHideTotal: Int {
        return counts.values.reduce(0, +)
    }

    func show() {
        for d in activeDisplays() {
            if let fn = cgsHide {
                _ = fn(d, false)
            }
            let n = Swift.max(0, counts[d] ?? 0)
            var i = 0
            while i < n {
                CGDisplayShowCursor(d)
                i += 1
            }
        }
        counts.removeAll()
        if nsHid {
            NSCursor.unhide()
            nsHid = false
        }
        hidden = false
    }
}
