#include "motion_engine.h"

#include <algorithm>
#include <cmath>

namespace fc {

namespace {
constexpr float kPi = 3.14159265358979323846f;
constexpr float kTwoPi = 6.28318530717958647692f;
constexpr float kShapeTransitionSec = 0.145f; // Crisp yet silky cross-shape morph duration
}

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
    headX_ = x;
    headY_ = y;
    lastStepSec_ = nowSec;
    lastMoveSec_ = nowSec - 1.0;
    smoothSpeedDip_ = 0.0f;
    morph_ = 0.0f;
    trailVis_ = 0.0f;
    renderAngle_ = kRestAngleRad;
    moveAngle_ = kRestAngleRad;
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

        speedWindow_.push_back({ x, y, nowSec });

        if (pathPoints_.empty()) {
            pathPoints_.push_back({ x, y, nowSec });
        } else {
            const auto& back = pathPoints_.back();
            float pdx = x - back.x;
            float pdy = y - back.y;
            float pdist = std::sqrt(pdx * pdx + pdy * pdy);
            if (pdist >= 2.0f) {
                pathPoints_.push_back({ x, y, nowSec });
            } else {
                pathPoints_.back().x = x;
                pathPoints_.back().y = y;
                pathPoints_.back().t = nowSec;
            }
        }
    }

    while (speedWindow_.size() > 96) speedWindow_.pop_front();
    while (pathPoints_.size() > 160) pathPoints_.pop_front();
}

void MotionEngine::OnMouseButton(bool down, float x, float y, double nowSec) {
    buttonDown_ = down;
    if (down) {
        clickPulseStartSec_ = nowSec;
        clickPulseX_ = x;
        clickPulseY_ = y;
    }
}

void MotionEngine::BuildSmoothTrail(
    double nowSec,
    float dpiScale,
    const AppConfig& cfg,
    float trailVisibility,
    std::vector<TrailNode>& outTrail) const {

    outTrail.clear();
    if (trailVisibility <= 0.004f || pathPoints_.size() < 2) {
        return;
    }

    const double durationSec = static_cast<double>(cfg.trailDurationMs) * 0.001;
    const float headRadius = (cfg.trailWidth * 0.5f) * dpiScale;

    struct ActivePt {
        float x, y;
        float u;
    };
    std::vector<ActivePt> pts;
    pts.reserve(pathPoints_.size() + 1);
    pts.push_back({ headX_, headY_, 1.0f });

    for (auto it = pathPoints_.rbegin(); it != pathPoints_.rend(); ++it) {
        double age = nowSec - it->t;
        if (age > durationSec) continue;
        float dx = it->x - pts.back().x;
        float dy = it->y - pts.back().y;
        if (dx * dx + dy * dy < 1.5f * dpiScale * dpiScale) continue;
        float u = std::clamp(1.0f - static_cast<float>(age / durationSec), 0.0f, 1.0f);
        pts.push_back({ it->x, it->y, u });
    }

    if (pts.size() < 2) {
        return;
    }

    float totalLen = 0.0f;
    for (size_t i = 1; i < pts.size(); ++i) {
        totalLen += std::hypot(pts[i].x - pts[i - 1].x, pts[i].y - pts[i - 1].y);
    }
    if (totalLen < 3.0f * dpiScale) {
        return;
    }

    std::vector<ActivePt> dense;
    dense.reserve(256);
    dense.push_back(pts.front());

    const size_t n = pts.size();
    for (size_t i = 0; i + 1 < n; ++i) {
        const ActivePt& p0 = (i == 0) ? pts[0] : pts[i - 1];
        const ActivePt& p1 = pts[i];
        const ActivePt& p2 = pts[i + 1];
        const ActivePt& p3 = (i + 2 < n) ? pts[i + 2] : pts[n - 1];

        float segLen = std::hypot(p2.x - p1.x, p2.y - p1.y);
        int subs = std::clamp(static_cast<int>(std::ceil(segLen / (6.0f * dpiScale))), 1, 8);

        for (int s = 1; s <= subs; ++s) {
            float t = static_cast<float>(s) / static_cast<float>(subs);
            float t2 = t * t;
            float t3 = t2 * t;

            float x = 0.5f * ((2.0f * p1.x) +
                              (-p0.x + p2.x) * t +
                              (2.0f * p0.x - 5.0f * p1.x + 4.0f * p2.x - p3.x) * t2 +
                              (-p0.x + 3.0f * p1.x - 3.0f * p2.x + p3.x) * t3);
            float y = 0.5f * ((2.0f * p1.y) +
                              (-p0.y + p2.y) * t +
                              (2.0f * p0.y - 5.0f * p1.y + 4.0f * p2.y - p3.y) * t2 +
                              (-p0.y + 3.0f * p1.y - 3.0f * p2.y + p3.y) * t3);
            float u = p1.u + (p2.u - p1.u) * t;
            dense.push_back({ x, y, u });
        }
    }

    std::vector<float> cumLen(dense.size(), 0.0f);
    for (size_t i = 1; i < dense.size(); ++i) {
        cumLen[i] = cumLen[i - 1] + std::hypot(dense[i].x - dense[i - 1].x, dense[i].y - dense[i - 1].y);
    }
    const float splineLen = cumLen.back();
    if (splineLen < 2.5f * dpiScale) return;

    size_t targetCount = std::clamp<size_t>(
        static_cast<size_t>(std::ceil(splineLen / (7.5f * dpiScale))) + 2,
        6,
        kMaxShaderTrailPoints);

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
        float combinedU = std::min(timeU, spatialU);
        float radius = headRadius * std::pow(combinedU, 1.18f);
        float alpha = trailVisibility * std::pow(combinedU, 1.25f);

        if (k == 0) {
            radius = headRadius;
            alpha = trailVisibility;
        }
        outTrail.push_back({ px, py, radius, alpha });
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

    if (!initialized_) {
        return snap;
    }

    float dt = static_cast<float>(std::clamp(nowSec - lastStepSec_, 0.0005, 0.05));
    lastStepSec_ = nowSec;

    // 1. Prune expired points from speed window & path
    const double speedWindowSec = 0.036;
    while (speedWindow_.size() > 2 && (nowSec - speedWindow_.front().t) > speedWindowSec) {
        speedWindow_.pop_front();
    }

    const double keepTrailSec = static_cast<double>(cfg.trailDurationMs) * 0.001 + 0.05;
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

    float speedTau = (instSpeedDip > smoothSpeedDip_) ? 0.018f : 0.038f;
    float speedAlpha = 1.0f - std::exp(-dt / speedTau);
    smoothSpeedDip_ += (instSpeedDip - smoothSpeedDip_) * speedAlpha;
    if (smoothSpeedDip_ < 1.0f) smoothSpeedDip_ = 0.0f;

    // 3. Update movement direction vector smoothly when traveling
    float netDist = std::hypot(netDx, netDy);
    if (netDist > 3.5f * dpiScale && smoothSpeedDip_ > cfg.morphStartSpeed * 0.45f) {
        float dirX = netDx / netDist;
        float dirY = netDy / netDist;
        float dirBlend = 1.0f - std::exp(-dt / 0.022f);
        moveDirX_ += (dirX - moveDirX_) * dirBlend;
        moveDirY_ += (dirY - moveDirY_) * dirBlend;
        float len = std::hypot(moveDirX_, moveDirY_);
        if (len > 1e-4f) {
            moveDirX_ /= len;
            moveDirY_ /= len;
            moveAngle_ = std::atan2(moveDirY_, moveDirX_);
        }
    }

    // 4. Velocity-driven morph state: 0 = crisp shape, 1 = melted into sleek comet trail
    float targetMorph = SmoothStep(cfg.morphStartSpeed, cfg.morphFullSpeed, smoothSpeedDip_);
    float morphTau = (targetMorph > morph_)
        ? (cfg.morphInMs * 0.001f)
        : (cfg.morphOutMs * 0.001f);
    float morphAlpha = 1.0f - std::exp(-dt / std::max(morphTau, 0.005f));
    morph_ += (targetMorph - morph_) * morphAlpha;
    if (morph_ < 0.0015f && targetMorph == 0.0f) morph_ = 0.0f;
    if (morph_ > 0.9985f && targetMorph == 1.0f) morph_ = 1.0f;

    // Strictly suppress any trail before the cursor actually begins morphing
    float trailTarget = SmoothStep(0.06f, 0.42f, morph_);
    float trailTau = (trailTarget > trailVis_) ? 0.022f : std::min(0.055f, cfg.morphOutMs * 0.00055f);
    trailVis_ += (trailTarget - trailVis_) * (1.0f - std::exp(-dt / std::max(trailTau, 0.008f)));
    if (morph_ <= 0.02f && targetMorph == 0.0f) {
        trailVis_ *= std::exp(-dt / 0.015f);
    }
    if (trailVis_ < 0.003f && trailTarget == 0.0f) {
        trailVis_ = 0.0f;
        if (pathPoints_.size() > 1) {
            ControlPoint latest = pathPoints_.back();
            pathPoints_.clear();
            pathPoints_.push_back(latest);
        }
    }

    // 5. Cross-shape smooth SDF morph state machine (Arrow <-> Hand <-> IBeam <-> Resize <-> Cross <-> Move)
    if (targetShape != currShape_) {
        if (morph_ >= 0.78f) {
            // While melted in full flight, silently adopt the landing shape so it blooms cleanly on stop!
            prevShape_ = targetShape;
            currShape_ = targetShape;
            shapeBlendRaw_ = 1.0f;
        } else if (targetShape == prevShape_ && shapeBlendRaw_ < 0.99f) {
            // Reversing mid-transition: seamlessly rewind from exact current blend ratio (zero pop!)
            std::swap(prevShape_, currShape_);
            shapeBlendRaw_ = 1.0f - shapeBlendRaw_;
        } else {
            prevShape_ = currShape_;
            currShape_ = targetShape;
            shapeBlendRaw_ = 0.0f;
        }
    }

    if (shapeBlendRaw_ < 1.0f) {
        shapeBlendRaw_ = std::min(1.0f, shapeBlendRaw_ + dt / kShapeTransitionSec);
        if (shapeBlendRaw_ >= 0.999f) {
            shapeBlendRaw_ = 1.0f;
            prevShape_ = currShape_;
        }
    }

    // Smooth cubic ease-out for agile, velvety cross-shape transformation
    float invT = 1.0f - shapeBlendRaw_;
    float shapeEased = 1.0f - invT * invT * invT;
    // Delicate 5.5% organic breath pulse during cross-shape transition
    float shapeBreathScale = 1.0f + 0.055f * std::sin(shapeEased * kPi) * (1.0f - morph_);

    // 6. Smoothly align arrow orientation toward velocity direction early during morph
    float orientBlend = SmoothStep(0.02f, 0.36f, morph_);
    float desiredAngle = LerpAngle(kRestAngleRad, moveAngle_, orientBlend);
    float angleTau = (morph_ > 0.05f) ? 0.018f : 0.042f;
    float angleAlpha = 1.0f - std::exp(-dt / angleTau);
    renderAngle_ = LerpAngle(renderAngle_, desiredAngle, angleAlpha);

    // 7. Tactile click spring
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

    // 8. Build smooth ribbon trail
    BuildSmoothTrail(nowSec, dpiScale, cfg, trailVis_, snap.trail);

    // 9. Compute tight physical bounding box covering any shape (including Hand/Resize/IBeam) + trail + glow
    const float pad = (cfg.arrowSize * 1.95f + cfg.trailWidth + 26.0f) * dpiScale;
    float minX = headX_ - pad;
    float minY = headY_ - pad;
    float maxX = headX_ + pad;
    float maxY = headY_ + pad;

    for (const auto& node : snap.trail) {
        float rPad = node.radius + 18.0f * dpiScale;
        minX = std::min(minX, node.x - rPad);
        minY = std::min(minY, node.y - rPad);
        maxX = std::max(maxX, node.x + rPad);
        maxY = std::max(maxY, node.y + rPad);
    }

    if (clickPulse > 0.0f) {
        float ringPad = (cfg.arrowSize * 1.9f + 16.0f) * dpiScale;
        minX = std::min(minX, clickPulseX_ - ringPad);
        minY = std::min(minY, clickPulseY_ - ringPad);
        maxX = std::max(maxX, clickPulseX_ + ringPad);
        maxY = std::max(maxY, clickPulseY_ + ringPad);
    }

    snap.headX = headX_;
    snap.headY = headY_;
    snap.morph = morph_;
    snap.arrowAngle = renderAngle_;
    snap.speedDip = smoothSpeedDip_;
    snap.clickScale = clickScale_ * shapeBreathScale;
    snap.clickPulse = clickPulse;
    snap.clickX = clickPulseX_;
    snap.clickY = clickPulseY_;
    snap.prevShape = static_cast<int>(prevShape_);
    snap.currShape = static_cast<int>(currShape_);
    snap.shapeBlend = shapeEased;
    snap.minX = minX;
    snap.minY = minY;
    snap.maxX = maxX;
    snap.maxY = maxY;

    bool angleSettled = std::abs(WrapAngleDelta(kRestAngleRad, renderAngle_)) < 0.004f;
    bool shapeSettled = (shapeBlendRaw_ >= 1.0f);
    bool trailEmpty = snap.trail.empty();
    bool clickDone = (clickPulse == 0.0f && clickScale_ == 1.0f && !buttonDown_);
    snap.isIdle = (idleSec > 0.08) &&
                  (morph_ == 0.0f) &&
                  (trailVis_ == 0.0f) &&
                  trailEmpty &&
                  shapeSettled &&
                  (!showCursorShape || angleSettled) &&
                  clickDone;

    return snap;
}

} // namespace fc
