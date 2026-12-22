#include "cursor_guard.h"

#include <dwmapi.h>
#include <shellapi.h>
#include <algorithm>
#include <cstring>
#include <cwctype>

namespace fc {

namespace {

// Standard Win32 OEM cursor resource IDs for SetSystemCursor (now 11 unified shapes including Wait/AppStarting!)
struct SlotSpec {
    DWORD ocrId;
    LPCWSTR idcId;
    CursorShape shape;
};

static const SlotSpec kSlots[static_cast<size_t>(CursorShape::Count)] = {
    { 32512, IDC_ARROW,       CursorShape::Arrow       }, // OCR_NORMAL
    { 32649, IDC_HAND,        CursorShape::Hand        }, // OCR_HAND
    { 32513, IDC_IBEAM,       CursorShape::IBeam       }, // OCR_IBEAM
    { 32644, IDC_SIZEWE,      CursorShape::ResizeH     }, // OCR_SIZEWE
    { 32645, IDC_SIZENS,      CursorShape::ResizeV     }, // OCR_SIZENS
    { 32642, IDC_SIZENWSE,    CursorShape::ResizeNWSE  }, // OCR_SIZENWSE
    { 32643, IDC_SIZENESW,    CursorShape::ResizeNESW  }, // OCR_SIZENESW
    { 32515, IDC_CROSS,       CursorShape::Cross       }, // OCR_CROSS
    { 32646, IDC_SIZEALL,     CursorShape::MoveAll     }, // OCR_SIZEALL
    { 32650, IDC_APPSTARTING, CursorShape::AppStarting }, // OCR_APPSTARTING
    { 32514, IDC_WAIT,        CursorShape::Wait        }  // OCR_WAIT
};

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

struct TokenPrivilegeInfo {
    bool elevated = false;
    bool uiAccess = false;
    DWORD integrityRid = SECURITY_MANDATORY_MEDIUM_RID;
};

TokenPrivilegeInfo QueryTokenPrivileges(HANDLE hProc) {
    TokenPrivilegeInfo info{};
    HANDLE hToken = nullptr;
    if (!OpenProcessToken(hProc, TOKEN_QUERY, &hToken)) {
        return info;
    }

    TOKEN_ELEVATION elev{};
    DWORD retLen = 0;
    if (GetTokenInformation(hToken, TokenElevation, &elev, sizeof(elev), &retLen)) {
        info.elevated = (elev.TokenIsElevated != 0);
    }

    DWORD uiAccess = 0;
    if (GetTokenInformation(hToken, TokenUIAccess, &uiAccess, sizeof(uiAccess), &retLen)) {
        info.uiAccess = (uiAccess != 0);
    }

    BYTE ilBuf[256]{};
    if (GetTokenInformation(hToken, TokenIntegrityLevel, ilBuf, sizeof(ilBuf), &retLen)) {
        auto* til = reinterpret_cast<TOKEN_MANDATORY_LABEL*>(ilBuf);
        if (til && til->Label.Sid) {
            UCHAR subAuthCount = *GetSidSubAuthorityCount(til->Label.Sid);
            if (subAuthCount > 0) {
                info.integrityRid = *GetSidSubAuthority(til->Label.Sid, subAuthCount - 1);
            }
        }
    }

    CloseHandle(hToken);
    return info;
}

bool EqualsIgnoreCase(const wchar_t* a, const wchar_t* b) {
    return _wcsicmp(a, b) == 0;
}

// Windows 10/11 Z-Order Band IDs (returned by user32!GetWindowBand)
constexpr DWORD kZbidDefault                = 0;
constexpr DWORD kZbidDesktop                = 1;
constexpr DWORD kZbidUIAccess               = 2;
constexpr DWORD kZbidImmersiveBackground    = 12;
constexpr DWORD kZbidGenuineWindows         = 14;
constexpr DWORD kZbidImmersiveRestricted    = 15;
constexpr DWORD kZbidLock                   = 17;
constexpr DWORD kZbidAboveLockUX            = 18;

// Returns true when `targetBand` sits strictly above `selfBand` in Windows' visual Z-band hierarchy.
bool IsBandAboveSelf(DWORD targetBand, DWORD selfBand) {
    if (targetBand == kZbidDefault || targetBand == selfBand) return false;
    if (targetBand == kZbidImmersiveBackground) return false; // sits below standard desktop

    if (selfBand == kZbidDesktop || selfBand == kZbidDefault) {
        // Every non-desktop, non-background band (UIAccess, Immersive Notification / OpenWith,
        // Shell Flyouts, System Tools, Lock, etc.) renders strictly above ZBID_DESKTOP.
        return true;
    }

    if (selfBand == kZbidUIAccess) {
        // ZBID_UIACCESS renders above standard immersive/shell/system-tools bands,
        // but still sits below Genuine Windows, Restricted, Lock, and Above-Lock UX bands.
        return targetBand == kZbidGenuineWindows ||
               targetBand == kZbidImmersiveRestricted ||
               targetBand == kZbidLock ||
               targetBand == kZbidAboveLockUX ||
               targetBand > kZbidAboveLockUX;
    }

    return targetBand > selfBand;
}

bool IsSecuritySystemProcessName(const wchar_t* exeName) {
    static const wchar_t* kSecProcs[] = {
        L"LockApp.exe",
        L"CredentialUIBroker.exe",
        L"ConsentUI.exe",
        L"SmartScreen.exe",
        L"UserAccountBroker.exe"
    };
    for (const wchar_t* k : kSecProcs) {
        if (EqualsIgnoreCase(exeName, k)) return true;
    }
    return false;
}

// Chromium's window class is shared with Electron games. Only exempt browser
// executables, even for popup video windows that have no browser chrome.
bool IsBrowserProcessName(const wchar_t* name) {
    static constexpr const wchar_t* browsers[] = {
        L"chrome.exe", L"msedge.exe", L"firefox.exe", L"brave.exe", L"chromium.exe",
        L"vivaldi.exe", L"opera.exe", L"arc.exe", L"zen.exe", L"waterfox.exe",
        L"360se.exe", L"360chrome.exe", L"360chromex.exe", L"qqbrowser.exe",
        L"sogouexplorer.exe", L"maxthon.exe", L"floorp.exe"
    };
    for (const auto* browser : browsers) {
        if (EqualsIgnoreCase(name, browser)) return true;
    }
    return false;
}

bool IsCollapsedAutoHideTaskbarStrip(HWND hwnd) {
    wchar_t cls[64]{};
    if (GetClassNameW(hwnd, cls, 64) <= 0) return false;
    if (!EqualsIgnoreCase(cls, L"Shell_TrayWnd") && !EqualsIgnoreCase(cls, L"Shell_SecondaryTrayWnd")) {
        return false;
    }
    RECT rc{};
    if (!GetWindowRect(hwnd, &rc)) return false;
    return (rc.right - rc.left <= 4) || (rc.bottom - rc.top <= 4);
}

bool IsTaskbarThumbnail(HWND hwnd) {
    wchar_t cls[64]{};
    return GetClassNameW(hwnd, cls, 64) > 0 && EqualsIgnoreCase(cls, L"TaskListThumbnailWnd");
}

} // namespace

CursorGuard::CursorGuard() = default;

CursorGuard::~CursorGuard() {
    Shutdown();
}

bool CursorGuard::IsCurrentProcessUIAccess() {
    return QueryTokenPrivileges(GetCurrentProcess()).uiAccess;
}

bool CursorGuard::CreateTransparentCursorSlots() {
    // Give each slot its own unique transparent 32x32 cursor object so Windows maintains
    // a distinct shared HCURSOR handle per slot, enabling exact 1:1 shape identification!
    BYTE andMask[128];
    BYTE xorMask[128];
    std::memset(andMask, 0xFF, sizeof(andMask));
    std::memset(xorMask, 0x00, sizeof(xorMask));

    for (size_t i = 0; i < kSlotCount; ++i) {
        transparentCursors_[i] = CreateCursor(
            GetModuleHandleW(nullptr),
            static_cast<int>(i), 0, // distinct dummy hotspot on invisible 32x32 avoids OS dedup
            32, 32,
            andMask, xorMask);
        if (!transparentCursors_[i]) return false;
    }
    return true;
}

bool CursorGuard::Initialize() {
    if (initialized_) return true;

    // Start from clean Windows cursors so we capture genuine native originals
    EmergencyRestoreSystemCursors();

    auto selfPriv = QueryTokenPrivileges(GetCurrentProcess());
    selfElevated_ = selfPriv.elevated;
    selfUIAccess_ = selfPriv.uiAccess;
    selfOverlayBand_ = selfUIAccess_ ? kZbidUIAccess : kZbidDesktop;
    selfBandQueried_ = false;

    HMODULE hUser32 = GetModuleHandleW(L"user32.dll");
    if (hUser32) {
        getWindowBand_ = reinterpret_cast<GetWindowBandFn>(GetProcAddress(hUser32, "GetWindowBand"));
    }

    for (size_t i = 0; i < kSlotCount; ++i) {
        HCURSOR shared = LoadCursorW(nullptr, kSlots[i].idcId);
        sharedHandles_[i] = shared;
        if (shared) {
            savedCursors_[i] = static_cast<HCURSOR>(CopyIcon(shared));
        }
    }

    if (!CreateTransparentCursorSlots()) {
        return false;
    }
    initialized_ = true;
    return true;
}

void CursorGuard::Shutdown() {
    cursorsHidden_ = false;
    selfBandQueried_ = false;
    lastRestoreAttemptMs_ = 0;
    EmergencyRestoreSystemCursors();

    for (size_t i = 0; i < kSlotCount; ++i) {
        if (transparentCursors_[i]) {
            DestroyCursor(transparentCursors_[i]);
            transparentCursors_[i] = nullptr;
        }
        if (savedCursors_[i]) {
            DestroyCursor(savedCursors_[i]);
            savedCursors_[i] = nullptr;
        }
        sharedHandles_[i] = nullptr;
    }
    initialized_ = false;
}

void CursorGuard::EmergencyRestoreSystemCursors() {
    SystemParametersInfoW(SPI_SETCURSORS, 0, nullptr, 0);
}

void CursorGuard::SetCursorsHidden(bool hide) {
    if (!initialized_ || cursorsHidden_ == hide) return;

    if (hide) {
        bool anySucceeded = false;
        for (size_t i = 0; i < kSlotCount; ++i) {
            if (!transparentCursors_[i]) continue;
            HCURSOR copy = static_cast<HCURSOR>(CopyIcon(transparentCursors_[i]));
            if (copy) {
                if (SetSystemCursor(copy, kSlots[i].ocrId)) {
                    anySucceeded = true;
                } else {
                    DestroyCursor(copy);
                }
            }
            sharedHandles_[i] = LoadCursorW(nullptr, kSlots[i].idcId);
        }
        if (anySucceeded) {
            cursorsHidden_ = true;
            lastRestoreAttemptMs_ = 0;
        }
    } else {
        // Throttle retries if a prior restore failed transiently (e.g. restricted desktop switch)
        ULONGLONG nowMs = GetTickCount64();
        if (lastRestoreAttemptMs_ != 0 && (nowMs - lastRestoreAttemptMs_ < 250)) {
            return;
        }
        lastRestoreAttemptMs_ = nowMs;

        bool allRestored = true;
        for (size_t i = 0; i < kSlotCount; ++i) {
            if (savedCursors_[i]) {
                HCURSOR copy = static_cast<HCURSOR>(CopyIcon(savedCursors_[i]));
                if (copy) {
                    if (!SetSystemCursor(copy, kSlots[i].ocrId)) {
                        DestroyCursor(copy);
                        allRestored = false;
                    }
                } else {
                    allRestored = false;
                }
            } else {
                allRestored = false;
            }
            sharedHandles_[i] = LoadCursorW(nullptr, kSlots[i].idcId);
        }
        bool restored = allRestored;
        if (!restored) {
            if (nowMs - lastEmergencyRestoreMs_ >= 1000) {
                lastEmergencyRestoreMs_ = nowMs;
                if (SystemParametersInfoW(SPI_SETCURSORS, 0, nullptr, 0) != FALSE) {
                    restored = true;
                }
            }
            for (size_t i = 0; i < kSlotCount; ++i) {
                sharedHandles_[i] = LoadCursorW(nullptr, kSlots[i].idcId);
            }
        }
        if (restored) {
            cursorsHidden_ = false;
            lastRestoreAttemptMs_ = 0;
        }
    }
}

bool CursorGuard::DetectShapeFromHandle(HCURSOR hCur, CursorShape& outShape) const {
    if (!hCur) return false;
    for (size_t i = 0; i < kSlotCount; ++i) {
        if (hCur == sharedHandles_[i] || hCur == LoadCursorW(nullptr, kSlots[i].idcId)) {
            outShape = kSlots[i].shape;
            return true;
        }
    }
    return false;
}

bool CursorGuard::IsFullscreenAppActive(HWND fg) const {
    // Pure local Win32 check (zero Explorer/Shell RPC like SHQueryUserNotificationState,
    // which can block when installers refresh Shell icons or Explorer is busy).
    if (!fg || !IsWindowVisible(fg) || IsIconic(fg)) return false;

    wchar_t cls[64]{};
    GetClassNameW(fg, cls, 64);
    if (wcscmp(cls, L"Progman") == 0 ||
        wcscmp(cls, L"WorkerW") == 0 ||
        wcscmp(cls, L"Shell_TrayWnd") == 0 ||
        wcscmp(cls, L"Shell_SecondaryTrayWnd") == 0) {
        return false;
    }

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

    if (wr.left <= mi.rcMonitor.left &&
        wr.top <= mi.rcMonitor.top &&
        wr.right >= mi.rcMonitor.right &&
        wr.bottom >= mi.rcMonitor.bottom) {
        if (IsWindowCloaked(fg)) return false;
        DWORD pid = 0;
        GetWindowThreadProcessId(fg, &pid);
        HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
        if (!process) return true;
        wchar_t path[1024]{};
        DWORD length = static_cast<DWORD>(std::size(path));
        const BOOL found = QueryFullProcessImageNameW(process, 0, path, &length);
        CloseHandle(process);
        if (!found) return true;
        const wchar_t* slash = wcsrchr(path, L'\\');
        return !IsBrowserProcessName(slash ? slash + 1 : path);
    }
    return false;
}

// Returns true ONLY when Windows strictly forbids our overlay from sitting above this window:
//  - Strictly higher Z-Order Band (authoritative user32!GetWindowBand)
//  - Security/Lock/UAC dialog process
//  - Elevated/UIAccess topmost process when FluidCursor itself lacks matching privilege
// NOTE: Does NOT blindly blacklist same-band ZBID_DESKTOP windows like Shell_TrayWnd (Win11 Taskbar),
// ApplicationFrameWindow (Win11 Settings/Store/Terminal), or TopLevelWindowForOverflowXamlIsland!
bool CursorGuard::IsStrictlyUnliftableWindow(HWND hitHwnd, HWND rootHwnd, DWORD selfBand) const {
    HWND bandTarget = rootHwnd ? rootHwnd : hitHwnd;
    if (!bandTarget) return false;

    // 1. Authoritative kernel Z-Order Band comparison
    if (getWindowBand_) {
        DWORD targetBand = 0;
        if (getWindowBand_(bandTarget, &targetBand) && IsBandAboveSelf(targetBand, selfBand)) {
            return true;
        }
        if (hitHwnd && hitHwnd != bandTarget) {
            DWORD hitBand = 0;
            if (getWindowBand_(hitHwnd, &hitBand) && IsBandAboveSelf(hitBand, selfBand)) {
                return true;
            }
        }
    }

    DWORD pid = 0;
    GetWindowThreadProcessId(bandTarget, &pid);
    if (pid == 0 || pid == GetCurrentProcessId()) {
        return false;
    }

    HANDLE hProc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!hProc) {
        // Access denied indicates a protected / elevated / PPL system process
        return (GetLastError() == ERROR_ACCESS_DENIED);
    }

    bool unliftable = false;
    auto priv = QueryTokenPrivileges(hProc);

    // Check if the window is actually topmost before treating an elevated app as unliftable
    // (a normal non-topmost elevated window sits BELOW our WS_EX_TOPMOST overlay cleanly!).
    LONG_PTR exStyle = GetWindowLongPtrW(bandTarget, GWL_EXSTYLE);
    bool targetIsTopmost = (exStyle & WS_EX_TOPMOST) != 0;
    if (targetIsTopmost &&
        ((!selfElevated_ && !selfUIAccess_ && priv.elevated) ||
         (!selfUIAccess_ && priv.uiAccess) ||
         (!selfElevated_ && !selfUIAccess_ && priv.integrityRid >= SECURITY_MANDATORY_HIGH_RID))) {
        unliftable = true;
    }

    if (!unliftable) {
        wchar_t pathBuf[MAX_PATH]{};
        DWORD pathLen = MAX_PATH;
        if (QueryFullProcessImageNameW(hProc, 0, pathBuf, &pathLen) && pathLen > 0) {
            const wchar_t* slash = wcsrchr(pathBuf, L'\\');
            const wchar_t* exeName = slash ? (slash + 1) : pathBuf;
            if (IsSecuritySystemProcessName(exeName)) {
                unliftable = true;
            }
        }
    }

    CloseHandle(hProc);
    return unliftable;
}

bool CursorGuard::IsPointOccludedAboveOverlays(
    POINT pt,
    const std::vector<HWND>& overlayWindows,
    bool& outRequestTopmost) {

    outRequestTopmost = false;

    if (!selfBandQueried_ && !overlayWindows.empty() && getWindowBand_) {
        DWORD queried = 0;
        if (getWindowBand_(overlayWindows[0], &queried) && queried != kZbidDefault) {
            selfOverlayBand_ = queried;
            selfBandQueried_ = true;
        }
    }

    // Fast path: check window directly under cursor for hung-app safety or strictly higher OS band
    HWND hit = WindowFromPoint(pt);
    if (hit) {
        HWND hitRoot = GetAncestor(hit, GA_ROOT);
        if (!hitRoot) hitRoot = hit;
        if (!IsOwnOverlay(hitRoot, overlayWindows)) {
            if (IsHungAppWindow(hitRoot)) {
                return true;
            }
            if (hit != cachedHit_ || hitRoot != cachedHitRoot_) {
                cachedHit_ = hit;
                cachedHitRoot_ = hitRoot;
                cachedHitUnliftable_ = IsStrictlyUnliftableWindow(hit, hitRoot, selfOverlayBand_);
                lastZOrderPollMs_ = 0; // re-verify live Z-order immediately on window transition
            }
            if (cachedHitUnliftable_) {
                return true;
            }
        }
    }

    const ULONGLONG nowMs = GetTickCount64();
    if (nowMs - lastZOrderPollMs_ < 16) {
        return cachedZOrderOccluded_;
    }
    lastZOrderPollMs_ = nowMs;
    cachedZOrderOccluded_ = false;

    if (overlayWindows.empty()) return false;

    HWND targetOverlay = nullptr;
    for (HWND o : overlayWindows) {
        RECT r{};
        if (GetWindowRect(o, &r) && PtInRect(&r, pt)) {
            targetOverlay = o;
            break;
        }
    }
    // Never suppress the native cursor on an unattached monitor or a hidden overlay.
    if (!targetOverlay || !IsWindowVisible(targetOverlay) || IsIconic(targetOverlay) ||
        IsWindowCloaked(targetOverlay)) {
        cachedZOrderOccluded_ = true;
        return true;
    }

    // Ground-truth DWM compositor Z-order walk: ONLY yield if a visible, non-cloaked window
    // covering `pt` is ACTUALLY sitting above `targetOverlay` AND cannot be lifted over!
    int inspected = 0;
    for (HWND w = GetWindow(targetOverlay, GW_HWNDPREV);
         w != nullptr && inspected < 256;
         w = GetWindow(w, GW_HWNDPREV), ++inspected) {

        if (IsOwnOverlay(w, overlayWindows)) continue;
        if (!IsWindowVisible(w) || IsIconic(w)) continue;

        RECT wr{};
        if (!GetWindowRect(w, &wr)) continue;
        if (wr.right - wr.left <= 2 || wr.bottom - wr.top <= 2) continue;
        if (!PtInRect(&wr, pt)) continue;

        // A thumbnail may use a transparent layered host while Peek is animating.
        const bool thumbnail = IsTaskbarThumbnail(w);
        LONG_PTR exStyle = GetWindowLongPtrW(w, GWL_EXSTYLE);
        if (!thumbnail && (exStyle & WS_EX_TRANSPARENT) && (exStyle & WS_EX_LAYERED)) continue;

        if (IsWindowCloaked(w)) continue;

        // Never fight the 2px collapsed auto-hide taskbar trigger strip
        if (IsCollapsedAutoHideTaskbarStrip(w)) {
            continue;
        }

        if (!IsStrictlyUnliftableWindow(w, w, selfOverlayBand_)) {
            // Same-band topmost popup (e.g. clicked Taskbar, Tray Overflow, #32768 context menu,
            // Win11 Settings popup): lift our overlay smoothly above it!
            if (w != lastLiftAttemptHwnd_) {
                lastLiftAttemptHwnd_ = w;
                liftAttemptsForHwnd_ = 0;
                lastLiftAttemptMs_ = 0;
            }
            if (liftAttemptsForHwnd_ == 0 || (nowMs - lastLiftAttemptMs_ >= 1500)) {
                ++liftAttemptsForHwnd_;
                lastLiftAttemptMs_ = nowMs;
                outRequestTopmost = true;
                lastZOrderPollMs_ = 0;
                // Brief grace window on first lift attempt so same-band lifts don't flash native cursor
                if (!thumbnail && liftAttemptsForHwnd_ == 1) {
                    return false;
                }
            }
            if (!thumbnail && liftAttemptsForHwnd_ == 1 && (nowMs - lastLiftAttemptMs_ < 45)) {
                return false;
            }
        }

        cachedZOrderOccluded_ = true;
        return true;
    }

    // No visible window above our overlay at `pt`: reset stubborn-lift tracker
    lastLiftAttemptHwnd_ = nullptr;
    liftAttemptsForHwnd_ = 0;
    return false;
}

CursorGuardState CursorGuard::Update(
    bool userEnabled,
    bool wantHideSystemCursors,
    bool pauseInFullscreen,
    bool desktopAccessible,
    POINT cursorPt,
    const std::vector<HWND>& overlayWindows) {

    CursorGuardState result{};
    result.mode = CursorControlMode::Suspended;
    result.shape = CursorShape::Arrow;

    if (!desktopAccessible) {
        SetCursorsHidden(false);
        return result;
    }

    if (!userEnabled || overlayWindows.empty()) {
        SetCursorsHidden(false);
        return result;
    }

    const ULONGLONG nowMs = GetTickCount64();
    if (pauseInFullscreen) {
        HWND foreground = GetForegroundWindow();
        if (foreground != lastForeground_ || nowMs - lastFullscreenCheckMs_ >= 250) {
            lastForeground_ = foreground;
            lastFullscreenCheckMs_ = nowMs;
            cachedFullscreen_ = IsFullscreenAppActive(foreground);
        }
        if (cachedFullscreen_) {
            SetCursorsHidden(false);
            return result;
        }
    }

    CURSORINFO ci{};
    ci.cbSize = sizeof(ci);
    if (!GetCursorInfo(&ci) || (ci.flags & CURSOR_SHOWING) == 0) {
        SetCursorsHidden(false);
        return result;
    }

    bool requestTopmost = false;
    bool rawOccluded = IsPointOccludedAboveOverlays(cursorPt, overlayWindows, requestTopmost);
    result.requestTopmostRefresh = requestTopmost;
    if (rawOccluded != occludedState_) {
        if (rawOccluded || (nowMs - lastOcclusionChangeMs_ >= 40)) {
            occludedState_ = rawOccluded;
            lastOcclusionChangeMs_ = nowMs;
        }
    }

    if (occludedState_) {
        SetCursorsHidden(false);
        return result;
    }

    if (!wantHideSystemCursors) {
        SetCursorsHidden(false);
        result.mode = CursorControlMode::TrailOnly;
        return result;
    }

    // Hide all 11 standard system slots (including IDC_WAIT / IDC_APPSTARTING!)
    // so our unified GPU SDF renderer draws every shape & animated spinner smoothly!
    SetCursorsHidden(true);

    CursorShape detected = CursorShape::Arrow;
    if (DetectShapeFromHandle(ci.hCursor, detected)) {
        result.mode = CursorControlMode::CustomCursorAndTrail;
        result.shape = detected;
        return result;
    }

    // Unrecognized custom application cursor (e.g. Photoshop brush):
    // OS still shows the genuine custom cursor; we render trail only when fast-moving.
    result.mode = CursorControlMode::TrailOnly;
    result.shape = CursorShape::Arrow;
    return result;
}

} // namespace fc
