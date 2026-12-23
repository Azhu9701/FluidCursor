import Foundation
import CoreGraphics

let kRestAngleRad: Float = -2.02458

struct TrailNode {
    var x: Float = 0
    var y: Float = 0
    var radius: Float = 0
    var alpha: Float = 0
}

struct MotionSnapshot {
    var headX: Float = 0
    var headY: Float = 0
    var morph: Float = 0
    var arrowAngle: Float = kRestAngleRad
    var speed: Float = 0
    var trailVis: Float = 0
    var clickScale: Float = 1
    /// 急停闪光进度（0 = 无，0..1 = 正在闪）
    var flash: Float = 0
    /// 火花粒子（x, y, 半径, 生命归一化）
    var particles: [TrailNode] = []
    var trail: [TrailNode] = []
    var isIdle: Bool = true
}

final class MotionEngine {
    private struct Pt {
        var x: Float
        var y: Float
        var t: Double
    }

    private var speedWindow: [Pt] = []
    private var pathPoints: [Pt] = []
    private var headX: Float = 0
    private var headY: Float = 0
    private var lastStepSec: Double = 0
    private var lastMoveSec: Double = -1
    private var smoothSpeed: Float = 0
    private var morph: Float = 0
    private var trailVis: Float = 0
    private var renderAngle: Float = kRestAngleRad
    private var moveAngle: Float = kRestAngleRad
    private var moveDirX: Float = 0
    private var moveDirY: Float = 0
    private var clickScale: Float = 1
    private var clickScaleVel: Float = 0
    private var buttonDown: Bool = false
    private var initialized: Bool = false
    /// 急停闪光：记录触发时刻
    private var flashStartSec: Double = -1
    /// 近端速度峰值（上升取最大值、下降按 250ms 时间常数衰减），用于判定「急停」
    private var recentPeak: Float = 0

    private struct Spark {
        var x: Float
        var y: Float
        var vx: Float
        var vy: Float
        var life: Float
        var maxLife: Float
        var size: Float
    }
    private var sparks: [Spark] = []
    private static let kMaxSparks = 48
    private static let kFlashDuration: Double = 0.26
    private let lock = NSLock()

    private static func smoothStep(_ e0: Float, _ e1: Float, _ x: Float) -> Float {
        if e1 <= e0 { return x >= e1 ? 1 : 0 }
        let t = clampf((x - e0) / (e1 - e0), 0, 1)
        return t * t * (3 - 2 * t)
    }

    private static func wrapDelta(_ target: Float, _ current: Float) -> Float {
        var d = (target - current + Float.pi).truncatingRemainder(dividingBy: Float.pi * 2)
        if d < 0 { d += Float.pi * 2 }
        return d - Float.pi
    }

    private static func lerpAngle(_ a: Float, _ b: Float, _ t: Float) -> Float {
        return a + wrapDelta(b, a) * clampf(t, 0, 1)
    }

    func reset(x: Float, y: Float, now: Double) {
        lock.lock()
        defer { lock.unlock() }
        speedWindow.removeAll()
        pathPoints.removeAll()
        headX = x
        headY = y
        lastStepSec = now
        lastMoveSec = now - 1
        smoothSpeed = 0
        morph = 0
        trailVis = 0
        renderAngle = kRestAngleRad
        moveAngle = kRestAngleRad
        clickScale = 1
        clickScaleVel = 0
        sparks.removeAll()
        pathPoints.append(Pt(x: x, y: y, t: now))
        speedWindow.append(Pt(x: x, y: y, t: now))
        initialized = true
    }

    func pushSample(x: Float, y: Float, now: Double) {
        lock.lock()
        defer { lock.unlock() }
        if !initialized {
            speedWindow.removeAll()
            pathPoints.removeAll()
            headX = x; headY = y; lastStepSec = now; lastMoveSec = now - 1
            smoothSpeed = 0; morph = 0; trailVis = 0
            renderAngle = kRestAngleRad; moveAngle = kRestAngleRad
            clickScale = 1; clickScaleVel = 0
            pathPoints.append(Pt(x: x, y: y, t: now))
            speedWindow.append(Pt(x: x, y: y, t: now))
            initialized = true
            return
        }

        let dx = x - headX
        let dy = y - headY
        if dx * dx + dy * dy > 0.25 {
            headX = x
            headY = y
            lastMoveSec = now
            speedWindow.append(Pt(x: x, y: y, t: now))
            if pathPoints.isEmpty {
                pathPoints.append(Pt(x: x, y: y, t: now))
            } else {
                let back = pathPoints[pathPoints.count - 1]
                let pdx = x - back.x
                let pdy = y - back.y
                let pdist = (pdx * pdx + pdy * pdy).squareRoot()
                if pdist >= 2.0 {
                    pathPoints.append(Pt(x: x, y: y, t: now))
                } else {
                    pathPoints[pathPoints.count - 1] = Pt(x: x, y: y, t: now)
                }
            }
        }

        while speedWindow.count > 96 { speedWindow.removeFirst() }
        while pathPoints.count > 160 { pathPoints.removeFirst() }
    }

    /// 生成火花：高速移动时从光标处向后抛出，带随机散布
    private func spawnSparks(cfg: AppConfig, speed: Float, dt: Float) {
        guard cfg.particleAmount > 0.01, speed > cfg.morphStartSpeed * 1.3 else { return }
        let norm = Swift.min(speed / Swift.max(cfg.morphFullSpeed, 1), 2.0)
        let expected = norm * cfg.particleAmount * Float(dt) * 320.0
        var n = Int(expected)
        if Float.random(in: 0..<1) < (expected - Float(n)) { n += 1 }
        n = Swift.min(n, 5)
        for _ in 0..<n {
            let ang = moveAngle + Float.pi + Float.random(in: -0.85...0.85)
            let spd = Float.random(in: 35...130) * (0.6 + norm * 0.5)
            let life = Float.random(in: 0.24...0.55)
            sparks.append(Spark(x: headX + Float.random(in: -2.5...2.5),
                                y: headY + Float.random(in: -2.5...2.5),
                                vx: cos(ang) * spd,
                                vy: sin(ang) * spd,
                                life: life,
                                maxLife: life,
                                size: Float.random(in: 0.8...2.1)))
        }
        if sparks.count > MotionEngine.kMaxSparks {
            sparks.removeFirst(sparks.count - MotionEngine.kMaxSparks)
        }
    }

    private func updateSparks(dt: Float) {
        guard !sparks.isEmpty else { return }
        var alive: [Spark] = []
        alive.reserveCapacity(sparks.count)
        let drag = exp(-dt / 0.22)
        for var s in sparks {
            s.life -= dt
            if s.life <= 0 { continue }
            s.x += s.vx * dt
            s.y += s.vy * dt
            s.vx *= drag
            s.vy *= drag
            alive.append(s)
        }
        sparks = alive
    }

    func setButton(down: Bool) {
        lock.lock()
        buttonDown = down
        lock.unlock()
    }

    var isInitialized: Bool {
        lock.lock()
        defer { lock.unlock() }
        return initialized
    }

    func headPosition() -> CGPoint {
        lock.lock()
        defer { lock.unlock() }
        return CGPoint(x: CGFloat(headX), y: CGFloat(headY))
    }

    func step(now: Double, cfg: AppConfig, showArrow: Bool) -> MotionSnapshot {
        lock.lock()
        defer { lock.unlock() }
        var snap = MotionSnapshot()
        guard initialized else { return snap }

        let dt = clampf(Float(Swift.min(Swift.max(now - lastStepSec, 0.0005), 0.05)), 0.0005, 0.05)
        lastStepSec = now

        let speedWindowSec = 0.036
        while speedWindow.count > 2 && (now - speedWindow[0].t) > speedWindowSec {
            speedWindow.removeFirst()
        }
        let keepTrailSec = Double(cfg.trailDurationMs) * 0.001 + 0.05
        while pathPoints.count > 2 && (now - pathPoints[0].t) > keepTrailSec {
            pathPoints.removeFirst()
        }

        var arcLen: Float = 0
        var netDx: Float = 0
        var netDy: Float = 0
        if speedWindow.count >= 2 {
            for i in 1..<speedWindow.count {
                arcLen += ((speedWindow[i].x - speedWindow[i - 1].x) * (speedWindow[i].x - speedWindow[i - 1].x)
                          + (speedWindow[i].y - speedWindow[i - 1].y) * (speedWindow[i].y - speedWindow[i - 1].y)).squareRoot()
            }
            netDx = speedWindow[speedWindow.count - 1].x - speedWindow[0].x
            netDy = speedWindow[speedWindow.count - 1].y - speedWindow[0].y
        }

        let idleSec = Swift.max(0.0, now - lastMoveSec)
        var windowSpan: Float = 0.024
        if speedWindow.count >= 2 {
            windowSpan = clampf(Float(now - speedWindow[0].t), 0.016, Float(speedWindowSec))
        }

        var instSpeed = arcLen / Swift.max(windowSpan, 0.0001)
        if idleSec > 0.012 {
            let decay = exp(-Float(idleSec - 0.012) / 0.018)
            instSpeed *= decay
        }

        let prevSpeed = smoothSpeed
        let speedTau: Float = instSpeed > smoothSpeed ? 0.018 : 0.038
        let speedAlpha = 1 - exp(-dt / speedTau)
        smoothSpeed += (instSpeed - smoothSpeed) * speedAlpha
        if smoothSpeed < 1 { smoothSpeed = 0 }

        // 急停闪光：相对「近期峰值」掉到 45% 以下即视为急停（单帧比较永远等不到，速度是渐进衰减的）
        _ = prevSpeed
        recentPeak = Swift.max(smoothSpeed, recentPeak * exp(-dt / 0.25))
        if cfg.slashAmount > 0.01
            && recentPeak > cfg.morphFullSpeed * 1.15
            && smoothSpeed < recentPeak * 0.45
            && (now - flashStartSec) > MotionEngine.kFlashDuration * 1.2 {
            flashStartSec = now
            recentPeak = 0
        }

        let netDist = (netDx * netDx + netDy * netDy).squareRoot()
        if netDist > 3.5 && smoothSpeed > cfg.morphStartSpeed * 0.45 {
            let dirX = netDx / netDist
            let dirY = netDy / netDist
            let dirBlend = 1 - exp(-dt / 0.022)
            moveDirX += (dirX - moveDirX) * dirBlend
            moveDirY += (dirY - moveDirY) * dirBlend
            let len = (moveDirX * moveDirX + moveDirY * moveDirY).squareRoot()
            if len > 1e-4 {
                moveDirX /= len
                moveDirY /= len
                moveAngle = atan2(moveDirY, moveDirX)
            }
        }

        let targetMorph = MotionEngine.smoothStep(cfg.morphStartSpeed, cfg.morphFullSpeed, smoothSpeed)
        let morphTau = targetMorph > morph ? (cfg.morphInMs * 0.001) : (cfg.morphOutMs * 0.001)
        let morphAlpha = 1 - exp(-dt / Swift.max(morphTau, 0.005))
        morph += (targetMorph - morph) * morphAlpha
        if morph < 0.0015 && targetMorph == 0 { morph = 0 }
        if morph > 0.9985 && targetMorph == 1 { morph = 1 }

        let trailTarget = MotionEngine.smoothStep(0.06, 0.42, morph)
        let trailTau = trailTarget > trailVis ? Float(0.022) : Swift.min(Float(0.055), cfg.morphOutMs * 0.00055)
        trailVis += (trailTarget - trailVis) * (1 - exp(-dt / Swift.max(trailTau, 0.008)))
        if morph <= 0.02 && targetMorph == 0 {
            trailVis *= exp(-dt / 0.015)
        }
        if trailVis < 0.003 && trailTarget == 0 {
            trailVis = 0
            if pathPoints.count > 1 {
                let latest = pathPoints[pathPoints.count - 1]
                pathPoints.removeAll()
                pathPoints.append(latest)
            }
        }

        let orientBlend = MotionEngine.smoothStep(0.02, 0.36, morph)
        let desiredAngle = MotionEngine.lerpAngle(kRestAngleRad, moveAngle, orientBlend)
        let angleTau: Float = morph > 0.05 ? 0.018 : 0.042
        let angleAlpha = 1 - exp(-dt / angleTau)
        renderAngle = MotionEngine.lerpAngle(renderAngle, desiredAngle, angleAlpha)

        let targetClickScale: Float = (cfg.clickPulse && buttonDown) ? 0.87 : 1.0
        let kSpring: Float = 420
        let kDamp: Float = 32
        let force = (targetClickScale - clickScale) * kSpring - clickScaleVel * kDamp
        clickScaleVel += force * dt
        clickScale += clickScaleVel * dt
        if abs(clickScale - 1) < 0.001 && abs(clickScaleVel) < 0.005 && !buttonDown {
            clickScale = 1
            clickScaleVel = 0
        }

        spawnSparks(cfg: cfg, speed: smoothSpeed, dt: dt)
        updateSparks(dt: dt)

        snap.trail = buildTrail(now: now, cfg: cfg, trailVisibility: trailVis)
        snap.headX = headX
        snap.headY = headY
        snap.morph = morph
        snap.arrowAngle = renderAngle
        snap.speed = smoothSpeed
        snap.trailVis = trailVis
        snap.clickScale = clickScale
        if !sparks.isEmpty {
            snap.particles = sparks.map {
                TrailNode(x: $0.x, y: $0.y, radius: $0.size, alpha: clampf($0.life / Swift.max($0.maxLife, 0.001), 0, 1))
            }
        }
        if flashStartSec > 0 {
            let age = now - flashStartSec
            if age >= 0 && age < MotionEngine.kFlashDuration {
                snap.flash = Float(age / MotionEngine.kFlashDuration)
            }
        }

        let angleSettled = abs(MotionEngine.wrapDelta(kRestAngleRad, renderAngle)) < 0.004
        let clickDone = clickScale == 1 && !buttonDown
        snap.isIdle = idleSec > 0.08 && morph == 0 && trailVis == 0 && snap.trail.isEmpty
            && snap.flash == 0 && snap.particles.isEmpty
            && (!showArrow || angleSettled) && clickDone
        return snap
    }

    private func buildTrail(now: Double, cfg: AppConfig, trailVisibility: Float) -> [TrailNode] {
        if trailVisibility <= 0.004 || pathPoints.count < 2 { return [] }

        let durationSec = Double(cfg.trailDurationMs) * 0.001
        let headRadius = cfg.trailWidth * 0.5

        var pts: [TrailNode] = []
        pts.append(TrailNode(x: headX, y: headY, radius: 0, alpha: 1))

        var i = pathPoints.count - 1
        while i >= 0 {
            let p = pathPoints[i]
            let age = now - p.t
            if age <= durationSec {
                let last = pts[pts.count - 1]
                let dx = p.x - last.x
                let dy = p.y - last.y
                if dx * dx + dy * dy >= 1.5 {
                    let u = clampf(1 - Float(age / durationSec), 0, 1)
                    pts.append(TrailNode(x: p.x, y: p.y, radius: 0, alpha: u))
                }
            }
            i -= 1
        }
        if pts.count < 2 { return [] }

        var totalLen: Float = 0
        for k in 1..<pts.count {
            totalLen += ((pts[k].x - pts[k - 1].x) * (pts[k].x - pts[k - 1].x)
                         + (pts[k].y - pts[k - 1].y) * (pts[k].y - pts[k - 1].y)).squareRoot()
        }
        if totalLen < 3 { return [] }

        var dense: [TrailNode] = []
        dense.append(pts[0])
        let n = pts.count
        var seg = 0
        while seg + 1 < n {
            let p0 = seg == 0 ? pts[0] : pts[seg - 1]
            let p1 = pts[seg]
            let p2 = pts[seg + 1]
            let p3 = (seg + 2 < n) ? pts[seg + 2] : pts[n - 1]
            let segLen = ((p2.x - p1.x) * (p2.x - p1.x) + (p2.y - p1.y) * (p2.y - p1.y)).squareRoot()
            let subs = Swift.max(1, Swift.min(8, Int((segLen / 6.0).rounded(.up))))
            for s in 1...subs {
                let t = Float(s) / Float(subs)
                let t2 = t * t
                let t3 = t2 * t
                let x = 0.5 * ((2 * p1.x) + (-p0.x + p2.x) * t
                               + (2 * p0.x - 5 * p1.x + 4 * p2.x - p3.x) * t2
                               + (-p0.x + 3 * p1.x - 3 * p2.x + p3.x) * t3)
                let y = 0.5 * ((2 * p1.y) + (-p0.y + p2.y) * t
                               + (2 * p0.y - 5 * p1.y + 4 * p2.y - p3.y) * t2
                               + (-p0.y + 3 * p1.y - 3 * p2.y + p3.y) * t3)
                let u = p1.alpha + (p2.alpha - p1.alpha) * t
                dense.append(TrailNode(x: x, y: y, radius: 0, alpha: u))
            }
            seg += 1
        }

        var cumLen = [Float](repeating: 0, count: dense.count)
        var acc: Float = 0
        for k in 1..<dense.count {
            acc += ((dense[k].x - dense[k - 1].x) * (dense[k].x - dense[k - 1].x)
                    + (dense[k].y - dense[k - 1].y) * (dense[k].y - dense[k - 1].y)).squareRoot()
            cumLen[k] = acc
        }
        let splineLen = acc
        if splineLen < 2.5 { return [] }

        let targetCount = Swift.max(6, Swift.min(48, Int((splineLen / 7.5).rounded(.up)) + 2))
        var out: [TrailNode] = []
        out.reserveCapacity(targetCount)
        var cursor = 0
        for k in 0..<targetCount {
            let frac = targetCount > 1 ? Float(k) / Float(targetCount - 1) : 0
            let targetDist = frac * splineLen
            while cursor + 1 < dense.count && cumLen[cursor + 1] < targetDist { cursor += 1 }
            let segStart = cumLen[cursor]
            let segEnd = (cursor + 1 < dense.count) ? cumLen[cursor + 1] : segStart
            let localT = (segEnd > segStart + 1e-4) ? (targetDist - segStart) / (segEnd - segStart) : 0
            let a = dense[cursor]
            let b = (cursor + 1 < dense.count) ? dense[cursor + 1] : a
            let px = a.x + (b.x - a.x) * localT
            let py = a.y + (b.y - a.y) * localT
            let timeU = a.alpha + (b.alpha - a.alpha) * localT
            let spatialU = 1 - frac
            let combinedU = Swift.min(timeU, spatialU)
            var radius = headRadius * pow(combinedU, 1.18)
            var alpha = trailVisibility * pow(combinedU, 1.25)
            if k == 0 {
                radius = headRadius
                alpha = trailVisibility
            }
            out.append(TrailNode(x: px, y: py, radius: radius, alpha: alpha))
        }
        return out
    }
}
