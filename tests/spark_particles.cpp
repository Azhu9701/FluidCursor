// From a VS x64 developer prompt:
// cl /std:c++20 /EHsc /DNOMINMAX /DUNICODE /I src tests\spark_particles.cpp src\motion_engine.cpp
#include "motion_engine.h"

#include <cassert>
#include <cmath>
#include <cstdio>

int main() {
    for (int hz : {60, 144, 240}) {
        for (float dpi : {1.0f, 1.5f, 2.0f}) {
            fc::AppConfig cfg;
            fc::MotionEngine engine;
            float x = -1200.0f;
            double t = 0.0;
            engine.Reset(x, 0, t, dpi);
            auto move = [&](float dipPerSec) {
                t += 1.0 / hz;
                x += dipPerSec * dpi / hz;
                engine.PushSample(x, 0, t);
                return engine.Step(t, dpi, cfg, true);
            };

            for (int i = 0; i < hz / 2; ++i) {
                auto slow = move(180);
                assert(slow.sparks.empty());
            }
            fc::MotionSnapshot swipe;
            for (int i = 0; i < hz; ++i) {
                swipe = move(2500);
                assert(swipe.sparks.size() <= fc::MotionEngine::kMaxSparks);
                for (const auto& s : swipe.sparks) {
                    assert(s.dx < 0 && s.x <= x);
                    assert(std::abs(s.dy) < 0.01f);
                    assert(std::abs(s.y) <= 1.05f * cfg.trailWidth * dpi);
                    assert(s.x >= swipe.minX && s.x <= swipe.maxX);
                    assert(s.y >= swipe.minY && s.y <= swipe.maxY);
                    assert(s.alpha >= 0 && s.alpha <= 1);
                }
            }
            assert(!swipe.sparks.empty());
            auto stop = move(0);
            assert(!stop.sparks.empty() && !stop.isIdle);
            const auto& before = swipe.sparks.back();
            const auto& after = stop.sparks.back();
            assert(after.x < before.x && std::abs(after.dx) < std::abs(before.dx));
            assert(after.alpha < before.alpha);
            t += 0.30;
            auto expired = engine.Step(t, dpi, cfg, true);
            assert(expired.sparks.empty());

            for (int i = 0; i < hz / 4; ++i) swipe = move(2500);
            assert(!swipe.sparks.empty());
            cfg.sparkParticles = false;
            auto disabled = move(2500);
            assert(disabled.sparks.empty() && !disabled.trail.empty());
            cfg.sparkParticles = true;
            for (int i = 0; i < hz / 4; ++i) swipe = move(2500);
            assert(!swipe.sparks.empty());
            engine.Reset(x, 0, t, dpi);
            auto reset = move(0);
            assert(reset.sparks.empty());
            std::printf("Sparks passed at %d Hz, %.1fx DPI\n", hz, dpi);
        }
    }
}
