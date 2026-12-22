#include "motion_engine.h"

#include <algorithm>
#include <cmath>

namespace fc {

namespace {
constexpr float kPi = 3.14159265358979323846f;
constexpr float kTwoPi = 6.28318530717958647692f;
constexpr float kShapeTransitionSec = 0.145f; // Crisp yet silky cross-shape morph duration

struct Pt2 {
    float x, y;
};

// Centripetal Catmull-Rom evaluation (alpha = 0.5): mathematically guaranteed zero cusps or overshoot on sharp turns!
Pt2 EvalCentripetalCR(Pt2 p0, Pt2 p1, Pt2 p2, Pt2 p3, float uNorm) {
    auto segParam = [](Pt2 a, Pt2 b) -> float {
        float d = std::hypot(b.x - a.x, b.y - a.y);
        return std::max(std::sqrt(std::max(d, 1e-4f)), 0.05f);
    };
    float t0 = 0.0f;
    float t1 = t0 + segParam(p0, p1);
    float t2 = t1 + segParam(p1, p2);
    float t3 = t2 + segParam(p2, p3);
    float t = t1 + (t2 - t1) * std::clamp(uNorm, 0.0f, 1.0f);

    auto lerpPt = [](Pt2 a, Pt2 b, float ta, float tb, float tv) -> Pt2 {
        float denom = tb - ta;
        float w = (std::abs(denom) > 1e-5f) ? ((tv - ta) / denom) : 0.0f;
        return { a.x + (b.x - a.x) * w, a.y + (b.y - a.y) * w };
    };

    Pt2 A1 = lerpPt(p0, p1, t0, t1, t);
    Pt2 A2 = lerpPt(p1, p2, t1, t2, t);
    Pt2 A3 = lerpPt(p2, p3, t2, t3, t);

    Pt2 B1 = lerpPt(A1, A2, t0, t2, t);
    Pt2 B2 = lerpPt(A2, A3, t1, t3, t);

    return lerpPt(B1, B2, t1, t2, t);
}

} // namespace

MotionEngine::MotionEngine() = default;

float MotionEngine::SmoothStep(float edge0, float edge1, float x) {
    if (edge1 <= edge0) return x >= edge1 ? 1.0f : 0.0f;
    float t = std::clamp((x - edge0) / (edge1 - edge0), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

float MotionEngine::WrapAngleDelta(float target, float current) {
    float d = std::fmod(target - current + kPi, kTwoPi);
    if (d < 0.0f) d += kTwoPi;
    return d - kPi;
}

float MotionEngine::LerpAngle(float a, float b, float t) {
    return a + WrapAngleDelta(b, a) * std::clamp(t, 0.0f, 1.0f);
}

void MotionEngine::Reset(float x, float y, double nowSec, float dpiScale, CursorShape shape) {
    (void)dpiScale;
    speedWindow_.clear();
    pathPoints_.clear();
    sparks_.clear();
    emissionCarry_ = 0.0f;
    nextEmission_ = 1.0f;
    headX_ = x;
    headY_ = y;
    prevFrameX_ = x;
    prevFrameY_ = y;
    lastStepSec_ = nowSec;
    lastMoveSec_ = nowSec - 1.0;
    lastActivitySec_ = nowSec;
    smoothSpeedDip_ = 0.0f;
    smoothFrameDispDip_ = 0.0f;
    morph_ = 0.0f;
    trailVis_ = 0.0f;
    renderAngle_ = kRestAngleRad;
    moveAngle_ = kRestAngleRad;
    curveSpinSmooth_ = 0.0f;
    latchedSpin_ = 0.0f;
    recoverySpinPulse_ = 0.0f;
    wasMorphedHigh_ = false;
    idleFade_ = 1.0f;
    shakeReversals_.clear();
    shakeDirX_ = 0;
    shakeDirY_ = 0;
    shakeRunDipX_ = 0.0f;
    shakeRunDipY_ = 0.0f;
    shakeBoostUntilSec_ = -10.0;
    shakeScale_ = 1.0f;
    prevShape_ = shape;
    currShape_ = shape;
    shapeBlendRaw_ = 1.0f;
    clickScale_ = 1.0f;
    clickScaleVel_ = 0.0f;
    pathPoints_.push_back({ x, y, nowSec });
    speedWindow_.push_back({ x, y, nowSec });
    initialized_ = true;
}

void MotionEngine::PushSample(float x, float y, double nowSec) {
    if (!initialized_) {
        Reset(x, y, nowSec, 1.0f);
        return;
    }

    float dx = x - headX_;
    float dy = y - headY_;
    float distSq = dx * dx + dy * dy;

    if (distSq > 0.25f) {
        headX_ = x;
        headY_ = y;
        lastMoveSec_ = nowSec;
        lastActivitySec_ = nowSec;

        speedWindow_.push_back({ x, y, nowSec });

        if (pathPoints_.empty()) {
            pathPoints_.push_back({ x, y, nowSec });
        } else {
            const auto& back = pathPoints_.back();
            float pdx = x - back.x;
            float pdy = y - back.y;
            float pdist = std::sqrt(pdx * pdx + pdy * pdy);
            if (pdist >= 1.6f) {
                pathPoints_.push_back({ x, y, nowSec });
            } else {
                pathPoints_.back().x = x;
                pathPoints_.back().y = y;
                pathPoints_.back().t = nowSec;
            }
        }
    }

    while (speedWindow_.size() > 128) speedWindow_.pop_front();
    while (pathPoints_.size() > 260) pathPoints_.pop_front();
}

void MotionEngine::OnMouseButton(bool down, float x, float y, double nowSec) {
    buttonDown_ = down;
    lastActivitySec_ = nowSec;
    if (down) {
        clickPulseStartSec_ = nowSec;
        clickPulseX_ = x;
        clickPulseY_ = y;
    }
}

void MotionEngine::BuildSmoothTrail(
    double nowSec,
    float dt,
    float dpiScale,
    const AppConfig& cfg,
    float trailVisibility,
    float maxTrailLenPx,
    float frameDispPx,
    std::vector<TrailNode>& outTrail) const {

    (void)dt;
    outTrail.clear();
    if (trailVisibility <= 0.004f || pathPoints_.empty()) {
        return;
    }

    double durationSec = static_cast<double>(cfg.trailDurationMs) * 0.001;
    if (cfg.physicsMotionBlur) {
        // Keep enough path history to sample the full physical shutter exposure cleanly across
        // 60Hz/144Hz/160Hz/240Hz without starving into < 2 points; maxTrailLenPx enforces exact length.
        double shutterMult = std::clamp(static_cast<double>(cfg.trailDurationMs) / 175.0, 0.35, 3.5);
        double shutterExposureSec = std::clamp(0.048 * shutterMult, 0.024, 0.16);
        durationSec = std::max(shutterExposureSec * 1.65, 0.065);
    }

    float widthMult = 1.0f;
    if (cfg.trailStyle == TrailStyle::Minimal) widthMult = 0.62f;
    else if (cfg.trailStyle == TrailStyle::Neon) widthMult = 1.08f;
    else if (cfg.trailStyle == TrailStyle::Beads) widthMult = 0.92f;
    else if (cfg.trailStyle == TrailStyle::Fluid) widthMult = 1.12f;
    const float headRadius = (cfg.trailWidth * 0.5f * widthMult) * dpiScale;

    struct ActivePt {
        float x, y;
        float u;
    };
    std::vector<ActivePt> pts;
    pts.reserve(pathPoints_.size() + 2);
    pts.push_back({ headX_, headY_, 1.0f });

    const float minPtDistSq = 1.25f * dpiScale * dpiScale;
    for (auto it = pathPoints_.rbegin(); it != pathPoints_.rend(); ++it) {
        double age = nowSec - it->t;
        if (age > durationSec) continue;
        float dx = it->x - pts.back().x;
        float dy = it->y - pts.back().y;
        if (dx * dx + dy * dy < minPtDistSq) continue;
        float u = std::clamp(1.0f - static_cast<float>(age / durationSec), 0.0f, 1.0f);
        pts.push_back({ it->x, it->y, u });
    }

    // If a high-speed single-frame jump left only 1 point inside window, synthesize the physical shutter chord
    if (cfg.physicsMotionBlur && pts.size() < 2 && frameDispPx >= 2.5f * dpiScale) {
        pts.push_back({ prevFrameX_, prevFrameY_, 0.0f });
    }

    if (pts.size() < 2) {
        return;
    }

    float totalLen = 0.0f;
    for (size_t i = 1; i < pts.size(); ++i) {
        totalLen += std::hypot(pts[i].x - pts[i - 1].x, pts[i].y - pts[i - 1].y);
    }
    if (totalLen < 2.5f * dpiScale) {
        return;
    }

    // Build ultra-smooth centripetal Catmull-Rom polyline (zero cusps, zero corner segmentation!)
    std::vector<ActivePt> dense;
    dense.reserve(512);
    dense.push_back(pts.front());

    const size_t n = pts.size();
    for (size_t i = 0; i + 1 < n; ++i) {
        Pt2 p1{ pts[i].x, pts[i].y };
        Pt2 p2{ pts[i + 1].x, pts[i + 1].y };
        Pt2 p0 = (i == 0)
            ? Pt2{ 2.0f * p1.x - p2.x, 2.0f * p1.y - p2.y }
            : Pt2{ pts[i - 1].x, pts[i - 1].y };
        Pt2 p3 = (i + 2 < n)
            ? Pt2{ pts[i + 2].x, pts[i + 2].y }
            : Pt2{ 2.0f * p2.x - p1.x, 2.0f * p2.y - p1.y };

        float segLen = std::hypot(p2.x - p1.x, p2.y - p1.y);
        int subs = std::clamp(static_cast<int>(std::ceil(segLen / (3.8f * dpiScale))), 1, 16);

        for (int s = 1; s <= subs; ++s) {
            float t = static_cast<float>(s) / static_cast<float>(subs);
            Pt2 c = EvalCentripetalCR(p0, p1, p2, p3, t);
            float u = pts[i].u + (pts[i + 1].u - pts[i].u) * t;
            dense.push_back({ c.x, c.y, u });
        }
    }

    std::vector<float> cumLen(dense.size(), 0.0f);
    for (size_t i = 1; i < dense.size(); ++i) {
        cumLen[i] = cumLen[i - 1] + std::hypot(dense[i].x - dense[i - 1].x, dense[i].y - dense[i - 1].y);
    }

    float splineLen = cumLen.back();
    if (maxTrailLenPx > 0.0f && splineLen > maxTrailLenPx) {
        splineLen = maxTrailLenPx;
    }
    if (splineLen < 2.5f * dpiScale) return;

    const size_t nodeBudget = static_cast<size_t>(std::clamp(cfg.maxTrailNodes, 12, static_cast<int>(kMaxShaderTrailPoints)));
    float baseSpacing = 9.0f;
    if (cfg.trailStyle == TrailStyle::Beads) {
        baseSpacing = 14.0f;
    } else if (nodeBudget > 36) {
        // Higher user node budgets pack finer micro-segments along fast curves to eliminate any visible polygon edges
        baseSpacing = std::clamp(9.0f * (36.0f / static_cast<float>(nodeBudget)), 3.2f, 9.0f);
    }
    const float spacing = baseSpacing * dpiScale;

    size_t targetCount = std::clamp<size_t>(
        static_cast<size_t>(std::ceil(splineLen / spacing)) + 2,
        6,
        nodeBudget);

    outTrail.reserve(targetCount);
    size_t cursor = 0;
    for (size_t k = 0; k < targetCount; ++k) {
        float frac = static_cast<float>(k) / static_cast<float>(targetCount - 1);
        float targetDist = frac * splineLen;
        while (cursor + 1 < dense.size() && cumLen[cursor + 1] < targetDist) {
            ++cursor;
        }
        float segStart = cumLen[cursor];
        float segEnd = (cursor + 1 < dense.size()) ? cumLen[cursor + 1] : segStart;
        float localT = (segEnd > segStart + 1e-4f) ? (targetDist - segStart) / (segEnd - segStart) : 0.0f;

        const ActivePt& a = dense[cursor];
        const ActivePt& b = (cursor + 1 < dense.size()) ? dense[cursor + 1] : a;

        float px = a.x + (b.x - a.x) * localT;
        float py = a.y + (b.y - a.y) * localT;
        float timeU = a.u + (b.u - a.u) * localT;

        float spatialU = 1.0f - frac;
        float combinedU = cfg.physicsMotionBlur ? spatialU : std::min(timeU, spatialU);
        float radius = headRadius * std::pow(combinedU, 1.18f);
        float alpha = trailVisibility * std::pow(combinedU, 1.22f);

        if (k == 0) {
            radius = headRadius;
            alpha = trailVisibility;
        }
        outTrail.push_back({ px, py, radius, alpha });
    }
}

void MotionEngine::UpdateSparks(double nowSec, float dt, const AppConfig& cfg, MotionSnapshot& snap) {
    if (!cfg.sparkParticles) {
        sparks_.clear();
        emissionCarry_ = 0.0f;
        nextEmission_ = 1.0f;
        return;
    }
    std::erase_if(sparks_, [nowSec](const Spark& p) { return nowSec - p.birth >= p.lifetime; });

    const float dx = headX_ - prevFrameX_;
    const float dy = headY_ - prevFrameY_;
    const float dist = std::hypot(dx, dy);
    const float heat = SmoothStep(cfg.morphFullSpeed, 1.90f * cfg.morphFullSpeed, smoothSpeedDip_);
    constexpr float drag = 14.0f;
    if (heat > 0.0f && dist > 0.5f && snap.trail.size() >= 2) {
        auto random01 = [this]() { return std::generate_canonical<float, 24>(sparkRng_); };
        const float band = std::clamp(cfg.trailWidth * 1.05f, 4.5f, 14.0f) * snap.dpiScale;
        const float duration = cfg.physicsMotionBlur
            ? std::clamp(0.048f * std::clamp(cfg.trailDurationMs / 175.0f, 0.35f, 3.5f), 0.024f, 0.16f)
            : cfg.trailDurationMs * 0.001f;
        const float budget = heat * 208.0f * dt;
        emissionCarry_ += budget;
        while (emissionCarry_ >= nextEmission_) {
            emissionCarry_ -= nextEmission_;
            // Vary the time between births, not the positions of live sparks.
            // A mean cost of one preserves the rate across refresh frequencies.
            nextEmission_ = 0.36f + 1.28f * random01();
            if (sparks_.size() >= kMaxSparks) continue;
            // Walk the rendered curve back to the birth point. A straight chord
            // between frames would put sparks inside corners on sharp turns.
            const float lag = std::clamp(emissionCarry_ / budget, 0.0f, 1.0f);
            float remaining = dist * lag;
            float x = headX_, y = headY_, ux = dx / dist, uy = dy / dist;
            for (size_t i = 1; i < snap.trail.size(); ++i) {
                const auto& a = snap.trail[i - 1];
                const auto& b = snap.trail[i];
                const float len = std::hypot(a.x - b.x, a.y - b.y);
                if (len < 0.001f) continue;
                ux = (a.x - b.x) / len;
                uy = (a.y - b.y) / len;
                x = a.x - ux * std::min(remaining, len);
                y = a.y - uy * std::min(remaining, len);
                if (remaining <= len) break;
                remaining -= len;
            }
            // Exponential drag bounds the total lateral displacement to one
            // band. The glint stays aligned with the path as it drifts outward.
            float lane = band * (0.28f + 0.72f * random01());
            if (random01() < 0.5f) lane = -lane;
            const float side = lane * 0.78f * drag;
            const float back = (28.0f + 52.0f * random01()) * snap.dpiScale;
            const float halfLen = (0.95f + 1.9f * random01()) * snap.dpiScale;
            const float lifetime = std::min(0.20f, duration * (0.58f + 0.37f * random01()));
            sparks_.push_back({
                x - uy * lane * 0.22f, y + ux * lane * 0.22f,
                -ux * back - uy * side, -uy * back + ux * side,
                -ux * halfLen, -uy * halfLen, nowSec - dt * lag, lifetime,
                (0.76f + 0.64f * random01()) * snap.dpiScale,
                (0.72f + 0.28f * random01()) * std::sqrt(heat)
            });
        }
    } else {
        emissionCarry_ = 0.0f;
    }

    // Exact solution of dv/dt = -drag * v. Wall-clock age handles dropped frames.
    snap.sparks.reserve(sparks_.size());
    for (const auto& p : sparks_) {
        const float age = static_cast<float>(nowSec - p.birth);
        const float damp = std::exp(-drag * age);
        const float travel = (1.0f - damp) / drag;
        const float decay = SmoothStep(0.0f, p.lifetime, age);
        const float fade = (1.0f - decay) * (1.0f + 0.5f * decay);
        const float stretch = 0.44f + 0.56f * damp;
        snap.sparks.push_back({
            p.x + p.vx * travel, p.y + p.vy * travel,
            p.dx * stretch, p.dy * stretch,
            p.radius * (0.5f + 0.5f * fade), p.brightness * fade
        });
    }
}

MotionSnapshot MotionEngine::Step(
    double nowSec,
    float dpiScale,
    const AppConfig& cfg,
    bool showCursorShape,
    CursorShape targetShape) {

    MotionSnapshot snap{};
    snap.dpiScale = dpiScale;
    snap.timeSec = static_cast<float>(std::fmod(nowSec, 10000.0));

    if (!initialized_) {
        return snap;
    }

    // Do not spend the previous idle wait on the first frame of a new movement.
    const bool starting = morph_ == 0.0f && lastMoveSec_ > lastStepSec_;
    float dt = static_cast<float>(std::clamp(nowSec - lastStepSec_, 0.0005, starting ? 1.0 / 60.0 : 0.05));
    lastStepSec_ = nowSec;

    // Physical per-frame displacement (for motion-blur trail & shake-to-locate)
    float frameDx = headX_ - prevFrameX_;
    float frameDy = headY_ - prevFrameY_;
    float frameDispPx = std::hypot(frameDx, frameDy);
    float frameDispDip = frameDispPx / std::max(dpiScale, 0.5f);

    // Shake-to-locate detector (macOS-style rapid back-and-forth enlargement)
    if (cfg.shakeToLocate) {
        const float dxDip = frameDx / std::max(dpiScale, 0.5f);
        const float dyDip = frameDy / std::max(dpiScale, 0.5f);
        constexpr float kStrokeMinDip = 18.0f;
        constexpr double kShakeWindowSec = 0.55;

        bool addedReversal = false;
        auto updateAxis = [&](float deltaDip, int& dir, float& runDip) {
            if (std::abs(deltaDip) < 1.0f) return;
            int s = (deltaDip > 0.0f) ? 1 : -1;
            if (dir == 0) {
                dir = s;
                runDip = std::abs(deltaDip);
            } else if (s == dir) {
                runDip += std::abs(deltaDip);
            } else {
                if (runDip >= kStrokeMinDip) {
                    shakeReversals_.push_back({ nowSec, runDip });
                    addedReversal = true;
                }
                dir = s;
                runDip = std::abs(deltaDip);
            }
        };
        updateAxis(dxDip, shakeDirX_, shakeRunDipX_);
        updateAxis(dyDip, shakeDirY_, shakeRunDipY_);

        while (!shakeReversals_.empty() && (nowSec - shakeReversals_.front().t) > kShakeWindowSec) {
            shakeReversals_.pop_front();
        }
        if (addedReversal && shakeReversals_.size() >= 4) {
            float totalDip = 0.0f;
            for (const auto& ev : shakeReversals_) totalDip += ev.distDip;
            if (totalDip >= 300.0f) {
                shakeBoostUntilSec_ = nowSec + 0.90;
            }
        }

        const bool shakeActive = (nowSec < shakeBoostUntilSec_);
        const float targetShakeScale = shakeActive ? 2.45f : 1.0f;
        const float shakeTau = shakeActive ? 0.065f : 0.135f;
        shakeScale_ += (targetShakeScale - shakeScale_) * (1.0f - std::exp(-dt / shakeTau));
        if (!shakeActive && std::abs(shakeScale_ - 1.0f) < 0.004f) {
            shakeScale_ = 1.0f;
        }
    } else {
        shakeReversals_.clear();
        shakeDirX_ = 0;
        shakeDirY_ = 0;
        shakeRunDipX_ = 0.0f;
        shakeRunDipY_ = 0.0f;
        shakeBoostUntilSec_ = -10.0;
        shakeScale_ = 1.0f;
    }

    float dispTau = (frameDispDip > smoothFrameDispDip_) ? 0.012f : 0.032f;
    smoothFrameDispDip_ += (frameDispDip - smoothFrameDispDip_) * (1.0f - std::exp(-dt / dispTau));
    if (smoothFrameDispDip_ < 0.25f) smoothFrameDispDip_ = 0.0f;

    // 1. Prune expired points from speed window & path
    const double speedWindowSec = 0.036;
    while (speedWindow_.size() > 2 && (nowSec - speedWindow_.front().t) > speedWindowSec) {
        speedWindow_.pop_front();
    }

    const double keepTrailSec = static_cast<double>(cfg.trailDurationMs) * 0.001 + 0.06;
    while (pathPoints_.size() > 2 && (nowSec - pathPoints_.front().t) > keepTrailSec) {
        pathPoints_.pop_front();
    }

    // 2. Compute jitter-free velocity in logical DIPs/sec over sliding window
    float arcLenPx = 0.0f;
    float netDx = 0.0f;
    float netDy = 0.0f;
    if (speedWindow_.size() >= 2) {
        for (size_t i = 1; i < speedWindow_.size(); ++i) {
            arcLenPx += std::hypot(
                speedWindow_[i].x - speedWindow_[i - 1].x,
                speedWindow_[i].y - speedWindow_[i - 1].y);
        }
        netDx = speedWindow_.back().x - speedWindow_.front().x;
        netDy = speedWindow_.back().y - speedWindow_.front().y;
    }

    double idleSec = std::max(0.0, nowSec - lastMoveSec_);
    float windowSpan = 0.024f;
    if (speedWindow_.size() >= 2) {
        windowSpan = static_cast<float>(std::clamp(nowSec - speedWindow_.front().t, 0.016, speedWindowSec));
    }

    float instSpeedDip = (arcLenPx / std::max(dpiScale, 0.5f)) / windowSpan;
    if (idleSec > 0.012) {
        float decay = std::exp(-static_cast<float>(idleSec - 0.012) / 0.018f);
        instSpeedDip *= decay;
    }

    float speedTau = (instSpeedDip > smoothSpeedDip_) ? 0.018f : 0.044f;
    float speedAlpha = 1.0f - std::exp(-dt / speedTau);
    smoothSpeedDip_ += (instSpeedDip - smoothSpeedDip_) * speedAlpha;
    if (smoothSpeedDip_ < 1.0f) smoothSpeedDip_ = 0.0f;

    // 3. Update movement direction vector & track signed CW (+) / CCW (-) curvature
    // Only engage direction tracking once moving cleanly past micro-aiming speed so resting arrows NEVER wobble!
    float netDist = std::hypot(netDx, netDy);
    float minTrackDist = 4.0f * dpiScale;
    float minTrackSpeed = cfg.physicsMotionBlur ? 120.0f : (cfg.morphStartSpeed * 0.55f);
    if (netDist > minTrackDist && smoothSpeedDip_ > minTrackSpeed) {
        float prevMoveAng = moveAngle_;
        float dirX = netDx / netDist;
        float dirY = netDy / netDist;
        float dirBlend = 1.0f - std::exp(-dt / 0.020f);
        moveDirX_ += (dirX - moveDirX_) * dirBlend;
        moveDirY_ += (dirY - moveDirY_) * dirBlend;
        float len = std::hypot(moveDirX_, moveDirY_);
        if (len > 1e-4f) {
            moveDirX_ /= len;
            moveDirY_ /= len;
            moveAngle_ = std::atan2(moveDirY_, moveDirX_);

            float dAng = WrapAngleDelta(moveAngle_, prevMoveAng);
            float angVel = std::clamp(dAng / std::max(dt, 0.005f), -16.0f, 16.0f);
            float normSpin = std::clamp(angVel / 6.5f, -1.0f, 1.0f);
            float spinAlpha = 1.0f - std::exp(-dt / 0.045f);
            curveSpinSmooth_ += (normSpin - curveSpinSmooth_) * spinAlpha;
        }
    } else {
        curveSpinSmooth_ *= std::exp(-dt / 0.08f);
    }

    // 4. Velocity-driven OR Frame-Displacement Motion-Blur morph state
    float prevMorph = morph_;
    float targetMorph = 0.0f;
    float maxPhysTrailLenPx = -1.0f; // < 0 means unbounded (classic duration mode)

    if (cfg.physicsMotionBlur) {
        // True optical camera shutter exposure: streak length = speed * shutterExposureSec,
        // invariant across 60Hz/144Hz/160Hz/240Hz without collapsing on sub-refresh polling ticks!
        float shutterMult = std::clamp(cfg.trailDurationMs / 175.0f, 0.35f, 3.5f);
        float shutterExposureSec = std::clamp(0.048f * shutterMult, 0.024f, 0.16f);

        float startSpd = std::max(80.0f, cfg.morphStartSpeed * 0.72f);
        float fullSpd  = std::max(startSpd + 320.0f, cfg.morphFullSpeed * 0.85f);
        targetMorph = SmoothStep(startSpd, fullSpd, smoothSpeedDip_);

        float physLenDip = std::max(
            smoothSpeedDip_ * shutterExposureSec,
            std::max(frameDispDip, smoothFrameDispDip_) * (2.6f * shutterMult));
        maxPhysTrailLenPx = physLenDip * dpiScale;
    } else {
        targetMorph = SmoothStep(cfg.morphStartSpeed, cfg.morphFullSpeed, smoothSpeedDip_);
    }

    // While shake-to-locate enlargement is active, keep the cursor visible & crisp instead of melting away
    if (shakeScale_ > 1.05f) {
        targetMorph *= (1.0f - SmoothStep(1.05f, 1.55f, shakeScale_));
    }

    float morphTau = (targetMorph > morph_)
        ? (cfg.morphInMs * 0.001f)
        : (cfg.morphOutMs * 0.001f);
    if (cfg.physicsMotionBlur) {
        // Snappier physical shutter response in motion-blur mode (stops cleanly with no long tail)
        morphTau = (targetMorph > morph_) ? std::min(morphTau, 0.022f) : std::min(morphTau, 0.055f);
    }
    float morphAlpha = 1.0f - std::exp(-dt / std::max(morphTau, 0.005f));
    morph_ += (targetMorph - morph_) * morphAlpha;
    if (morph_ < 0.0015f && targetMorph == 0.0f) morph_ = 0.0f;
    if (morph_ > 0.9985f && targetMorph == 1.0f) morph_ = 1.0f;

    // Latch swipe winding direction ONLY during genuine high-speed morphed swipes (>= 0.35)
    // so gentle left/right aiming NEVER produces unwanted wobble!
    if (cfg.directionalRecovery) {
        if (morph_ >= 0.35f) {
            wasMorphedHigh_ = true;
            if (std::abs(curveSpinSmooth_) > 0.12f) {
                latchedSpin_ = std::clamp(
                    latchedSpin_ * 0.55f + curveSpinSmooth_ * 0.85f,
                    -1.0f, 1.0f);
            }
        }
        if (wasMorphedHigh_ && morph_ < prevMorph && morph_ < 0.72f && std::abs(latchedSpin_) > 0.16f) {
            recoverySpinPulse_ = latchedSpin_;
            wasMorphedHigh_ = false;
        }
        if (morph_ <= 0.01f && targetMorph == 0.0f) {
            latchedSpin_ *= std::exp(-dt / 0.10f);
            if (std::abs(latchedSpin_) < 0.01f) latchedSpin_ = 0.0f;
            wasMorphedHigh_ = false;
        }
        recoverySpinPulse_ *= std::exp(-dt / 0.13f);
        if (std::abs(recoverySpinPulse_) < 0.008f) recoverySpinPulse_ = 0.0f;
    } else {
        latchedSpin_ = 0.0f;
        recoverySpinPulse_ = 0.0f;
        wasMorphedHigh_ = false;
    }

    // Strictly suppress any trail before the cursor actually begins morphing
    float trailTarget = cfg.physicsMotionBlur
        ? SmoothStep(0.03f, 0.32f, morph_)
        : SmoothStep(0.06f, 0.42f, morph_);
    float trailTau = (trailTarget > trailVis_) ? 0.018f : std::min(0.050f, cfg.morphOutMs * 0.00050f);
    trailVis_ += (trailTarget - trailVis_) * (1.0f - std::exp(-dt / std::max(trailTau, 0.008f)));
    if (morph_ <= 0.02f && targetMorph == 0.0f) {
        trailVis_ *= std::exp(-dt / 0.014f);
    }
    if (trailVis_ < 0.003f && trailTarget == 0.0f) {
        trailVis_ = 0.0f;
        if (pathPoints_.size() > 1) {
            ControlPoint latest = pathPoints_.back();
            pathPoints_.clear();
            pathPoints_.push_back(latest);
        }
    }

    // 5. Cross-shape smooth SDF morph state machine
    if (targetShape != currShape_) {
        if (targetShape == prevShape_ && shapeBlendRaw_ < 1.0f) {
            std::swap(prevShape_, currShape_);
            shapeBlendRaw_ = 1.0f - shapeBlendRaw_;
        } else {
            prevShape_ = currShape_;
            currShape_ = targetShape;
            shapeBlendRaw_ = 0.0f;
        }
    }

    if (shapeBlendRaw_ < 1.0f) {
        shapeBlendRaw_ = std::min(1.0f, shapeBlendRaw_ + std::min(dt, 1.0f / 30.0f) / kShapeTransitionSec);
        if (shapeBlendRaw_ >= 0.999f) {
            shapeBlendRaw_ = 1.0f;
            prevShape_ = currShape_;
        }
    }

    // Symmetric easing keeps shapes & fingers in place when reversed mid-transition.
    float shapeEased = SmoothStep(0.0f, 1.0f, shapeBlendRaw_);
    float shapeBreathScale = 1.0f + 0.055f * std::sin(shapeEased * kPi) * (1.0f - morph_);

    // 6. Rock-solid aiming orientation + CW/CCW winding-aware bloom recovery
    // Keep arrow strictly locked to -116 deg until morph >= 0.14 so slow/micro moves NEVER wobble!
    float orientBlend = SmoothStep(0.14f, 0.56f, morph_);
    float spinOvershootRad = (cfg.directionalRecovery && morph_ < 0.45f)
        ? (recoverySpinPulse_ * 0.22f * (1.0f - SmoothStep(0.0f, 0.45f, morph_)))
        : 0.0f;
    float targetRestAngle = kRestAngleRad + spinOvershootRad;
    float desiredAngle = LerpAngle(targetRestAngle, moveAngle_, orientBlend);

    float angleDelta = WrapAngleDelta(desiredAngle, renderAngle_);
    if (cfg.directionalRecovery &&
        (targetMorph < morph_ && morph_ > 0.14f && morph_ < 0.85f) &&
        std::abs(latchedSpin_) > 0.22f &&
        std::abs(angleDelta) > 1.75f) {
        if (latchedSpin_ > 0.0f && angleDelta < 0.0f) {
            angleDelta += kTwoPi;
        } else if (latchedSpin_ < 0.0f && angleDelta > 0.0f) {
            angleDelta -= kTwoPi;
        }
    }
    float angleTau = (morph_ > 0.14f) ? 0.019f : 0.056f;
    float angleAlpha = 1.0f - std::exp(-dt / angleTau);
    renderAngle_ += angleDelta * angleAlpha;
    renderAngle_ = WrapAngleDelta(renderAngle_, 0.0f);

    // 7. Smooth Auto-Hide Idle Cursor fade (0% CPU while waiting and while hidden!)
    double nextAutoHideWakeSec = -1.0;
    bool fadeSettled = true;
    if (cfg.autoHideDelaySec >= 0.5f && showCursorShape && !IsAnimatedCursorShape(currShape_)) {
        double quietSec = std::max(0.0, nowSec - lastActivitySec_);
        bool wantHide = (quietSec >= static_cast<double>(cfg.autoHideDelaySec)) && !buttonDown_;
        if (wantHide) {
            idleFade_ = std::max(0.0f, idleFade_ - dt / 0.35f);
            fadeSettled = (idleFade_ <= 0.001f);
            if (fadeSettled) idleFade_ = 0.0f;
        } else {
            idleFade_ = std::min(1.0f, idleFade_ + dt / 0.10f);
            fadeSettled = (idleFade_ >= 0.999f);
            if (fadeSettled) {
                idleFade_ = 1.0f;
                nextAutoHideWakeSec = std::max(0.02, static_cast<double>(cfg.autoHideDelaySec) - quietSec);
            }
        }
    } else {
        idleFade_ = 1.0f;
        fadeSettled = true;
    }

    // 8. Tactile click spring
    float targetClickScale = (cfg.clickPulse && buttonDown_) ? 0.87f : 1.0f;
    const float kSpring = 420.0f;
    const float kDamp = 32.0f;
    float force = (targetClickScale - clickScale_) * kSpring - clickScaleVel_ * kDamp;
    clickScaleVel_ += force * dt;
    clickScale_ += clickScaleVel_ * dt;
    if (std::abs(clickScale_ - 1.0f) < 0.001f && std::abs(clickScaleVel_) < 0.005f && !buttonDown_) {
        clickScale_ = 1.0f;
        clickScaleVel_ = 0.0f;
    }

    float clickPulse = 0.0f;
    if (cfg.clickPulse) {
        double pulseAge = nowSec - clickPulseStartSec_;
        if (pulseAge >= 0.0 && pulseAge < 0.24) {
            clickPulse = static_cast<float>(pulseAge / 0.24);
        }
    }

    // 9. Build smooth ribbon trail
    BuildSmoothTrail(nowSec, dt, dpiScale, cfg, trailVis_, maxPhysTrailLenPx, frameDispPx, snap.trail);
    UpdateSparks(nowSec, dt, cfg, snap);
    prevFrameX_ = headX_;
    prevFrameY_ = headY_;

    // 10. Compute tight AABB + trail-only AABB + Oriented Bounding Box (OBB)
    const float cursorPad = (cfg.arrowSize * 1.75f * std::max(1.0f, shakeScale_) + cfg.trailWidth + 20.0f) * dpiScale;
    float minX = headX_ - cursorPad;
    float minY = headY_ - cursorPad;
    float maxX = headX_ + cursorPad;
    float maxY = headY_ + cursorPad;

    float tMinX = 1e9f, tMinY = 1e9f, tMaxX = -1e9f, tMaxY = -1e9f;
    const float glowExtra = std::max(16.0f * dpiScale, cfg.trailWidth * 1.35f * dpiScale);
    for (const auto& node : snap.trail) {
        float rPad = node.radius + glowExtra;
        float nx0 = node.x - rPad, nx1 = node.x + rPad;
        float ny0 = node.y - rPad, ny1 = node.y + rPad;
        tMinX = std::min(tMinX, nx0);
        tMinY = std::min(tMinY, ny0);
        tMaxX = std::max(tMaxX, nx1);
        tMaxY = std::max(tMaxY, ny1);
        minX = std::min(minX, nx0);
        minY = std::min(minY, ny0);
        maxX = std::max(maxX, nx1);
        maxY = std::max(maxY, ny1);
    }
    if (snap.trail.size() < 2) {
        tMinX = tMaxX = tMinY = tMaxY = -1e6f;
    }

    float ringPad = (cfg.arrowSize * 1.55f + 12.0f) * dpiScale;
    if (clickPulse > 0.0f) {
        minX = std::min(minX, clickPulseX_ - ringPad);
        minY = std::min(minY, clickPulseY_ - ringPad);
        maxX = std::max(maxX, clickPulseX_ + ringPad);
        maxY = std::max(maxY, clickPulseY_ + ringPad);
    }

    float aabbArea = std::max(1.0f, (maxX - minX) * (maxY - minY));
    snap.quadCorners[0][0] = minX; snap.quadCorners[0][1] = minY;
    snap.quadCorners[1][0] = maxX; snap.quadCorners[1][1] = minY;
    snap.quadCorners[2][0] = minX; snap.quadCorners[2][1] = maxY;
    snap.quadCorners[3][0] = maxX; snap.quadCorners[3][1] = maxY;

    if (snap.trail.size() >= 3) {
        float ax = snap.trail.front().x - snap.trail.back().x;
        float ay = snap.trail.front().y - snap.trail.back().y;
        float alen = std::hypot(ax, ay);
        if (alen > 24.0f * dpiScale) {
            float ux = ax / alen;
            float uy = ay / alen;
            float vx = -uy;
            float vy = ux;

            auto projectBox = [&](float px, float py, float pad, float& u0, float& u1, float& v0, float& v1) {
                float pu = px * ux + py * uy;
                float pv = px * vx + py * vy;
                u0 = std::min(u0, pu - pad);
                u1 = std::max(u1, pu + pad);
                v0 = std::min(v0, pv - pad);
                v1 = std::max(v1, pv + pad);
            };

            float u0 = 1e9f, u1 = -1e9f, v0 = 1e9f, v1 = -1e9f;
            projectBox(headX_, headY_, cursorPad, u0, u1, v0, v1);
            for (const auto& node : snap.trail) {
                projectBox(node.x, node.y, node.radius + glowExtra, u0, u1, v0, v1);
            }
            if (clickPulse > 0.0f) {
                projectBox(clickPulseX_, clickPulseY_, ringPad, u0, u1, v0, v1);
            }

            float obbArea = (u1 - u0) * (v1 - v0);
            if (obbArea < aabbArea * 0.92f) {
                snap.quadCorners[0][0] = ux * u0 + vx * v0; snap.quadCorners[0][1] = uy * u0 + vy * v0;
                snap.quadCorners[1][0] = ux * u1 + vx * v0; snap.quadCorners[1][1] = uy * u1 + vy * v0;
                snap.quadCorners[2][0] = ux * u0 + vx * v1; snap.quadCorners[2][1] = uy * u0 + vy * v1;
                snap.quadCorners[3][0] = ux * u1 + vx * v1; snap.quadCorners[3][1] = uy * u1 + vy * v1;
            }
        }
    }

    // Sparks have their own instanced quads. Expand only monitor culling and
    // scissor bounds, leaving the expensive trail shader's OBB unchanged.
    for (const auto& s : snap.sparks) {
        const float pad = std::hypot(s.dx, s.dy) + 4.0f * s.radius + 2.0f;
        minX = std::min(minX, s.x - pad);
        minY = std::min(minY, s.y - pad);
        maxX = std::max(maxX, s.x + pad);
        maxY = std::max(maxY, s.y + pad);
    }

    snap.headX = headX_;
    snap.headY = headY_;
    snap.morph = morph_;
    snap.arrowAngle = renderAngle_;
    snap.speedDip = smoothSpeedDip_;
    if (cfg.slashEffect && snap.trail.size() >= 2) {
        snap.slash = SmoothStep(cfg.morphFullSpeed * 0.75f, cfg.morphFullSpeed * 2.75f, smoothSpeedDip_)
                   * SmoothStep(0.12f, 0.70f, morph_);
    }
    // The closing fingers provide press feedback. Keep the palm fixed even
    // during a quick reversal, and retain the click ripple for both hands.
    const float normalScale = clickScale_ * shapeBreathScale;
    auto scaleFor = [normalScale](CursorShape s) {
        return (s == CursorShape::Grab || s == CursorShape::Grabbing) ? 1.0f : normalScale;
    };
    snap.clickScale = std::lerp(scaleFor(prevShape_), scaleFor(currShape_), shapeEased) * shakeScale_;
    snap.clickPulse = clickPulse;
    snap.clickX = clickPulseX_;
    snap.clickY = clickPulseY_;
    snap.prevShape = static_cast<int>(prevShape_);
    snap.currShape = static_cast<int>(currShape_);
    snap.shapeBlend = shapeEased;
    snap.curveSpin = cfg.directionalRecovery
        ? std::clamp(latchedSpin_ * std::sin(morph_ * kPi) + recoverySpinPulse_ * 0.5f, -1.0f, 1.0f)
        : 0.0f;
    snap.masterOpacity = SmoothStep(0.0f, 1.0f, idleFade_);
    snap.minX = minX;
    snap.minY = minY;
    snap.maxX = maxX;
    snap.maxY = maxY;
    snap.trailMinX = tMinX;
    snap.trailMinY = tMinY;
    snap.trailMaxX = tMaxX;
    snap.trailMaxY = tMaxY;
    snap.nextAutoHideWakeSec = nextAutoHideWakeSec;

    bool animatedShape = showCursorShape && (IsAnimatedCursorShape(currShape_) || IsAnimatedCursorShape(prevShape_));
    bool angleSettled = std::abs(WrapAngleDelta(kRestAngleRad, renderAngle_)) < 0.004f;
    bool spinSettled = (std::abs(recoverySpinPulse_) < 0.01f && std::abs(latchedSpin_) < 0.015f);
    bool shapeSettled = (shapeBlendRaw_ >= 1.0f);
    bool trailEmpty = snap.trail.empty();
    bool clickDone = (clickPulse == 0.0f && clickScale_ == 1.0f && !buttonDown_);
    bool shakeSettled = (std::abs(shakeScale_ - 1.0f) < 0.004f && nowSec >= shakeBoostUntilSec_);
    snap.isIdle = !animatedShape &&
                  (idleSec > 0.08) &&
                  (morph_ == 0.0f) &&
                  (trailVis_ == 0.0f) &&
                  trailEmpty &&
                  snap.sparks.empty() &&
                  shapeSettled &&
                  spinSettled &&
                  fadeSettled &&
                  shakeSettled &&
                  (!showCursorShape || angleSettled) &&
                  clickDone;

    return snap;
}

} // namespace fc
