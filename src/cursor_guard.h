#pragma once

#include <Windows.h>
#include <vector>

namespace fc {

enum class CursorControlMode {
    CustomArrowAndTrail, // Standard arrow hidden; render Skydive morphing arrow + trail
    TrailOnly,           // Specialized cursor (I-beam, resize, hand, app custom) active; keep native cursor + subtle trail
    Suspended            // Cursor hidden by app/game, fullscreen game, occluded by elevated window, or user paused
};

class CursorGuard {
public:
    CursorGuard();
    ~CursorGuard();

    bool Initialize();
    void Shutdown();

    // Emergency restore safe to call from crash/exit handlers
    static void EmergencyRestoreSystemCursors();

    // Update hiding state and determine what the overlay should render this frame.
    // overlayWindows: list of our own overlay HWNDs to ignore during Z-order occlusion checks.
    CursorControlMode Update(
        bool userEnabled,
        bool wantHideSystemArrow,
        bool pauseInFullscreen,
        POINT cursorPt,
        const std::vector<HWND>& overlayWindows);

    bool IsSystemArrowHidden() const { return arrowHidden_; }

private:
    bool CreateTransparentCursor();
    void SetArrowHidden(bool hide);
    bool IsFullscreenAppActive() const;
    bool IsPointOccludedAboveOverlays(POINT pt, const std::vector<HWND>& overlayWindows) const;

    HCURSOR transparentCursor_ = nullptr;
    HCURSOR savedNormalCursor_ = nullptr;
    HCURSOR sharedArrowHandle_ = nullptr;

    bool initialized_ = false;
    bool arrowHidden_ = false;
    bool occludedState_ = false;
    bool cachedRawOccluded_ = false;
    ULONGLONG lastOcclusionPollMs_ = 0;
    ULONGLONG lastOcclusionChangeMs_ = 0;
    ULONGLONG lastFullscreenCheckMs_ = 0;
    bool cachedFullscreen_ = false;
};

} // namespace fc
