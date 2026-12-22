// cl /std:c++20 /EHsc /utf-8 /DNOMINMAX /Isrc tests\grab_motion.cpp src\motion_engine.cpp
#include "../src/motion_engine.h"
#include <cassert>

int main() {
    using namespace fc;
    for (int hz : {60, 144, 240}) {
        for (bool pulse : {false, true}) {
            MotionEngine engine;
            AppConfig cfg;
            cfg.clickPulse = pulse;
            double t = 0;
            engine.Reset(100, 100, t, 1, CursorShape::Grab);
            bool sawRipple = false;
            for (int frame = 0; frame < hz; ++frame) {
                // Release once during the transition, then complete a full grip.
                const bool down = frame < hz / 16 || (frame >= hz / 4 && frame < hz * 3 / 4);
                if (!frame || frame == hz / 16 || frame == hz / 4 || frame == hz * 3 / 4)
                    engine.OnMouseButton(down, 100, 100, t);
                t += 1.0 / hz;
                auto s = engine.Step(t, 1, cfg, true, down ? CursorShape::Grabbing : CursorShape::Grab);
                assert(s.clickScale == 1.0f && s.morph == 0.0f);
                sawRipple |= s.clickPulse > 0;
            }
            assert(sawRipple == pulse);
            engine.Reset(100, 100, t, 1, CursorShape::Arrow);
            engine.OnMouseButton(true, 100, 100, t);
            auto arrow = engine.Step(t + 1.0 / hz, 1, cfg, true, CursorShape::Arrow);
            assert((arrow.clickScale < 1.0f) == pulse);
        }
    }
}
