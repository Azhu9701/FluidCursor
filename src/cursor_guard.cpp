#include "cursor_guard.h"

#include <dwmapi.h>
#include <magnification.h>
#include <shellapi.h>
#include <algorithm>
#include <atomic>
#include <bit>
#include <cstdint>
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

void RestoreGrabCursor() {
    if (grabHidden.exchange(false) && !MagShowSystemCursor(TRUE)) {
        grabHidden.store(true); // Retry after a secure desktop switch.
    }
}

// Inspect the visible glyph, not its owning window or resource ID. The same
// hand may arrive in a larger transparent bitmap or with inverted colors.
struct GrabFeatures {
    uint64_t silhouette = 0;
    uint64_t interior = 0;
    int aspect = 0;
    uint32_t smallKey = 0;
};

GrabFeatures MeasureGrab(DWORD* pixels, int w, int h, int hotX, int hotY) {
    // Drawing on both black and white lets us distinguish transparent pixels
    // from actual black ink for monochrome, masked and alpha cursors alike.
    auto luminance = [](DWORD p) {
        return (int(p & 255) + 2 * int((p >> 8) & 255) + int((p >> 16) & 255)) / 4;
    };
    int left = w, top = h, right = 0, bottom = 0;
    for (int i = 0; i < w * h; ++i) {
        const int black = luminance(pixels[i]);
        const int white = luminance(pixels[i + w * h]);
        const int transmission = white - black;
        pixels[i] = 0;
        if (transmission > 127 || transmission < 0) continue;
        pixels[i] = (black + white >= 255) ? 2 : 1;
        left = std::min(left, i % w);
        right = std::max(right, i % w);
        top = std::min(top, i / w);
        bottom = std::max(bottom, i / w);
    }
    const int width = right - left + 1, height = bottom - top + 1;
    if (width < 6 || height < 6 || hotX < left || hotX > right ||
        hotY < top || hotY > bottom) return {};

    GrabFeatures result{};
    // At small sizes a one-pixel finger gap may disappear entirely. Keep
    // an exact FNV-1a key of the cropped, palette-independent pixel classes.
    if (width <= 16 && height <= 16) {
        uint32_t key = (2166136261u ^ (width * 256 + height)) * 16777619u;
        DWORD outline = 0;
        for (int y = top; y <= bottom; ++y) {
            for (int x = left; x <= right; ++x) {
                const DWORD p = pixels[y * w + x];
                if (p && !outline) outline = p;
                key = (key ^ (!p ? 0u : p == outline ? 1u : 2u)) * 16777619u;
            }
        }
        result.smallKey = key;
    }
    if (width < 9 || height < 9) return result;

    // Pool a 32x32 normalized sampling grid into 8x8 cells. The outer mask
    // locates the thumb and knuckles. Interior contrast captures finger gaps.
    int light[64]{}, dark[64]{};
    int palmBalance = 0;
    for (int y = 0; y < 32; ++y) {
        const int row = (top + (2 * y + 1) * height / 64) * w + left;
        for (int x = 0; x < 32; ++x) {
            const DWORD p = pixels[row + (2 * x + 1) * width / 64];
            if (!p) continue;
            const int cell = (y / 4) * 8 + x / 4;
            if (p == 2) ++light[cell];
            else ++dark[cell];
            if (x >= 10 && x < 22 && y >= 16 && y < 24)
                palmBalance += p == 2 ? 1 : -1;
        }
    }
    // A circular brush and a closed hand can have nearly identical outlines.
    // Require a solid palm and separated fingers above it before matching.
    if (std::abs(palmBalance) < 54) return result;
    const DWORD fill = palmBalance > 0 ? 2 : 1;
    if (pixels[(top + height / 2) * w + left + width / 2] != fill) return result;
    int fingers = 0;
    for (int y = top; y < top + height * 2 / 5 && fingers < 3; ++y) {
        int runs = 0;
        bool inside = false;
        for (int x = left; x <= right; ++x) {
            const bool next = pixels[y * w + x] == fill;
            if (next && !inside) ++runs;
            inside = next;
        }
        fingers = std::max(fingers, runs);
    }
    if (fingers < (height < 15 ? 2 : 3)) return result;
    result.aspect = 100 * width / height;
    for (int i = 0; i < 64; ++i) {
        if (light[i] + dark[i] >= 8) result.silhouette |= 1ULL << i;
        if ((palmBalance >= 0 ? light[i] : dark[i]) >= 8) result.interior |= 1ULL << i;
    }
    return result;
}

GrabFeatures ReadGrabFeatures(HCURSOR cursor) {
    ICONINFO info{};
    if (!GetIconInfo(cursor, &info)) return {};
    BITMAP mask{};
    if (info.hbmMask) {
        GetObjectW(info.hbmMask, sizeof(mask), &mask);
        DeleteObject(info.hbmMask);
    }
    const bool monochrome = !info.hbmColor;
    const int width = mask.bmWidth, height = monochrome ? mask.bmHeight / 2 : mask.bmHeight;
    if (info.hbmColor) DeleteObject(info.hbmColor);
    if (info.fIcon || width < 9 || height < 9 || width > 256 || height > 256) return {};
    // Undo Windows' enlargement of square color resources. Monochrome
    // cursors can lose their single-pixel finger gaps if rescaled again.
    const bool scaled = !monochrome && width == height && width > 32;
    const int w = scaled ? 32 : width;
    const int h = scaled ? 32 : height;

    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -2 * h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    HDC dc = CreateCompatibleDC(nullptr);
    if (!dc) return {};
    void* bits = nullptr;
    HBITMAP bitmap = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    HGDIOBJ old = bitmap ? SelectObject(dc, bitmap) : nullptr;
    GrabFeatures features{};
    if (old && bits) {
        auto pixels = static_cast<DWORD*>(bits);
        std::fill_n(pixels, w * h, 0u);
        std::fill_n(pixels + w * h, w * h, 0xffffffu);
        if (DrawIconEx(dc, 0, 0, cursor, w, h, 0, nullptr, DI_NORMAL) &&
            DrawIconEx(dc, 0, h, cursor, w, h, 0, nullptr, DI_NORMAL) && GdiFlush()) {
            features = MeasureGrab(pixels, w, h, MulDiv(info.xHotspot, w, width), MulDiv(info.yHotspot, h, height));
        }
    }
    if (old) SelectObject(dc, old);
    if (bitmap) DeleteObject(bitmap);
    DeleteDC(dc);
    return features;
}

uint64_t MirrorCells(uint64_t cells) {
    // Reverse bits within each of the eight rows for left-handed variants.
    constexpr uint64_t a = 0x5555555555555555ULL, b = 0x3333333333333333ULL, c = 0x0f0f0f0f0f0f0f0fULL;
    cells = ((cells >> 1) & a) | ((cells & a) << 1);
    cells = ((cells >> 2) & b) | ((cells & b) << 2);
    return ((cells >> 4) & c) | ((cells & c) << 4);
}

CursorShape MatchGrabCursor(HCURSOR cursor) {
    const GrabFeatures glyph = ReadGrabFeatures(cursor);
    if (glyph.smallKey) {
        // Downsampled 16..27 px resources that lose distinguishing detail.
        // Only exact pixel-class matches bypass the normal geometry checks.
        static constexpr uint32_t smallOpen[] = {
            0xebac08ae, 0x08246a93, 0x4c6da6a2, 0x35a3b480, 0x12c590e4, // Chromium
            0x703fd1fa, 0x857691cf, 0xaa905687, 0xe13fa840, 0x54586182, 0x2276e3f6, 0x0f3422be, // Windows
            0x3938f6ab, 0xe9902f22, 0xc78566e2, 0x4f0e852f, 0x6cc5f305, // Monochrome
            0x386a8b1f, 0x091b6322, 0x8d77159d, 0x9078cfe5,
        };
        static constexpr uint32_t smallClosed[] = {
            0x16e15e5e, 0x9eb4e68e, 0x3e121ab5, 0x94aa215d, // Chromium
            0x0e8bba89, 0xd8ff074f, 0x8b112a57, 0xd2ed5d55,
            0x0c8fffa4, 0x4302f12c, 0xc9e43fbe, 0xca62be22, 0x981f3dac, // Windows
            0x3a49cbe2, 0xda61d39a, 0x4e99e0c7, 0xbd6e4f86, 0x2e8fec8d,
        };
        for (auto key : smallOpen) if (glyph.smallKey == key) return CursorShape::Grab;
        for (auto key : smallClosed) if (glyph.smallKey == key) return CursorShape::Grabbing;
    }
    if (!glyph.aspect) return CursorShape::Count;
    // Coarse silhouette, fill and width/height (%) from the cursor families.
    // Include low-DPI variants where downsampling removes a finger gap.
    static constexpr GrabFeatures open[] = {
        {0x3c7c7efffcfc7c30ULL, 0x183c7e7ff8383410ULL, 100}, // Chromium
        {0x7c7efffffcfcfe7cULL, 0x387c7efff8787c10ULL, 100},
        {0x3c7c7efffffc7c38ULL, 0x183c7e7e7cfc3400ULL, 100},
        {0x78fcfefffcfcfc38ULL, 0x307cfefaf8f83810ULL, 75},  // Qt
        {0x7c7efefffcfc7e18ULL, 0x387c7efcfcfc3400ULL, 85},  // Windows pan
        {0x7c7c7efffffe7e38ULL, 0x383c7e7efcbc3e00ULL, 100}, // Monochrome open hand
        {0x7c7e7e7ffffe7e3eULL, 0x00383e7a782c2a00ULL, 100},
        {0x787cfefffefc7e10ULL, 0x387c7c7ab8b43400ULL, 100},
        {0x3c3c7e7ffffe7e18ULL, 0x003c3e7e7d7c3a08ULL, 100},
        {0x7c7cfefffffc7e38ULL, 0x387c7cfefc343400ULL, 100},
        {0x3c3c7ffffffefe3eULL, 0x183c3e7ffcfc3a00ULL, 100},
        {0x383c7e7ffefc3e10ULL, 0x00383c7a78343400ULL, 100},
    };
    static constexpr GrabFeatures closed[] = {
        {0x3e7e7ffffffe7e3cULL, 0x1c3c7e7ffe7c3c00ULL, 100}, // Chromium
        {0x3c7e7efffffe7e3cULL, 0x001c3e7e7e3c3c18ULL, 100},
        {0x3c7e7f7ffefe7c10ULL, 0x003c7e7e7c7c2000ULL, 100},
        {0x3e7efffffffe7e08ULL, 0x003e7f7ffe2c2c00ULL, 108},
        {0x3e7f7fffffffff7eULL, 0x1c3e7f7ffffe2e28ULL, 100},
        {0x3c7effffffff7e3cULL, 0x187c7efffffc3c04ULL, 100}, // Qt
        {0x7c7cfefffffc7c38ULL, 0x387c7e7efcfc3c00ULL, 106}, // Windows pan
        {0x7cfefefffffefe38ULL, 0x787c7efefcfc7c00ULL, 100},
    };
    const uint64_t mirrorOuter = MirrorCells(glyph.silhouette), mirrorInner = MirrorCells(glyph.interior);
    auto distance = [&](const auto& family) {
        int best = 128;
        for (const auto& ref : family) {
            int normal = std::popcount(glyph.silhouette ^ ref.silhouette) + std::popcount(glyph.interior ^ ref.interior);
            int mirrored = std::popcount(mirrorOuter ^ ref.silhouette) + std::popcount(mirrorInner ^ ref.interior);
            best = std::min(best, std::min(normal, mirrored) + std::abs(glyph.aspect - ref.aspect) / 3);
        }
        return best;
    };
    // Mirror-symmetric pan/scroll indicators can look like Qt's fist.
    if (glyph.silhouette == mirrorOuter && glyph.interior == mirrorInner) return CursorShape::Count;
    const int opened = distance(open), folded = distance(closed);
    // Prefer the original pointer over a weak or ambiguous match. Allow
    // at most ten differing cells across the two masks including aspect cost.
    if (std::min(opened, folded) > 10 || opened == folded) return CursorShape::Count;
    return opened < folded ? CursorShape::Grab : CursorShape::Grabbing;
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

bool IsNonOccludingTooltip(HWND hwnd) {
    wchar_t cls[64]{};
    if (GetClassNameW(hwnd, cls, 64) <= 0) return false;
    return EqualsIgnoreCase(cls, L"tooltips_class32") ||
           EqualsIgnoreCase(cls, L"SysShadow");
}

bool QueryProcessBaseName(HWND hwnd, std::wstring& outName) {
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid == 0) return false;
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process) return false;
    wchar_t path[1024]{};
    DWORD length = static_cast<DWORD>(std::size(path));
    const BOOL found = QueryFullProcessImageNameW(process, 0, path, &length);
    CloseHandle(process);
    if (!found || length == 0) return false;
    const wchar_t* slash = wcsrchr(path, L'\\');
    outName = slash ? (slash + 1) : path;
    return !outName.empty();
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
    RestoreGrabCursor();
    SystemParametersInfoW(SPI_SETCURSORS, 0, nullptr, 0);
}

void CursorGuard::SetCursorsHidden(bool hide) {
    if (!hide) RestoreGrabCursor();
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

bool CursorGuard::TryGrab(HCURSOR cursor, ULONGLONG now, CursorShape& shape) {
    if (!cursor || !initialized_ || now < retryMagAfter_) return false;
    // Cache misses as well as hits, but expire them in case Windows reuses handles.
    if (cursor != grabCursor_ || now >= grabCacheUntil_) {
        grabCursor_ = cursor;
        grabCacheUntil_ = now + 1000;
        cachedGrab_ = MatchGrabCursor(cursor);
    }
    if (cachedGrab_ == CursorShape::Count) return false;

    // An application-owned HCURSOR cannot be hidden via SetSystemCursor. This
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
    // Some applications keep the open hand set for the entire drag.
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

    if (wr.left <= mi.rcMonitor.left + 1 &&
        wr.top <= mi.rcMonitor.top + 1 &&
        wr.right >= mi.rcMonitor.right - 1 &&
        wr.bottom >= mi.rcMonitor.bottom - 1) {
        if (IsWindowCloaked(fg)) return false;
        std::wstring baseName;
        if (!QueryProcessBaseName(fg, baseName)) return true;
        return !IsBrowserProcessName(baseName.c_str());
    }
    return false;
}

bool CursorGuard::IsDisabledProcessForeground(
    HWND fg,
    const std::vector<std::string>& disabledProcesses) const {
    if (disabledProcesses.empty() || !fg || !IsWindowVisible(fg) || IsIconic(fg)) {
        return false;
    }
    std::wstring baseName;
    if (!QueryProcessBaseName(fg, baseName)) return false;

    std::wstring baseNoExt = baseName;
    if (baseNoExt.size() > 4 && _wcsicmp(baseNoExt.c_str() + baseNoExt.size() - 4, L".exe") == 0) {
        baseNoExt.resize(baseNoExt.size() - 4);
    }
    for (const auto& entry : disabledProcesses) {
        if (entry.empty()) continue;
        int wlen = MultiByteToWideChar(CP_UTF8, 0, entry.c_str(), -1, nullptr, 0);
        if (wlen <= 1) continue;
        std::wstring target(static_cast<size_t>(wlen - 1), L'\0');
        MultiByteToWideChar(CP_UTF8, 0, entry.c_str(), -1, target.data(), wlen);
        if (_wcsicmp(baseName.c_str(), target.c_str()) == 0 ||
            _wcsicmp(baseNoExt.c_str(), target.c_str()) == 0) {
            return true;
        }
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

        // Never fight the 2px collapsed auto-hide taskbar trigger strip or transient hover tooltips
        if (IsCollapsedAutoHideTaskbarStrip(w) || IsNonOccludingTooltip(w)) {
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
    const std::vector<HWND>& overlayWindows,
    const std::vector<std::string>& disabledProcesses) {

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
    if (pauseInFullscreen || !disabledProcesses.empty()) {
        HWND foreground = GetForegroundWindow();
        if (foreground != lastForeground_ || nowMs - lastFullscreenCheckMs_ >= 250) {
            lastForeground_ = foreground;
            lastFullscreenCheckMs_ = nowMs;
            cachedFullscreen_ =
                (pauseInFullscreen && IsFullscreenAppActive(foreground)) ||
                IsDisabledProcessForeground(foreground, disabledProcesses);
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
    const bool grab = !standard && TryGrab(ci.hCursor, nowMs, detected);
    if (!grab) RestoreGrabCursor();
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
