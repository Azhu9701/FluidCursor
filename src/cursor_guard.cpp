#include "cursor_guard.h"

#include <dwmapi.h>
#include <shellapi.h>
#include <algorithm>
#include <cstring>

namespace fc {

#ifndef OCR_NORMAL
#define OCR_NORMAL 32512
#endif

namespace {

bool IsWindowCloaked(HWND hwnd) {
    DWORD cloaked = 0;
    HRESULT hr = DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked, sizeof(cloaked));
    return SUCCEEDED(hr) && cloaked != 0;
}

bool IsOwnOverlay(HWND hwnd, const std::vector<HWND>& overlays) {
    for (HWND o : overlays) {
        if (o == hwnd) return true;
    }
    return false;
}

} // namespace

CursorGuard::CursorGuard() = default;

CursorGuard::~CursorGuard() {
    Shutdown();
}

bool CursorGuard::CreateTransparentCursor() {
    // Standard 32x32 completely transparent cursor (AND = 0xFF, XOR = 0x00)
    BYTE andMask[128];
    BYTE xorMask[128];
    std::memset(andMask, 0xFF, sizeof(andMask));
    std::memset(xorMask, 0x00, sizeof(xorMask));
    transparentCursor_ = CreateCursor(
        GetModuleHandleW(nullptr),
        0, 0, 32, 32,
        andMask, xorMask);
    return transparentCursor_ != nullptr;
}

bool CursorGuard::Initialize() {
    if (initialized_) return true;

    // Reset to clean Windows cursor scheme first so we never capture a stale invisible cursor
    EmergencyRestoreSystemCursors();

    sharedArrowHandle_ = LoadCursorW(nullptr, IDC_ARROW);
    if (sharedArrowHandle_) {
        savedNormalCursor_ = static_cast<HCURSOR>(CopyIcon(sharedArrowHandle_));
    }
    if (!CreateTransparentCursor()) {
        return false;
    }
    initialized_ = true;
    return true;
}

void CursorGuard::Shutdown() {
    if (arrowHidden_) {
        arrowHidden_ = false;
    }
    // Always restore full Windows cursor scheme on clean shutdown
    EmergencyRestoreSystemCursors();

    if (transparentCursor_) {
        DestroyCursor(transparentCursor_);
        transparentCursor_ = nullptr;
    }
    if (savedNormalCursor_) {
        DestroyCursor(savedNormalCursor_);
        savedNormalCursor_ = nullptr;
    }
    initialized_ = false;
}

void CursorGuard::EmergencyRestoreSystemCursors() {
    SystemParametersInfoW(SPI_SETCURSORS, 0, nullptr, 0);
}

void CursorGuard::SetArrowHidden(bool hide) {
    if (!initialized_ || arrowHidden_ == hide) return;

    if (hide) {
        HCURSOR copy = static_cast<HCURSOR>(CopyIcon(transparentCursor_));
        if (copy) {
            if (SetSystemCursor(copy, OCR_NORMAL)) {
                arrowHidden_ = true;
                sharedArrowHandle_ = LoadCursorW(nullptr, IDC_ARROW);
            } else {
                DestroyCursor(copy);
            }
        }
    } else {
        bool restoredFast = false;
        if (savedNormalCursor_) {
            HCURSOR copy = static_cast<HCURSOR>(CopyIcon(savedNormalCursor_));
            if (copy) {
                if (SetSystemCursor(copy, OCR_NORMAL)) {
                    restoredFast = true;
                } else {
                    DestroyCursor(copy);
                }
            }
        }
        if (!restoredFast) {
            EmergencyRestoreSystemCursors();
        }
        arrowHidden_ = false;
        sharedArrowHandle_ = LoadCursorW(nullptr, IDC_ARROW);
    }
}

bool CursorGuard::IsFullscreenAppActive() const {
    QUERY_USER_NOTIFICATION_STATE state = QUNS_ACCEPTS_NOTIFICATIONS;
    if (SUCCEEDED(SHQueryUserNotificationState(&state))) {
        if (state == QUNS_RUNNING_D3D_FULL_SCREEN || state == QUNS_PRESENTATION_MODE) {
            return true;
        }
    }

    HWND fg = GetForegroundWindow();
    if (!fg || !IsWindowVisible(fg)) return false;

    // Ignore desktop shell windows
    wchar_t cls[64]{};
    GetClassNameW(fg, cls, 64);
    if (wcscmp(cls, L"Progman") == 0 ||
        wcscmp(cls, L"WorkerW") == 0 ||
        wcscmp(cls, L"Shell_TrayWnd") == 0 ||
        wcscmp(cls, L"Shell_SecondaryTrayWnd") == 0) {
        return false;
    }

    // Check if foreground window is borderless fullscreen covering entire monitor
    LONG_PTR style = GetWindowLongPtrW(fg, GWL_STYLE);
    if ((style & WS_CAPTION) != 0) {
        return false;
    }

    RECT wr{};
    if (!GetWindowRect(fg, &wr)) return false;
    HMONITOR mon = MonitorFromWindow(fg, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoW(mon, &mi)) return false;

    bool coversMonitor =
        wr.left <= mi.rcMonitor.left &&
        wr.top <= mi.rcMonitor.top &&
        wr.right >= mi.rcMonitor.right &&
        wr.bottom >= mi.rcMonitor.bottom;
    return coversMonitor;
}

bool CursorGuard::IsPointOccludedAboveOverlays(
    POINT pt,
    const std::vector<HWND>& overlayWindows) const {

    if (overlayWindows.empty()) return false;

    // Find which overlay covers pt
    HWND targetOverlay = nullptr;
    for (HWND o : overlayWindows) {
        RECT r{};
        if (GetWindowRect(o, &r) && PtInRect(&r, pt)) {
            targetOverlay = o;
            break;
        }
    }
    if (!targetOverlay) return false;

    // Walk top-level windows above our overlay (usually only a handful of topmost windows)
    int inspected = 0;
    for (HWND w = GetTopWindow(nullptr); w != nullptr && inspected < 48; w = GetWindow(w, GW_HWNDNEXT), ++inspected) {
        if (w == targetOverlay) {
            // Reached our overlay with nothing opaque above it at cursor position
            return false;
        }
        if (IsOwnOverlay(w, overlayWindows)) continue;
        if (!IsWindowVisible(w) || IsIconic(w)) continue;
        if (IsWindowCloaked(w)) continue;

        LONG_PTR exStyle = GetWindowLongPtrW(w, GWL_EXSTYLE);
        // Ignore click-through transparent overlays
        if ((exStyle & WS_EX_TRANSPARENT) && (exStyle & WS_EX_LAYERED)) continue;

        RECT wr{};
        if (!GetWindowRect(w, &wr)) continue;
        if (wr.right - wr.left <= 2 || wr.bottom - wr.top <= 2) continue;

        if (PtInRect(&wr, pt)) {
            // A real visible window (e.g. taskbar, Start menu, elevated admin app) sits above our overlay here
            return true;
        }
    }
    return false;
}

CursorControlMode CursorGuard::Update(
    bool userEnabled,
    bool wantHideSystemArrow,
    bool pauseInFullscreen,
    POINT cursorPt,
    const std::vector<HWND>& overlayWindows) {

    if (!userEnabled) {
        SetArrowHidden(false);
        return CursorControlMode::Suspended;
    }

    const ULONGLONG nowMs = GetTickCount64();
    if (pauseInFullscreen) {
        if (nowMs - lastFullscreenCheckMs_ >= 250) {
            lastFullscreenCheckMs_ = nowMs;
            cachedFullscreen_ = IsFullscreenAppActive();
        }
        if (cachedFullscreen_) {
            SetArrowHidden(false);
            return CursorControlMode::Suspended;
        }
    }

    CURSORINFO ci{};
    ci.cbSize = sizeof(ci);
    if (!GetCursorInfo(&ci) || (ci.flags & CURSOR_SHOWING) == 0) {
        // System/game intentionally hid cursor
        SetArrowHidden(false);
        return CursorControlMode::Suspended;
    }

    // Throttle Z-order occlusion traversal to ~16Hz (60ms) to avoid excessive DWM IPC at 160Hz+
    if (nowMs - lastOcclusionPollMs_ >= 60) {
        lastOcclusionPollMs_ = nowMs;
        cachedRawOccluded_ = IsPointOccludedAboveOverlays(cursorPt, overlayWindows);
    }
    bool rawOccluded = cachedRawOccluded_;
    if (rawOccluded != occludedState_) {
        // Immediate reveal on occlusion so user never loses cursor; short 70ms hysteresis on re-hiding
        if (rawOccluded || (nowMs - lastOcclusionChangeMs_ >= 70)) {
            occludedState_ = rawOccluded;
            lastOcclusionChangeMs_ = nowMs;
        }
    }

    if (occludedState_) {
        SetArrowHidden(false);
        return CursorControlMode::Suspended;
    }

    // Check if the active system cursor is the standard arrow
    bool isStandardArrow = (ci.hCursor == sharedArrowHandle_) ||
                           (ci.hCursor == LoadCursorW(nullptr, IDC_ARROW));

    if (wantHideSystemArrow && isStandardArrow) {
        SetArrowHidden(true);
        return CursorControlMode::CustomArrowAndTrail;
    }

    if (!wantHideSystemArrow) {
        SetArrowHidden(false);
        return CursorControlMode::TrailOnly;
    }

    // Specialized cursor active (I-beam, resize, hand, app custom):
    // We can keep OCR_NORMAL hidden (doesn't affect I-beam/resize) and render subtle trail only.
    // Wait: keeping OCR_NORMAL hidden avoids flicker when moving rapidly across text fields!
    SetArrowHidden(true);
    return CursorControlMode::TrailOnly;
}

} // namespace fc
