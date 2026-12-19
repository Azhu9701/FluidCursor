#pragma once

#include "config.h"
#include <deque>
#include <vector>
#include <cstdint>

namespace fc {

struct TrailNode {
    float x = 0.0f;       // Virtual screen physical pixel X
    float y = 0.0f;       // Virtual screen physical pixel Y
    float radius = 0.0f;  // Physical pixel radius at this node
    float alpha = 0.0f;   // Normalized intensity [0..1]
};

struct MotionSnapshot {
    // Current smoothed head position in virtual screen physical pixels
    float headX = 0.0f;
    float headY = 0.0f;
    float dpiScale = 1.0f;

    // Core morph state: 0 = crisp Skydive arrow, 1 = fully melted into fluid trail
    float morph = 0.0f;
    float arrowAngle = -2.02458f; // Radians; rest angle ~ -116 deg (upper-left)
    float speedDip = 0.0f;        // Smoothed speed in DIPs/sec
    float clickScale = 1.0f;      // Subtle press feedback scale
    float clickPulse = 0.0f;      // 0..1 expanding click ripple progress (0 = none)
    float clickX = 0.0f;
    float clickY = 0.0f;

    // Resampled smooth Catmull-Rom ribbon nodes (index 0 = head, back = tail)
    std::vector<TrailNode> trail;

    // Bounding box in virtual screen physical pixels covering arrow + trail + glow
    float minX = 0.0f;
    float minY = 0.0f;
    float maxX = 0.0f;
    float maxY = 0.0f;

    // True when motion, morph, trail, and click animations have completely settled
    bool isIdle = true;
};

class MotionEngine {
public:
    static constexpr size_t kMaxShaderTrailPoints = 48;
    // Standard upper-left pointer orientation (-116 deg in screen Y-down coords:
    // +x = right, +y = down; upper-left has dx < 0, dy < 0 -> ~ -2.025 rad)
    static constexpr float kRestAngleRad = -2.0245819f;

    MotionEngine();

    void Reset(float x, float y, double nowSec, float dpiScale);

    // Record high-frequency pointer sample (physical pixels, QPC seconds)
    void PushSample(float x, float y, double nowSec);

    // Notify mouse button down/up for subtle tactile feedback
    void OnMouseButton(bool down, float x, float y, double nowSec);

    // Advance physics/morph state machine and produce render snapshot
    MotionSnapshot Step(double nowSec, float dpiScale, const AppConfig& cfg, bool showArrow);

private:
    struct RawSample {
        float x;
        float y;
        double t;
    };

    struct ControlPoint {
        float x;
        float y;
        double t;
    };

    static float SmoothStep(float edge0, float edge1, float x);
    static float WrapAngleDelta(float target, float current);
    static float LerpAngle(float a, float b, float t);

    void BuildSmoothTrail(
        double nowSec,
        float dpiScale,
        const AppConfig& cfg,
        float trailVisibility,
        std::vector<TrailNode>& outTrail) const;

    std::deque<RawSample> speedWindow_;
    std::deque<ControlPoint> pathPoints_;

    bool initialized_ = false;
    double lastStepSec_ = 0.0;
    double lastMoveSec_ = 0.0;

    float headX_ = 0.0f;
    float headY_ = 0.0f;

    float smoothSpeedDip_ = 0.0f;
    float morph_ = 0.0f;
    float trailVis_ = 0.0f;

    float moveDirX_ = -0.43837f;
    float moveDirY_ = -0.89879f;
    float moveAngle_ = kRestAngleRad;
    float renderAngle_ = kRestAngleRad;

    bool buttonDown_ = false;
    float clickScale_ = 1.0f;
    float clickScaleVel_ = 0.0f;
    double clickPulseStartSec_ = -10.0;
    float clickPulseX_ = 0.0f;
    float clickPulseY_ = 0.0f;
};

} // namespace fc
