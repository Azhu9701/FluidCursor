#include "cursor_guard.h"

#include <dwmapi.h>
#include <magnification.h>
#include <shellapi.h>
#include <algorithm>
#include <atomic>
#include <cstring>
#include <cwctype>

#pragma comment(lib, "Magnification.lib")

namespace fc {

namespace {

// Standard Win32 OEM cursor resource IDs for SetSystemCursor (now 11 unified shapes including Wait/AppStarting!)
struct SlotSpec {
    DWORD ocrId;
    LPCWSTR idcId;
    CursorShape shape;
};

static const SlotSpec kSlots[] = {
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
static_assert(std::size(kSlots) == static_cast<size_t>(CursorShape::Grab));

// The render thread normally owns this override. The emergency entry point
// can also run on the UI thread. Never show a cursor we did not suppress.
std::atomic<bool> grabHidden{false};

void RestoreBrowserCursor() {
    if (grabHidden.exchange(false) && !MagShowSystemCursor(TRUE)) {
        grabHidden.store(true); // Retry after a secure desktop switch.
    }
}

bool IsChromiumBrowser(HWND root) {
    wchar_t cls[64]{};
    if (!GetClassNameW(root, cls, 64) || wcsncmp(cls, L"Chrome_WidgetWin_", 17) != 0) return false;
    DWORD pid = 0;
    GetWindowThreadProcessId(root, &pid);
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process) return false;
    wchar_t path[1024]{};
    DWORD size = static_cast<DWORD>(std::size(path));
    const BOOL ok = QueryFullProcessImageNameW(process, 0, path, &size);
    CloseHandle(process);
    if (!ok) return false;
    const wchar_t* slash = wcsrchr(path, L'\\');
    const wchar_t* name = slash ? slash + 1 : path;
    for (auto exe : {L"chrome.exe", L"msedge.exe", L"brave.exe", L"chromium.exe",
                     L"vivaldi.exe", L"opera.exe", L"arc.exe", L"360se.exe", L"360chrome.exe",
                     L"360chromex.exe", L"qqbrowser.exe", L"sogouexplorer.exe", L"maxthon.exe"}) {
        if (_wcsicmp(name, exe) == 0) return true;
    }
    return false;
}

// Resource IDs differ across browsers and copies need not have an ID at all.
// Match both hotspot and normalized black/white/transparent pixels instead.
CursorShape MatchGrabCursor(HCURSOR cursor) {
    ICONINFO info{};
    if (!GetIconInfo(cursor, &info)) return CursorShape::Count;
    BITMAP mask{};
    const bool valid = info.hbmMask && GetObjectW(info.hbmMask, sizeof(mask), &mask);
    if (info.hbmMask) DeleteObject(info.hbmMask);
    if (info.hbmColor) DeleteObject(info.hbmColor);
    const int width = mask.bmWidth;
    if (!valid || info.fIcon || width < 24 || width > 256 ||
        mask.bmHeight != (info.hbmColor ? width : 2 * width)) return CursorShape::Count;
    const DWORD hotspot = MulDiv(width, 13, 32);
    if (info.xHotspot != hotspot || info.yHotspot != hotspot) return CursorShape::Count;

    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = 32;
    bi.bmiHeader.biHeight = -32;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    HDC dc = CreateCompatibleDC(nullptr);
    if (!dc) return CursorShape::Count;
    void* bits = nullptr;
    HBITMAP bitmap = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    HGDIOBJ old = bitmap ? SelectObject(dc, bitmap) : nullptr;
    unsigned signature = 0;
    if (old && bits) {
        auto pixels = static_cast<DWORD*>(bits);
        std::fill_n(pixels, 32 * 32, 0x808080u);
        if (DrawIconEx(dc, 0, 0, cursor, 32, 32, 0, nullptr, DI_NORMAL) && GdiFlush()) {
            signature = 2166136261u; // FNV-1a of the pixel classes
            for (int i = 0; i < 32 * 32; ++i) {
                const DWORD rgb = pixels[i] & 0xffffff;
                const unsigned value = rgb == 0x808080 ? 0 : rgb == 0 ? 1 : rgb == 0xffffff ? 2 : 3;
                signature = (signature ^ value) * 16777619u;
            }
        }
    }
    if (old) SelectObject(dc, old);
    if (bitmap) DeleteObject(bitmap);
    DeleteDC(dc);

    // Chromium's full-size glyphs and the two downsampled 24/28 px variants.
    switch (signature) {
    case 0x8286e054: case 0xacf8e531: case 0xce24d823: return CursorShape::Grab;
    case 0x09343a9b: case 0xa9689291: case 0xdf768a03: return CursorShape::Grabbing;
    default: return CursorShape::Count;
    }
}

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
    if (magInitialized_) {
        MagUninitialize();
        magInitialized_ = false;
        grabHidden.store(false);
    }
    grabCacheUntil_ = retryMagAfter_ = 0;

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
    RestoreBrowserCursor();
    SystemParametersInfoW(SPI_SETCURSORS, 0, nullptr, 0);
}

void CursorGuard::SetCursorsHidden(bool hide) {
    if (!hide) RestoreBrowserCursor();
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

bool CursorGuard::TryBrowserGrab(HCURSOR cursor, POINT point, ULONGLONG now, CursorShape& shape) {
    if (!cursor || !initialized_ || now < retryMagAfter_) return false;
    HWND root = GetAncestor(WindowFromPoint(point), GA_ROOT);
    if (!root) return false;
    // Cache misses as well as hits, but expire them in case Windows reuses handles.
    if (root != grabWindow_ || cursor != grabCursor_ || now >= grabCacheUntil_) {
        grabWindow_ = root;
        grabCursor_ = cursor;
        grabCacheUntil_ = now + 1000;
        cachedGrab_ = IsChromiumBrowser(root) ? MatchGrabCursor(cursor) : CursorShape::Count;
    }
    if (cachedGrab_ == CursorShape::Count) return false;

    // A browser-owned HCURSOR cannot be hidden via SetSystemCursor. This
    // temporary override leaves GetCursorInfo intact for the next frame.
    if (!grabHidden.load()) {
        if (!magInitialized_) magInitialized_ = MagInitialize() != FALSE;
        if (!magInitialized_ || !MagShowSystemCursor(FALSE)) {
            retryMagAfter_ = now + 2000;
            return false;
        }
        grabHidden.store(true);
    }
    shape = cachedGrab_;
    // Some pages keep CSS grab set for the entire drag.
    const int primary = GetSystemMetrics(SM_SWAPBUTTON) ? VK_RBUTTON : VK_LBUTTON;
    if (shape == CursorShape::Grab && (GetAsyncKeyState(primary) & 0x8000)) {
        shape = CursorShape::Grabbing;
    }
    return true;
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

bool CursorGuard::IsFullscreenAppActive() const {
    // Pure local Win32 check (zero Explorer/Shell RPC like SHQueryUserNotificationState,
    // which can block when installers refresh Shell icons or Explorer is busy).
    HWND fg = GetForegroundWindow();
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
        return !IsWindowCloaked(fg);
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
    if (!targetOverlay) return false;

    // Ground-truth DWM compositor Z-order walk: ONLY yield if a visible, non-cloaked window
    // covering `pt` is ACTUALLY sitting above `targetOverlay` AND cannot be lifted over!
    int inspected = 0;
    for (HWND w = GetWindow(targetOverlay, GW_HWNDPREV);
         w != nullptr && inspected < 256;
         w = GetWindow(w, GW_HWNDPREV), ++inspected) {

        if (IsOwnOverlay(w, overlayWindows)) continue;
        if (!IsWindowVisible(w) || IsIconic(w)) continue;

        LONG_PTR exStyle = GetWindowLongPtrW(w, GWL_EXSTYLE);
        if ((exStyle & WS_EX_TRANSPARENT) && (exStyle & WS_EX_LAYERED)) continue;

        RECT wr{};
        if (!GetWindowRect(w, &wr)) continue;
        if (wr.right - wr.left <= 2 || wr.bottom - wr.top <= 2) continue;
        if (!PtInRect(&wr, pt)) continue;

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
                if (liftAttemptsForHwnd_ == 1) {
                    return false;
                }
            }
            if (liftAttemptsForHwnd_ == 1 && (nowMs - lastLiftAttemptMs_ < 45)) {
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
        if (nowMs - lastFullscreenCheckMs_ >= 250) {
            lastFullscreenCheckMs_ = nowMs;
            cachedFullscreen_ = IsFullscreenAppActive();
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
    const bool standard = DetectShapeFromHandle(ci.hCursor, detected);
    const bool grab = !standard && TryBrowserGrab(ci.hCursor, cursorPt, nowMs, detected);
    if (!grab) RestoreBrowserCursor();
    if (standard || grab) {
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
