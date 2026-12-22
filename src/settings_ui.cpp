#include "settings_ui.h"

#include <commctrl.h>
#include <commdlg.h>
#include <dwmapi.h>
#include <objidl.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>

namespace Gdiplus {
using std::min;
using std::max;
}
#include <gdiplus.h>

namespace fc {

namespace {

constexpr wchar_t kSettingsClassName[] = L"FluidCursorSettingsWindowClass";

enum CtrlId : int {
    IDC_CHK_ENABLED       = 2001,

    IDC_BTN_THEME_FIRST   = 2010, // 2010..2015 (6 theme preview tiles)
    IDC_BTN_CURSOR_FIRST  = 2020, // 2020..2023 (4 cursor preview tiles)
    IDC_BTN_TRAIL_FIRST   = 2030, // 2030..2034 (5 trail preview tiles)

    IDC_BTN_COLOR_MAIN    = 2040,
    IDC_BTN_COLOR_ACCENT  = 2041,
    IDC_BTN_COLOR_TRAIL   = 2042,

    IDC_SLD_ARROW_SIZE    = 2100,
    IDC_SLD_TRAIL_WIDTH   = 2101,
    IDC_SLD_TRAIL_DUR     = 2102,
    IDC_SLD_TRAIL_OPAC    = 2103,
    IDC_SLD_MORPH_SPEED   = 2104,
    IDC_SLD_MORPH_IN      = 2105,
    IDC_SLD_MORPH_OUT     = 2106,
    IDC_SLD_AUTO_HIDE     = 2107,
    IDC_SLD_TRAIL_NODES   = 2108,

    IDC_CHK_PHYSICS_BLUR    = 2200,
    IDC_CHK_SHAKE_LOCATE    = 2201,
    IDC_CHK_EXCLUDE_CAPTURE = 2202,
    IDC_CHK_CLICK_PULSE     = 2203,
    IDC_CHK_FULLSCREEN      = 2204,
    IDC_CHK_ENABLE_HOTKEYS  = 2205,
    IDC_CHK_AUTOSTART       = 2206,
    IDC_CHK_HIDE_TRAY       = 2207,
    IDC_CHK_EFFECT_FIRST    = 2220,
    IDC_BTN_UIACCESS        = 2210,

    IDC_BTN_RESET         = 2300,
    IDC_BTN_OPEN_JSON     = 2301,
    IDC_BTN_RESTORE_CUR   = 2302,
    IDC_BTN_CHECK_UPDATES = 2303,
    IDC_BTN_CLOSE         = 2304
};

// Display order of the 6 visual theme tiles (Invert placed right before Custom)
constexpr ThemePreset kThemeOrder[6] = {
    ThemePreset::Mist,
    ThemePreset::Skydive,
    ThemePreset::Obsidian,
    ThemePreset::Pure,
    ThemePreset::Invert,
    ThemePreset::Custom
};

std::wstring Utf8ToWide(const std::string& s) {
    if (s.empty()) return L"";
    int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0);
    if (n <= 1) return L"";
    std::wstring out(static_cast<size_t>(n - 1), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, out.data(), n);
    return out;
}

void InitTrackBar(HWND sld, int minV, int maxV, int page) {
    SendMessageW(sld, TBM_SETRANGE, TRUE, MAKELPARAM(minV, maxV));
    SendMessageW(sld, TBM_SETPAGESIZE, 0, page);
}

int GetTrackPos(HWND sld) {
    return static_cast<int>(SendMessageW(sld, TBM_GETPOS, 0, 0));
}

void SetTrackPos(HWND sld, int v) {
    SendMessageW(sld, TBM_SETPOS, TRUE, v);
}

void SetCheck(HWND chk, bool checked) {
    SendMessageW(chk, BM_SETCHECK, checked ? BST_CHECKED : BST_UNCHECKED, 0);
}

bool GetCheck(HWND chk) {
    return SendMessageW(chk, BM_GETCHECK, 0, 0) == BST_CHECKED;
}

BYTE FloatToByte(float v) {
    return static_cast<BYTE>(std::clamp(std::lround(v * 255.0f), 0L, 255L));
}

Gdiplus::Color ToGpColor(const ColorRGBA& c, float alphaScale = 1.0f) {
    return Gdiplus::Color(
        FloatToByte(std::clamp(c.a * alphaScale, 0.0f, 1.0f)),
        FloatToByte(c.r),
        FloatToByte(c.g),
        FloatToByte(c.b));
}

void AddRoundedRectPath(Gdiplus::GraphicsPath& path, float x, float y, float w, float h, float r) {
    float d = r * 2.0f;
    if (d > w) d = w;
    if (d > h) d = h;
    path.AddArc(x, y, d, d, 180.0f, 90.0f);
    path.AddArc(x + w - d, y, d, d, 270.0f, 90.0f);
    path.AddArc(x + w - d, y + h - d, d, d, 0.0f, 90.0f);
    path.AddArc(x, y + h - d, d, d, 90.0f, 90.0f);
    path.CloseFigure();
}

void DrawMiniCursorShape(
    Gdiplus::Graphics& g,
    CursorStyle style,
    const ThemeColors& theme,
    float cx,
    float cy,
    float sz) {

    const Gdiplus::Color fillC = ToGpColor(theme.arrowFill, 1.0f);
    const Gdiplus::Color rimC  = ToGpColor(theme.arrowRim, 1.0f);
    const Gdiplus::Color shdC  = ToGpColor(theme.arrowShadow, 0.85f);
    const Gdiplus::Color glowC = ToGpColor(theme.trailEdge, 0.45f);

    if (style == CursorStyle::Osu) {
        float ringR = sz * 0.44f;
        Gdiplus::Pen glowPen(glowC, sz * 0.24f);
        g.DrawEllipse(&glowPen, cx - ringR, cy - ringR, ringR * 2.0f, ringR * 2.0f);

        Gdiplus::Pen ringPen(fillC, sz * 0.14f);
        g.DrawEllipse(&ringPen, cx - ringR, cy - ringR, ringR * 2.0f, ringR * 2.0f);

        Gdiplus::Pen rimPen(rimC, std::max(1.0f, sz * 0.055f));
        g.DrawEllipse(&rimPen, cx - ringR - sz * 0.05f, cy - ringR - sz * 0.05f,
                      (ringR + sz * 0.05f) * 2.0f, (ringR + sz * 0.05f) * 2.0f);

        float dotR = sz * 0.14f;
        Gdiplus::SolidBrush dotBr(fillC);
        g.FillEllipse(&dotBr, cx - dotR, cy - dotR, dotR * 2.0f, dotR * 2.0f);
        return;
    }

    if (style == CursorStyle::Dot) {
        float haloR = sz * 0.48f;
        Gdiplus::SolidBrush haloBr(glowC);
        g.FillEllipse(&haloBr, cx - haloR, cy - haloR, haloR * 2.0f, haloR * 2.0f);

        float orbR = sz * 0.30f;
        Gdiplus::SolidBrush shdBr(shdC);
        g.FillEllipse(&shdBr, cx - orbR, cy - orbR + sz * 0.06f, orbR * 2.0f, orbR * 2.0f);

        Gdiplus::SolidBrush fillBr(fillC);
        g.FillEllipse(&fillBr, cx - orbR, cy - orbR, orbR * 2.0f, orbR * 2.0f);

        Gdiplus::Pen rimPen(rimC, std::max(1.1f, sz * 0.065f));
        g.DrawEllipse(&rimPen, cx - orbR, cy - orbR, orbR * 2.0f, orbR * 2.0f);
        return;
    }

    // Build upper-left oriented Skydive Dart or Classic Stemmed Arrow around center (cx, cy)
    const float angle = -2.02458f; // -116 deg (matches real FluidCursor rest angle)
    const float ca = std::cos(angle);
    const float sa = std::sin(angle);
    auto toPt = [&](float fwd, float side, float dyOff = 0.0f) -> Gdiplus::PointF {
        float lx = fwd * sz;
        float ly = side * sz;
        // Center visually around (cx, cy) by shifting forward by +0.42*sz
        lx += 0.42f * sz;
        float px = cx + lx * ca - ly * sa;
        float py = cy + lx * sa + ly * ca + dyOff;
        return Gdiplus::PointF(px, py);
    };

    auto buildArrowPath = [&](Gdiplus::GraphicsPath& path, float dyOff) {
        if (style == CursorStyle::Classic) {
            Gdiplus::PointF pts[7] = {
                toPt(0.00f,  0.00f, dyOff),
                toPt(-0.78f,  0.37f, dyOff),
                toPt(-0.64f,  0.10f, dyOff),
                toPt(-1.02f,  0.10f, dyOff),
                toPt(-1.02f, -0.10f, dyOff),
                toPt(-0.64f, -0.10f, dyOff),
                toPt(-0.78f, -0.37f, dyOff)
            };
            path.AddPolygon(pts, 7);
        } else {
            // Signature Skydive rounded dart with smooth concave rear arc
            Gdiplus::PointF tip   = toPt(0.00f,  0.00f, dyOff);
            Gdiplus::PointF wingL = toPt(-0.92f,  0.43f, dyOff);
            Gdiplus::PointF ctrlL = toPt(-0.70f,  0.18f, dyOff);
            Gdiplus::PointF ctrlR = toPt(-0.70f, -0.18f, dyOff);
            Gdiplus::PointF wingR = toPt(-0.92f, -0.43f, dyOff);
            path.StartFigure();
            path.AddLine(tip, wingL);
            path.AddBezier(wingL, ctrlL, ctrlR, wingR);
            path.AddLine(wingR, tip);
            path.CloseFigure();
        }
    };

    Gdiplus::GraphicsPath shdPath;
    buildArrowPath(shdPath, sz * 0.08f);
    Gdiplus::SolidBrush shdBr(shdC);
    g.FillPath(&shdBr, &shdPath);

    Gdiplus::GraphicsPath mainPath;
    buildArrowPath(mainPath, 0.0f);
    Gdiplus::SolidBrush fillBr(fillC);
    Gdiplus::Pen rimPen(rimC, std::max(1.25f, sz * 0.07f));
    rimPen.SetLineJoin(Gdiplus::LineJoinRound);
    g.FillPath(&fillBr, &mainPath);
    g.DrawPath(&rimPen, &mainPath);
}

void DrawMiniTrailCurve(
    Gdiplus::Graphics& g,
    TrailStyle style,
    const ThemeColors& theme,
    float x0,
    float y0,
    float x1,
    float y1,
    float headR) {

    auto evalCurve = [&](float u) -> Gdiplus::PointF {
        // Graceful S-wave arc sweeping from tail (u=0) to head (u=1)
        float px = x0 + (x1 - x0) * u;
        float py = y0 + (y1 - y0) * u + std::sin(u * 3.14159265f * 1.25f) * (headR * 1.45f);
        if (style == TrailStyle::Fluid) {
            py += std::sin(u * 13.5f) * (headR * 0.24f);
        }
        return Gdiplus::PointF(px, py);
    };

    if (style == TrailStyle::Beads) {
        const int nBeads = 6;
        for (int i = 0; i < nBeads; ++i) {
            float u = static_cast<float>(i + 1) / static_cast<float>(nBeads);
            Gdiplus::PointF pt = evalCurve(u);
            float r = headR * (0.30f + 0.70f * u);
            float a = 0.22f + 0.74f * u;
            Gdiplus::SolidBrush glowBr(ToGpColor(theme.trailEdge, a * 0.42f));
            g.FillEllipse(&glowBr, pt.X - r * 1.55f, pt.Y - r * 1.55f, r * 3.1f, r * 3.1f);
            Gdiplus::SolidBrush orbBr(ToGpColor(theme.trailCore, a));
            g.FillEllipse(&orbBr, pt.X - r, pt.Y - r, r * 2.0f, r * 2.0f);
        }
        return;
    }

    // Build a continuous tapered ribbon polygon (zero overlapping cap circles / zero banding!)
    auto buildRibbonPath = [&](Gdiplus::GraphicsPath& path, float radiusScale, float minHalfW) {
        constexpr int kN = 28;
        Gdiplus::PointF centers[kN + 1];
        Gdiplus::PointF leftPts[kN + 1];
        Gdiplus::PointF rightPts[kN + 1];
        for (int i = 0; i <= kN; ++i) {
            centers[i] = evalCurve(static_cast<float>(i) / static_cast<float>(kN));
        }
        for (int i = 0; i <= kN; ++i) {
            float u = static_cast<float>(i) / static_cast<float>(kN);
            Gdiplus::PointF prev = centers[std::max(0, i - 1)];
            Gdiplus::PointF next = centers[std::min(kN, i + 1)];
            float tx = next.X - prev.X;
            float ty = next.Y - prev.Y;
            float len = std::hypot(tx, ty);
            if (len < 1e-4f) { tx = 1.0f; ty = 0.0f; }
            else { tx /= len; ty /= len; }
            float nx = -ty;
            float ny = tx;
            float hw = std::max(minHalfW, headR * radiusScale * std::pow(u, 1.05f));
            leftPts[i]  = Gdiplus::PointF(centers[i].X + nx * hw, centers[i].Y + ny * hw);
            rightPts[i] = Gdiplus::PointF(centers[i].X - nx * hw, centers[i].Y - ny * hw);
        }

        // Smooth convex semicircular rounded cap at head end (centers[kN])
        Gdiplus::PointF endPrev = centers[kN - 1];
        Gdiplus::PointF endPt   = centers[kN];
        float endAng = std::atan2(endPt.Y - endPrev.Y, endPt.X - endPrev.X);
        float capR = std::max(minHalfW, headR * radiusScale);
        constexpr int kCap = 10;
        std::vector<Gdiplus::PointF> poly;
        poly.reserve(kN * 2 + kCap + 4);
        for (int i = 0; i <= kN; ++i) poly.push_back(leftPts[i]);
        for (int c = 1; c < kCap; ++c) {
            float a = endAng + 1.5707963f - 3.14159265f * (static_cast<float>(c) / static_cast<float>(kCap));
            // leftPts uses normal (-ty, tx) = endAng + PI/2; sweeping clockwise through endAng to endAng - PI/2 bows outward!
            // Wait: in screen Y-down coords, (-ty, tx) = (cos(endAng + PI/2), sin(endAng + PI/2)),
            // so decreasing angle from (endAng + PI/2) -> endAng -> (endAng - PI/2) goes strictly through +fwd (convex)!
            // Ensure LinearGradientBrush covers past the rounded cap tip (endPt + fwd * capR).
            poly.push_back(Gdiplus::PointF(endPt.X + std::cos(a) * capR, endPt.Y + std::sin(a) * capR));
        }
        for (int i = kN; i >= 0; --i) poly.push_back(rightPts[i]);
        path.AddPolygon(poly.data(), static_cast<INT>(poly.size()));
    };

    const Gdiplus::PointF pStart = evalCurve(0.0f);
    const Gdiplus::PointF pEndRaw = evalCurve(1.0f);
    const Gdiplus::PointF pEndPrev = evalCurve(0.96f);
    float gdx = pEndRaw.X - pEndPrev.X;
    float gdy = pEndRaw.Y - pEndPrev.Y;
    float glen = std::max(std::hypot(gdx, gdy), 1e-4f);
    const Gdiplus::PointF pEnd(
        pEndRaw.X + (gdx / glen) * (headR * 2.3f),
        pEndRaw.Y + (gdy / glen) * (headR * 2.3f));

    if (style == TrailStyle::Minimal) {
        Gdiplus::GraphicsPath slimPath;
        buildRibbonPath(slimPath, 0.28f, 0.35f);
        Gdiplus::LinearGradientBrush br(
            pStart, pEnd,
            ToGpColor(theme.trailCore, 0.04f),
            ToGpColor(theme.trailCore, 0.92f));
        g.FillPath(&br, &slimPath);
        return;
    }

    if (style == TrailStyle::Fluid) {
        // Multi-stop iridescent rainbow ribbon + soft outer shimmer
        Gdiplus::Color stops[5] = {
            Gdiplus::Color(25,  90, 210, 255),
            Gdiplus::Color(150, 156, 110, 255),
            Gdiplus::Color(205, 245, 100, 195),
            Gdiplus::Color(235, 72, 224, 210),
            Gdiplus::Color(250, 140, 245, 130)
        };
        Gdiplus::REAL pos[5] = { 0.0f, 0.28f, 0.54f, 0.78f, 1.0f };

        Gdiplus::GraphicsPath haloPath;
        buildRibbonPath(haloPath, 1.55f, 0.6f);
        Gdiplus::LinearGradientBrush haloBr(pStart, pEnd, stops[0], stops[4]);
        Gdiplus::Color haloStops[5] = {
            Gdiplus::Color(10,  90, 210, 255),
            Gdiplus::Color(55, 156, 110, 255),
            Gdiplus::Color(75, 245, 100, 195),
            Gdiplus::Color(90,  72, 224, 210),
            Gdiplus::Color(100, 140, 245, 130)
        };
        haloBr.SetInterpolationColors(haloStops, pos, 5);
        g.FillPath(&haloBr, &haloPath);

        Gdiplus::GraphicsPath corePath;
        buildRibbonPath(corePath, 1.00f, 0.45f);
        Gdiplus::LinearGradientBrush coreBr(pStart, pEnd, stops[0], stops[4]);
        coreBr.SetInterpolationColors(stops, pos, 5);
        g.FillPath(&coreBr, &corePath);
        return;
    }

    if (style == TrailStyle::Neon) {
        // Multi-layer outer neon bloom + saturated ribbon + bright luminous core
        Gdiplus::GraphicsPath outerHalo;
        buildRibbonPath(outerHalo, 2.05f, 0.9f);
        Gdiplus::LinearGradientBrush outerBr(
            pStart, pEnd,
            ToGpColor(theme.trailEdge, 0.03f),
            ToGpColor(theme.trailEdge, 0.44f));
        g.FillPath(&outerBr, &outerHalo);

        Gdiplus::GraphicsPath midGlow;
        buildRibbonPath(midGlow, 1.38f, 0.6f);
        Gdiplus::LinearGradientBrush midBr(
            pStart, pEnd,
            ToGpColor(theme.trailCore, 0.06f),
            ToGpColor(theme.trailCore, 0.85f));
        g.FillPath(&midBr, &midGlow);

        Gdiplus::GraphicsPath hotCore;
        buildRibbonPath(hotCore, 0.52f, 0.35f);
        Gdiplus::LinearGradientBrush hotBr(
            pStart, pEnd,
            Gdiplus::Color(12, 255, 255, 255),
            Gdiplus::Color(242, 255, 255, 255));
        g.FillPath(&hotBr, &hotCore);
        return;
    }

    // Comet (0): seamless smooth tapered liquid comet
    if (theme.trailEdge.a > 0.30f) {
        Gdiplus::GraphicsPath edgePath;
        buildRibbonPath(edgePath, 1.42f, 0.6f);
        Gdiplus::LinearGradientBrush edgeBr(
            pStart, pEnd,
            ToGpColor(theme.trailEdge, 0.02f),
            ToGpColor(theme.trailEdge, 0.42f));
        g.FillPath(&edgeBr, &edgePath);
    }
    Gdiplus::GraphicsPath cometPath;
    buildRibbonPath(cometPath, 0.96f, 0.45f);
    Gdiplus::LinearGradientBrush cometBr(
        pStart, pEnd,
        ToGpColor(theme.trailCore, 0.05f),
        ToGpColor(theme.trailCore, std::clamp(0.88f * theme.trailAlphaScale, 0.45f, 0.96f)));
    g.FillPath(&cometBr, &cometPath);
}

void DrawColorWheelIcon(Gdiplus::Graphics& g, float cx, float cy, float r) {
    const Gdiplus::Color segs[6] = {
        Gdiplus::Color(245, 255, 92, 128),
        Gdiplus::Color(245, 255, 178, 72),
        Gdiplus::Color(245, 110, 232, 160),
        Gdiplus::Color(245, 84, 198, 255),
        Gdiplus::Color(245, 146, 124, 255),
        Gdiplus::Color(245, 240, 110, 224)
    };
    float thick = std::max(2.2f, r * 0.38f);
    for (int i = 0; i < 6; ++i) {
        Gdiplus::Pen p(segs[i], thick);
        g.DrawArc(&p, cx - r, cy - r, r * 2.0f, r * 2.0f, static_cast<float>(i * 60), 62.0f);
    }
}

} // namespace

SettingsUI::SettingsUI() {
    Gdiplus::GdiplusStartupInput gpIn{};
    Gdiplus::GdiplusStartup(&gdiplusToken_, &gpIn, nullptr);

    const COLORREF defaults[16] = {
        RGB(220, 228, 240), RGB(126, 200, 255), RGB(255, 102, 178), RGB(110, 235, 195),
        RGB(168, 130, 255), RGB(255, 192, 92),  RGB(255, 96, 96),   RGB(34, 38, 48),
        RGB(245, 248, 255), RGB(72, 160, 255),  RGB(255, 166, 210), RGB(80, 215, 165),
        RGB(130, 105, 250), RGB(255, 155, 70),  RGB(220, 75, 120),  RGB(18, 20, 26)
    };
    for (int i = 0; i < 16; ++i) customColorSlots_[i] = defaults[i];
}

SettingsUI::~SettingsUI() {
    Close();
    if (gdiplusToken_ != 0) {
        Gdiplus::GdiplusShutdown(gdiplusToken_);
        gdiplusToken_ = 0;
    }
}

int SettingsUI::S(int dip) const {
    return MulDiv(dip, static_cast<int>(dpi_), 96);
}

void SettingsUI::Close() {
    if (hwnd_ && IsWindow(hwnd_)) {
        DestroyWindow(hwnd_);
    }
    hwnd_ = nullptr;
    tooltipHwnd_ = nullptr;
    if (fontRegular_) { DeleteObject(fontRegular_); fontRegular_ = nullptr; }
    if (fontBold_)    { DeleteObject(fontBold_);    fontBold_ = nullptr; }
    if (fontTitle_)   { DeleteObject(fontTitle_);   fontTitle_ = nullptr; }
    if (bgBrush_)     { DeleteObject(bgBrush_);     bgBrush_ = nullptr; }
}

void SettingsUI::AddTooltip(HWND ctrl, const wchar_t* text) {
    if (!tooltipHwnd_ || !ctrl || !text) return;
    TOOLINFOW ti{};
    ti.cbSize = sizeof(ti);
    ti.uFlags = TTF_IDISHWND | TTF_SUBCLASS;
    ti.hwnd = hwnd_;
    ti.uId = reinterpret_cast<UINT_PTR>(ctrl);
    ti.lpszText = const_cast<LPWSTR>(text);
    SendMessageW(tooltipHwnd_, TTM_ADDTOOLW, 0, reinterpret_cast<LPARAM>(&ti));
}

void SettingsUI::ShowOrFocus(
    HINSTANCE hInstance,
    HICON windowIcon,
    bool enabled,
    const AppConfig& cfg,
    bool autoStart,
    bool uiAccessActive,
    const SettingsCallbacks& callbacks) {

    hInstance_ = hInstance;
    callbacks_ = callbacks;
    currentEnabled_ = enabled;
    currentCfg_ = cfg;
    currentAutoStart_ = autoStart;
    currentUIAccess_ = uiAccessActive;

    if (hwnd_ && IsWindow(hwnd_)) {
        SyncFromState(enabled, cfg, autoStart, uiAccessActive);
        if (IsIconic(hwnd_)) ShowWindow(hwnd_, SW_RESTORE);
        ShowWindow(hwnd_, SW_SHOW);
        SetForegroundWindow(hwnd_);
        return;
    }

    INITCOMMONCONTROLSEX icc{};
    icc.dwSize = sizeof(icc);
    icc.dwICC = ICC_BAR_CLASSES | ICC_STANDARD_CLASSES | ICC_WIN95_CLASSES;
    InitCommonControlsEx(&icc);

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = StaticWndProc;
    wc.hInstance = hInstance_;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = windowIcon;
    wc.hIconSm = windowIcon;
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
    wc.lpszClassName = kSettingsClassName;
    RegisterClassExW(&wc);

    POINT pt{};
    GetCursorPos(&pt);
    HMONITOR hMon = MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    GetMonitorInfoW(hMon, &mi);

    HDC hdc = GetDC(nullptr);
    dpi_ = static_cast<UINT>(GetDeviceCaps(hdc, LOGPIXELSX));
    ReleaseDC(nullptr, hdc);
    if (dpi_ < 96) dpi_ = 96;

    const int clientW_dip = 560;
    const int clientH_dip = 682;
    const DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    const DWORD exStyle = WS_EX_APPWINDOW;

    RECT wr{ 0, 0, S(clientW_dip), S(clientH_dip) };
    AdjustWindowRectEx(&wr, style, FALSE, exStyle);
    int winW = wr.right - wr.left;
    int winH = wr.bottom - wr.top;
    int posX = std::max(mi.rcWork.left + 8, mi.rcWork.left + ((mi.rcWork.right - mi.rcWork.left) - winW) / 2);
    int posY = std::max(mi.rcWork.top + 8,  mi.rcWork.top  + ((mi.rcWork.bottom - mi.rcWork.top) - winH) / 2);

    std::wstring title = std::wstring(L"FluidCursor v") + kAppVersionW + L" 设置  —  实时预览生效";
    hwnd_ = CreateWindowExW(
        exStyle,
        kSettingsClassName,
        title.c_str(),
        style,
        posX, posY, winW, winH,
        nullptr, nullptr, hInstance_, this);
    if (!hwnd_) return;

    UINT actualDpi = GetDpiForWindow(hwnd_);
    if (actualDpi >= 96 && actualDpi != dpi_) {
        dpi_ = actualDpi;
        RECT r2{ 0, 0, S(clientW_dip), S(clientH_dip) };
        AdjustWindowRectExForDpi(&r2, style, FALSE, exStyle, dpi_);
        int w2 = r2.right - r2.left;
        int h2 = r2.bottom - r2.top;
        int x2 = std::max(mi.rcWork.left + 8, mi.rcWork.left + ((mi.rcWork.right - mi.rcWork.left) - w2) / 2);
        int y2 = std::max(mi.rcWork.top + 8,  mi.rcWork.top  + ((mi.rcWork.bottom - mi.rcWork.top) - h2) / 2);
        SetWindowPos(hwnd_, nullptr, x2, y2, w2, h2, SWP_NOZORDER | SWP_NOACTIVATE);
    }

    bgBrush_ = CreateSolidBrush(RGB(247, 249, 252));

    auto makeFont = [&](int pt, int weight) -> HFONT {
        return CreateFontW(
            -MulDiv(pt, static_cast<int>(dpi_), 72),
            0, 0, 0, weight, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
            CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE,
            L"Microsoft YaHei UI");
    };
    fontRegular_ = makeFont(9, FW_NORMAL);
    fontBold_    = makeFont(9, FW_SEMIBOLD);
    fontTitle_   = makeFont(12, FW_BOLD);

    tooltipHwnd_ = CreateWindowExW(
        WS_EX_TOPMOST, TOOLTIPS_CLASSW, nullptr,
        WS_POPUP | TTS_NOPREFIX | TTS_ALWAYSTIP,
        CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT,
        hwnd_, nullptr, hInstance_, nullptr);
    if (tooltipHwnd_) {
        SendMessageW(tooltipHwnd_, TTM_SETMAXTIPWIDTH, 0, S(240));
    }

    CreateControls(hwnd_);
    PopulateFromState();

    DWORD cornerPref = 2; // DWMWCP_ROUND
    DwmSetWindowAttribute(hwnd_, 33, &cornerPref, sizeof(cornerPref));

    ShowWindow(hwnd_, SW_SHOW);
    UpdateWindow(hwnd_);
    SetForegroundWindow(hwnd_);
}

void SettingsUI::CreateControls(HWND hwnd) {
    auto addCtrl = [&](const wchar_t* cls, const wchar_t* text, DWORD style, int x, int y, int w, int h, int id, HFONT font) -> HWND {
        HWND c = CreateWindowExW(
            0, cls, text, WS_CHILD | WS_VISIBLE | style,
            S(x), S(y), S(w), S(h),
            hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), hInstance_, nullptr);
        if (c && font) {
            SendMessageW(c, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
        }
        return c;
    };

    // --- Header Bar ---
    std::wstring hdr = std::wstring(L"FluidCursor v") + kAppVersionW;
    addCtrl(L"STATIC", hdr.c_str(), SS_LEFT, 16, 10, 178, 24, 0, fontTitle_);
    chkEnabled_ = addCtrl(L"BUTTON", L"启用动态变形特效", BS_AUTOCHECKBOX | WS_TABSTOP, 204, 12, 180, 20, IDC_CHK_ENABLED, fontBold_);
    addCtrl(L"STATIC", L"点击图标实时切换", SS_RIGHT, 412, 13, 132, 18, 0, fontRegular_);

    // --- Section 1: Pure Graphical Preview Buttons (Zero dropdowns, zero names on buttons!) ---
    addCtrl(L"BUTTON", L"外观与高速特效", BS_GROUPBOX, 16, 38, 528, 236, 0, fontBold_);

    // Row 1: Color Themes (6 visual preview buttons, symmetrical 12px inner padding)
    addCtrl(L"STATIC", L"颜色主题", SS_LEFT, 28, 54, 120, 15, 0, fontRegular_);
    for (size_t i = 0; i < kThemeCount; ++i) {
        int x = 28 + static_cast<int>(i) * 85;
        btnThemeTiles_[i] = addCtrl(
            L"BUTTON", L"", BS_OWNERDRAW | WS_TABSTOP,
            x, 70, 78, 36, IDC_BTN_THEME_FIRST + static_cast<int>(i), fontRegular_);
        AddTooltip(btnThemeTiles_[i], PresetDisplayName(kThemeOrder[i]));
    }

    // Compact custom HEX color swatch pickers directly below themes
    btnColorMain_   = addCtrl(L"BUTTON", L"", BS_OWNERDRAW | WS_TABSTOP, 28,  110, 162, 22, IDC_BTN_COLOR_MAIN, fontRegular_);
    btnColorAccent_ = addCtrl(L"BUTTON", L"", BS_OWNERDRAW | WS_TABSTOP, 199, 110, 162, 22, IDC_BTN_COLOR_ACCENT, fontRegular_);
    btnColorTrail_  = addCtrl(L"BUTTON", L"", BS_OWNERDRAW | WS_TABSTOP, 370, 110, 162, 22, IDC_BTN_COLOR_TRAIL, fontRegular_);
    AddTooltip(btnColorMain_,   L"点击自定义指针主体颜色（自动切换自定义主题）");
    AddTooltip(btnColorAccent_, L"点击自定义光晕与描边颜色");
    AddTooltip(btnColorTrail_,  L"点击自定义拖尾颜色");

    // Row 2: Cursor Styles (4 visual preview buttons)
    addCtrl(L"STATIC", L"指针样式", SS_LEFT, 28, 138, 120, 15, 0, fontRegular_);
    for (size_t i = 0; i < kCursorStyleCount; ++i) {
        int x = 28 + static_cast<int>(i) * 128;
        btnCursorTiles_[i] = addCtrl(
            L"BUTTON", L"", BS_OWNERDRAW | WS_TABSTOP,
            x, 154, 120, 36, IDC_BTN_CURSOR_FIRST + static_cast<int>(i), fontRegular_);
        AddTooltip(btnCursorTiles_[i], CursorStyleDisplayName(static_cast<CursorStyle>(i)));
    }

    // Row 3: Trail Styles (5 visual preview buttons)
    addCtrl(L"STATIC", L"拖尾样式", SS_LEFT, 28, 195, 120, 15, 0, fontRegular_);
    for (size_t i = 0; i < kTrailStyleCount; ++i) {
        int x = 28 + static_cast<int>(i) * 102;
        btnTrailTiles_[i] = addCtrl(
            L"BUTTON", L"", BS_OWNERDRAW | WS_TABSTOP,
            x, 211, 94, 36, IDC_BTN_TRAIL_FIRST + static_cast<int>(i), fontRegular_);
        AddTooltip(btnTrailTiles_[i], TrailStyleDisplayName(static_cast<TrailStyle>(i)));
    }

    // Row 4: High-speed visual effect checkboxes (PR #17, #18, #19)
    effects_.clear();
    auto addEffect = [&](const wchar_t* label, bool AppConfig::* flag) {
        const int col = static_cast<int>(effects_.size());
        HWND check = addCtrl(
            L"BUTTON", label, BS_AUTOCHECKBOX | WS_TABSTOP,
            28 + col * 170, 251, 156, 19, IDC_CHK_EFFECT_FIRST + col, fontRegular_);
        effects_.push_back({ check, flag });
    };
    addEffect(L"速度分级配色", &AppConfig::speedColors);
    addEffect(L"空间斩击",     &AppConfig::slashEffect);
    addEffect(L"火花粒子",     &AppConfig::sparkParticles);

    // --- Section 2: Feel, Morph & Performance Sliders ---
    addCtrl(L"BUTTON", L"手感、变形与性能调节（拖动滑块实时预览）", BS_GROUPBOX, 16, 280, 528, 218, 0, fontBold_);

    auto addSlider = [&](int rowIdx, const wchar_t* label, int id, int minV, int maxV, int page) -> SliderRow {
        int y = 297 + rowIdx * 22;
        addCtrl(L"STATIC", label, SS_LEFT, 28, y + 2, 120, 17, 0, fontRegular_);
        HWND sld = addCtrl(TRACKBAR_CLASSW, L"", TBS_HORZ | TBS_NOTICKS | WS_TABSTOP, 150, y, 288, 21, id, fontRegular_);
        InitTrackBar(sld, minV, maxV, page);
        HWND val = addCtrl(L"STATIC", L"", SS_RIGHT, 444, y + 2, 82, 17, 0, fontBold_);
        return { sld, val };
    };

    sldArrowSize_    = addSlider(0, L"指针大小",     IDC_SLD_ARROW_SIZE,  12, 56,  4);
    sldTrailWidth_   = addSlider(1, L"拖尾粗细",     IDC_SLD_TRAIL_WIDTH, 3,  32,  2);
    sldTrailDur_     = addSlider(2, L"拖尾时长",     IDC_SLD_TRAIL_DUR,   60, 500, 25);
    sldTrailOpacity_ = addSlider(3, L"拖尾透明度",   IDC_SLD_TRAIL_OPAC,  5,  100, 10);
    sldMorphSpeed_   = addSlider(4, L"变形起步速度", IDC_SLD_MORPH_SPEED, 40, 800, 40);
    sldMorphIn_      = addSlider(5, L"融化过渡时长", IDC_SLD_MORPH_IN,    15, 200, 15);
    sldMorphOut_     = addSlider(6, L"恢复过渡时长", IDC_SLD_MORPH_OUT,   30, 300, 20);
    sldAutoHide_     = addSlider(7, L"静止自动隐藏", IDC_SLD_AUTO_HIDE,   0,  30,  2);
    sldTrailNodes_   = addSlider(8, L"轨迹精度节点", IDC_SLD_TRAIL_NODES, 12, 128, 8);

    // --- Section 3: Interaction, Safety & System Overlay Coverage ---
    // (Directional recovery & native cursor fusion are enabled by default with options removed.)
    addCtrl(L"BUTTON", L"交互、快捷键与系统界面覆盖", BS_GROUPBOX, 16, 504, 528, 132, 0, fontBold_);

    chkPhysicsBlur_    = addCtrl(L"BUTTON", L"物理运动模糊拖尾（按帧位移）",   BS_AUTOCHECKBOX | WS_TABSTOP, 28,  522, 244, 18, IDC_CHK_PHYSICS_BLUR,    fontRegular_);
    chkShakeLocate_    = addCtrl(L"BUTTON", L"晃动鼠标放大定位",               BS_AUTOCHECKBOX | WS_TABSTOP, 28,  542, 244, 18, IDC_CHK_SHAKE_LOCATE,    fontRegular_);
    chkExcludeCapture_ = addCtrl(L"BUTTON", L"截图时自动隐藏指针",             BS_AUTOCHECKBOX | WS_TABSTOP, 28,  562, 244, 18, IDC_CHK_EXCLUDE_CAPTURE, fontRegular_);
    chkClickPulse_     = addCtrl(L"BUTTON", L"点击微光波纹反馈",               BS_AUTOCHECKBOX | WS_TABSTOP, 28,  582, 244, 18, IDC_CHK_CLICK_PULSE,     fontRegular_);

    chkFullscreen_     = addCtrl(L"BUTTON", L"全屏自动暂停（浏览器除外）",      BS_AUTOCHECKBOX | WS_TABSTOP, 284, 522, 244, 18, IDC_CHK_FULLSCREEN,      fontRegular_);
    chkEnableHotkeys_  = addCtrl(L"BUTTON", L"启用全局快捷键",                 BS_AUTOCHECKBOX | WS_TABSTOP, 284, 542, 244, 18, IDC_CHK_ENABLE_HOTKEYS,  fontRegular_);
    chkAutoStart_      = addCtrl(L"BUTTON", L"开机自动启动",                   BS_AUTOCHECKBOX | WS_TABSTOP, 284, 562, 244, 18, IDC_CHK_AUTOSTART,       fontRegular_);
    chkHideTray_       = addCtrl(L"BUTTON", L"隐藏托盘图标（再次运行打开设置）", BS_AUTOCHECKBOX | WS_TABSTOP, 284, 582, 244, 18, IDC_CHK_HIDE_TRAY,       fontRegular_);

    AddTooltip(chkEnableHotkeys_, L"关闭后释放 Ctrl+Alt+M 与 Ctrl+Alt+S，也可在 config.json 自定义按键");
    AddTooltip(chkExcludeCapture_, L"启用后截屏/录屏软件将不捕获自定义指针图层");
    AddTooltip(chkShakeLocate_, L"快速左右晃动鼠标时自动平滑放大指针便于定位");

    btnUIAccess_ = addCtrl(
        L"BUTTON", L"一键启用系统界面覆盖（覆盖开始菜单 / 控制栏 / 系统输入法）",
        BS_PUSHBUTTON | WS_TABSTOP, 28, 604, 498, 25, IDC_BTN_UIACCESS, fontBold_);

    // --- Footer Action Buttons ---
    addCtrl(L"BUTTON", L"恢复默认", BS_PUSHBUTTON | WS_TABSTOP,    16,  644, 78, 28, IDC_BTN_RESET,         fontRegular_);
    addCtrl(L"BUTTON", L"打开 JSON", BS_PUSHBUTTON | WS_TABSTOP,   100, 644, 84, 28, IDC_BTN_OPEN_JSON,     fontRegular_);
    addCtrl(L"BUTTON", L"重置光标", BS_PUSHBUTTON | WS_TABSTOP,    190, 644, 80, 28, IDC_BTN_RESTORE_CUR,   fontRegular_);
    addCtrl(L"BUTTON", L"检查更新", BS_PUSHBUTTON | WS_TABSTOP,    276, 644, 80, 28, IDC_BTN_CHECK_UPDATES, fontRegular_);
    addCtrl(L"BUTTON", L"关闭",     BS_DEFPUSHBUTTON | WS_TABSTOP, 462, 644, 82, 28, IDC_BTN_CLOSE,         fontBold_);
}

void SettingsUI::InvalidatePreviewButtons() {
    for (HWND h : btnThemeTiles_)  if (h) InvalidateRect(h, nullptr, FALSE);
    for (HWND h : btnCursorTiles_) if (h) InvalidateRect(h, nullptr, FALSE);
    for (HWND h : btnTrailTiles_)  if (h) InvalidateRect(h, nullptr, FALSE);
    if (btnColorMain_)   InvalidateRect(btnColorMain_, nullptr, FALSE);
    if (btnColorAccent_) InvalidateRect(btnColorAccent_, nullptr, FALSE);
    if (btnColorTrail_)  InvalidateRect(btnColorTrail_, nullptr, FALSE);
}

void SettingsUI::PopulateFromState() {
    if (!hwnd_ || !IsWindow(hwnd_)) return;
    suppressEvents_ = true;

    SetCheck(chkEnabled_, currentEnabled_);
    for (const auto& effect : effects_) {
        SetCheck(effect.check, currentCfg_.*effect.flag);
    }

    SetTrackPos(sldArrowSize_.slider, static_cast<int>(std::lround(currentCfg_.arrowSize)));
    SetTrackPos(sldTrailWidth_.slider, static_cast<int>(std::lround(currentCfg_.trailWidth)));
    SetTrackPos(sldTrailDur_.slider, static_cast<int>(std::lround(currentCfg_.trailDurationMs)));
    SetTrackPos(sldTrailOpacity_.slider, static_cast<int>(std::lround(currentCfg_.trailOpacity * 100.0f)));
    SetTrackPos(sldMorphSpeed_.slider, static_cast<int>(std::lround(currentCfg_.morphStartSpeed)));
    SetTrackPos(sldMorphIn_.slider, static_cast<int>(std::lround(currentCfg_.morphInMs)));
    SetTrackPos(sldMorphOut_.slider, static_cast<int>(std::lround(currentCfg_.morphOutMs)));
    SetTrackPos(sldAutoHide_.slider, static_cast<int>(std::lround(std::min(currentCfg_.autoHideDelaySec, 30.0f))));
    SetTrackPos(sldTrailNodes_.slider, std::clamp(currentCfg_.maxTrailNodes, 12, 128));

    SetCheck(chkPhysicsBlur_, currentCfg_.physicsMotionBlur);
    SetCheck(chkShakeLocate_, currentCfg_.shakeToLocate);
    SetCheck(chkExcludeCapture_, currentCfg_.excludeFromCapture);
    SetCheck(chkClickPulse_, currentCfg_.clickPulse);
    SetCheck(chkFullscreen_, currentCfg_.pauseInFullscreen);
    SetCheck(chkEnableHotkeys_, currentCfg_.enableHotkeys);
    SetCheck(chkAutoStart_, currentAutoStart_);
    SetCheck(chkHideTray_, currentCfg_.hideTrayIcon);

    if (chkEnableHotkeys_) {
        std::wstring hkLabel = L"启用全局快捷键";
        if (!currentCfg_.toggleHotkey.empty()) {
            hkLabel += L" (" + Utf8ToWide(currentCfg_.toggleHotkey) + L")";
        }
        SetWindowTextW(chkEnableHotkeys_, hkLabel.c_str());
    }

    if (btnUIAccess_) {
        SetWindowTextW(
            btnUIAccess_,
            currentUIAccess_
                ? L"已启用系统界面覆盖 (UIAccess 生效中 · 点击一键卸载)"
                : L"一键启用系统界面覆盖（覆盖开始菜单 / 控制栏 / 系统输入法）");
    }

    UpdateSliderValueLabels();
    InvalidatePreviewButtons();

    suppressEvents_ = false;
}

void SettingsUI::SyncFromState(bool enabled, const AppConfig& cfg, bool autoStart, bool uiAccessActive) {
    currentEnabled_ = enabled;
    currentCfg_ = cfg;
    currentAutoStart_ = autoStart;
    currentUIAccess_ = uiAccessActive;
    if (hwnd_ && IsWindow(hwnd_)) {
        PopulateFromState();
    }
}

void SettingsUI::UpdateSliderValueLabels() {
    wchar_t buf[64]{};

    std::swprintf(buf, 64, L"%.0f px", currentCfg_.arrowSize);
    SetWindowTextW(sldArrowSize_.valLabel, buf);

    std::swprintf(buf, 64, L"%.0f px", currentCfg_.trailWidth);
    SetWindowTextW(sldTrailWidth_.valLabel, buf);

    std::swprintf(buf, 64, L"%.0f ms", currentCfg_.trailDurationMs);
    SetWindowTextW(sldTrailDur_.valLabel, buf);

    std::swprintf(buf, 64, L"%.0f%%", currentCfg_.trailOpacity * 100.0f);
    SetWindowTextW(sldTrailOpacity_.valLabel, buf);

    std::swprintf(buf, 64, L"%.0f px/s", currentCfg_.morphStartSpeed);
    SetWindowTextW(sldMorphSpeed_.valLabel, buf);

    std::swprintf(buf, 64, L"%.0f ms", currentCfg_.morphInMs);
    SetWindowTextW(sldMorphIn_.valLabel, buf);

    std::swprintf(buf, 64, L"%.0f ms", currentCfg_.morphOutMs);
    SetWindowTextW(sldMorphOut_.valLabel, buf);

    if (currentCfg_.autoHideDelaySec < 0.5f) {
        SetWindowTextW(sldAutoHide_.valLabel, L"关闭");
    } else {
        std::swprintf(buf, 64, L"%.0f 秒", currentCfg_.autoHideDelaySec);
        SetWindowTextW(sldAutoHide_.valLabel, buf);
    }

    std::swprintf(buf, 64, L"%d 节点", currentCfg_.maxTrailNodes);
    SetWindowTextW(sldTrailNodes_.valLabel, buf);
}

void SettingsUI::ReadControlsAndNotify(bool saveToDisk) {
    if (suppressEvents_) return;

    currentCfg_.arrowSize        = static_cast<float>(GetTrackPos(sldArrowSize_.slider));
    currentCfg_.trailWidth       = static_cast<float>(GetTrackPos(sldTrailWidth_.slider));
    currentCfg_.trailDurationMs  = static_cast<float>(GetTrackPos(sldTrailDur_.slider));
    currentCfg_.trailOpacity     = static_cast<float>(GetTrackPos(sldTrailOpacity_.slider)) / 100.0f;
    currentCfg_.morphStartSpeed  = static_cast<float>(GetTrackPos(sldMorphSpeed_.slider));
    currentCfg_.morphFullSpeed   = std::max(currentCfg_.morphStartSpeed + 450.0f, 1050.0f);
    currentCfg_.morphInMs        = static_cast<float>(GetTrackPos(sldMorphIn_.slider));
    currentCfg_.morphOutMs       = static_cast<float>(GetTrackPos(sldMorphOut_.slider));
    currentCfg_.autoHideDelaySec = static_cast<float>(GetTrackPos(sldAutoHide_.slider));
    currentCfg_.maxTrailNodes    = GetTrackPos(sldTrailNodes_.slider);

    currentCfg_.physicsMotionBlur  = GetCheck(chkPhysicsBlur_);
    currentCfg_.shakeToLocate      = GetCheck(chkShakeLocate_);
    currentCfg_.excludeFromCapture = GetCheck(chkExcludeCapture_);
    currentCfg_.clickPulse         = GetCheck(chkClickPulse_);
    currentCfg_.pauseInFullscreen  = GetCheck(chkFullscreen_);
    currentCfg_.enableHotkeys      = GetCheck(chkEnableHotkeys_);
    currentCfg_.hideTrayIcon       = GetCheck(chkHideTray_);
    currentCfg_.hideSystemArrow    = true;
    currentCfg_.directionalRecovery = true;

    ConfigManager::ClampConfig(currentCfg_);
    UpdateSliderValueLabels();

    if (callbacks_.onConfigChanged) {
        callbacks_.onConfigChanged(currentCfg_, saveToDisk);
    }
}

void SettingsUI::PickColorForButton(int ctrlId) {
    COLORREF initial = RGB(220, 228, 240);
    if (ctrlId == IDC_BTN_COLOR_MAIN) {
        initial = ConfigManager::ParseHexToColorRef(currentCfg_.customColorHex, RGB(220, 228, 240));
    } else if (ctrlId == IDC_BTN_COLOR_ACCENT) {
        initial = ConfigManager::ParseHexToColorRef(currentCfg_.customAccentHex, RGB(126, 200, 255));
    } else if (ctrlId == IDC_BTN_COLOR_TRAIL) {
        std::string src = currentCfg_.customTrailHex.empty() ? currentCfg_.customAccentHex : currentCfg_.customTrailHex;
        initial = ConfigManager::ParseHexToColorRef(src, RGB(126, 200, 255));
    }

    CHOOSECOLORW cc{};
    cc.lStructSize = sizeof(cc);
    cc.hwndOwner = hwnd_;
    cc.rgbResult = initial;
    cc.lpCustColors = customColorSlots_;
    cc.Flags = CC_FULLOPEN | CC_RGBINIT;

    if (ChooseColorW(&cc)) {
        std::string hex = ConfigManager::ColorRefToHex(cc.rgbResult);
        if (ctrlId == IDC_BTN_COLOR_MAIN)        currentCfg_.customColorHex = hex;
        else if (ctrlId == IDC_BTN_COLOR_ACCENT) currentCfg_.customAccentHex = hex;
        else if (ctrlId == IDC_BTN_COLOR_TRAIL)  currentCfg_.customTrailHex = hex;

        currentCfg_.preset = ThemePreset::Custom;
        PopulateFromState();
        if (callbacks_.onConfigChanged) {
            callbacks_.onConfigChanged(currentCfg_, true);
        }
    }
}

void SettingsUI::DrawColorButton(const DRAWITEMSTRUCT* dis) {
    if (!dis) return;
    HDC hdc = dis->hDC;
    RECT rc = dis->rcItem;

    COLORREF swatch = RGB(220, 228, 240);
    std::wstring label;
    if (dis->CtlID == IDC_BTN_COLOR_MAIN) {
        swatch = ConfigManager::ParseHexToColorRef(currentCfg_.customColorHex, RGB(220, 228, 240));
        label = L"主体 " + Utf8ToWide(currentCfg_.customColorHex);
    } else if (dis->CtlID == IDC_BTN_COLOR_ACCENT) {
        swatch = ConfigManager::ParseHexToColorRef(currentCfg_.customAccentHex, RGB(126, 200, 255));
        label = L"光晕 " + Utf8ToWide(currentCfg_.customAccentHex);
    } else {
        std::string hex = currentCfg_.customTrailHex.empty() ? currentCfg_.customAccentHex : currentCfg_.customTrailHex;
        swatch = ConfigManager::ParseHexToColorRef(hex, RGB(126, 200, 255));
        label = currentCfg_.customTrailHex.empty()
            ? L"拖尾 自动"
            : (L"拖尾 " + Utf8ToWide(currentCfg_.customTrailHex));
    }

    bool pressed = (dis->itemState & ODS_SELECTED) != 0;
    HBRUSH fillBr = CreateSolidBrush(pressed ? RGB(232, 238, 248) : RGB(255, 255, 255));
    HPEN borderPen = CreatePen(PS_SOLID, 1, RGB(203, 213, 225));
    HGDIOBJ oldBr = SelectObject(hdc, fillBr);
    HGDIOBJ oldPen = SelectObject(hdc, borderPen);
    RoundRect(hdc, rc.left, rc.top, rc.right, rc.bottom, S(6), S(6));
    SelectObject(hdc, oldBr);
    SelectObject(hdc, oldPen);
    DeleteObject(fillBr);
    DeleteObject(borderPen);

    int pad = S(4);
    int sq = std::max(S(12), static_cast<int>(rc.bottom - rc.top) - pad * 2);
    RECT swRc{ rc.left + pad + S(2), rc.top + pad, rc.left + pad + S(2) + sq, rc.top + pad + sq };
    HBRUSH swBr = CreateSolidBrush(swatch);
    HPEN swPen = CreatePen(PS_SOLID, 1, RGB(148, 163, 184));
    oldBr = SelectObject(hdc, swBr);
    oldPen = SelectObject(hdc, swPen);
    RoundRect(hdc, swRc.left, swRc.top, swRc.right, swRc.bottom, S(4), S(4));
    SelectObject(hdc, oldBr);
    SelectObject(hdc, oldPen);
    DeleteObject(swBr);
    DeleteObject(swPen);

    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, RGB(30, 41, 59));
    HGDIOBJ oldFont = SelectObject(hdc, fontRegular_);
    RECT txtRc{ swRc.right + S(6), rc.top, rc.right - S(4), rc.bottom };
    DrawTextW(hdc, label.c_str(), -1, &txtRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    SelectObject(hdc, oldFont);
}

void SettingsUI::DrawPreviewTile(const DRAWITEMSTRUCT* dis) {
    if (!dis) return;
    const int w = dis->rcItem.right - dis->rcItem.left;
    const int h = dis->rcItem.bottom - dis->rcItem.top;
    if (w <= 2 || h <= 2) return;

    const float fw = static_cast<float>(w);
    const float fh = static_cast<float>(h);
    const float scale = static_cast<float>(dpi_) / 96.0f;

    // Double-buffered offscreen bitmap for zero-flicker anti-aliased GDI+ rendering
    Gdiplus::Bitmap backBmp(w, h, PixelFormat32bppPARGB);
    Gdiplus::Graphics g(&backBmp);
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHighQuality);
    g.Clear(Gdiplus::Color(255, 247, 249, 252));

    const int id = static_cast<int>(dis->CtlID);
    const bool pressed = (dis->itemState & ODS_SELECTED) != 0;
    const bool focused = (dis->itemState & ODS_FOCUS) != 0;

    bool selected = false;
    bool isThemeTile = (id >= IDC_BTN_THEME_FIRST && id < IDC_BTN_THEME_FIRST + static_cast<int>(kThemeCount));
    bool isCursorTile = (id >= IDC_BTN_CURSOR_FIRST && id < IDC_BTN_CURSOR_FIRST + static_cast<int>(kCursorStyleCount));
    bool isTrailTile = (id >= IDC_BTN_TRAIL_FIRST && id < IDC_BTN_TRAIL_FIRST + static_cast<int>(kTrailStyleCount));

    ThemePreset tilePreset = currentCfg_.preset;
    CursorStyle tileCursor = currentCfg_.cursorStyle;
    TrailStyle  tileTrail  = currentCfg_.trailStyle;

    if (isThemeTile) {
        tilePreset = kThemeOrder[id - IDC_BTN_THEME_FIRST];
        selected = (currentCfg_.preset == tilePreset);
    } else if (isCursorTile) {
        tileCursor = static_cast<CursorStyle>(id - IDC_BTN_CURSOR_FIRST);
        selected = (currentCfg_.cursorStyle == tileCursor);
    } else if (isTrailTile) {
        tileTrail = static_cast<TrailStyle>(id - IDC_BTN_TRAIL_FIRST);
        selected = (currentCfg_.trailStyle == tileTrail);
    }

    AppConfig previewCfg = currentCfg_;
    previewCfg.preset = tilePreset;
    previewCfg.cursorStyle = isThemeTile ? CursorStyle::Skydive : tileCursor;
    previewCfg.trailStyle = isThemeTile ? TrailStyle::Comet : tileTrail;
    ThemeColors theme = previewCfg.ResolveTheme();

    const float pad = 1.5f * scale;
    const float radius = 7.0f * scale;
    Gdiplus::GraphicsPath cardPath;
    AddRoundedRectPath(cardPath, pad, pad, fw - pad * 2.0f, fh - pad * 2.0f, radius);

    // Paint clean visual preview backdrop suited to theme contrast
    g.SetClip(&cardPath);
    if (tilePreset == ThemePreset::Obsidian) {
        Gdiplus::SolidBrush lightBg(Gdiplus::Color(255, 242, 245, 250));
        g.FillPath(&lightBg, &cardPath);
    } else if (tilePreset == ThemePreset::Invert) {
        // Diagonal 50/50 dark & light split clearly showing dual-polarity readability!
        Gdiplus::SolidBrush darkBg(Gdiplus::Color(255, 23, 27, 35));
        g.FillRectangle(&darkBg, 0.0f, 0.0f, fw, fh);
        Gdiplus::PointF lightTri[3] = {
            Gdiplus::PointF(fw * 0.62f, 0.0f),
            Gdiplus::PointF(fw, 0.0f),
            Gdiplus::PointF(fw, fh)
        };
        Gdiplus::PointF lightPoly[4] = {
            Gdiplus::PointF(fw * 0.64f, 0.0f),
            Gdiplus::PointF(fw, 0.0f),
            Gdiplus::PointF(fw, fh),
            Gdiplus::PointF(fw * 0.36f, fh)
        };
        (void)lightTri;
        Gdiplus::SolidBrush lightBg(Gdiplus::Color(255, 242, 245, 250));
        g.FillPolygon(&lightBg, lightPoly, 4);
    } else if (tilePreset == ThemePreset::Skydive) {
        Gdiplus::LinearGradientBrush bgBr(
            Gdiplus::PointF(0.0f, 0.0f), Gdiplus::PointF(fw, fh),
            Gdiplus::Color(255, 16, 25, 42), Gdiplus::Color(255, 22, 36, 58));
        g.FillPath(&bgBr, &cardPath);
    } else if (tilePreset == ThemePreset::Pure) {
        Gdiplus::SolidBrush pureBg(Gdiplus::Color(255, 21, 24, 31));
        g.FillPath(&pureBg, &cardPath);
    } else {
        Gdiplus::LinearGradientBrush darkBr(
            Gdiplus::PointF(0.0f, 0.0f), Gdiplus::PointF(fw, fh),
            Gdiplus::Color(255, 27, 32, 43), Gdiplus::Color(255, 34, 41, 54));
        g.FillPath(&darkBr, &cardPath);
    }

    // Draw the pure graphical preview content (NO text!)
    if (isThemeTile) {
        ThemeColors tileTheme = theme;
        if (tilePreset == ThemePreset::Pure) {
            tileTheme.arrowFill.a *= 0.52f;
            tileTheme.trailAlphaScale *= 0.55f;
        }
        float trailX0 = fw * 0.78f;
        float trailY0 = fh * 0.72f;
        float headX   = fw * 0.36f;
        float headY   = fh * 0.44f;
        DrawMiniTrailCurve(g, TrailStyle::Comet, tileTheme, trailX0, trailY0, headX + 3.0f * scale, headY + 2.0f * scale, 4.2f * scale);
        DrawMiniCursorShape(g, CursorStyle::Skydive, tileTheme, headX, headY, 17.5f * scale);
        if (tilePreset == ThemePreset::Custom) {
            DrawColorWheelIcon(g, fw - 12.0f * scale, 10.5f * scale, 5.2f * scale);
        }
    } else if (isCursorTile) {
        // Centered crisp large cursor silhouette preview
        DrawMiniCursorShape(g, tileCursor, theme, fw * 0.50f, fh * 0.50f, 22.0f * scale);
    } else if (isTrailTile) {
        // Expressive full-width curved trail preview
        DrawMiniTrailCurve(g, tileTrail, theme, fw * 0.14f, fh * 0.68f, fw * 0.84f, fh * 0.34f, 4.4f * scale);
    }

    if (pressed) {
        Gdiplus::SolidBrush pressOverlay(Gdiplus::Color(36, 255, 255, 255));
        g.FillPath(&pressOverlay, &cardPath);
    }
    g.ResetClip();

    // Crisp selection border + tiny blue check badge in bottom-right corner
    if (selected) {
        Gdiplus::Pen selPen(Gdiplus::Color(255, 37, 99, 235), 2.2f * scale);
        g.DrawPath(&selPen, &cardPath);

        float br = 5.5f * scale;
        float bx = fw - br - 3.5f * scale;
        float by = fh - br - 3.5f * scale;
        Gdiplus::SolidBrush badgeBr(Gdiplus::Color(255, 37, 99, 235));
        g.FillEllipse(&badgeBr, bx - br, by - br, br * 2.0f, br * 2.0f);

        Gdiplus::Pen chkPen(Gdiplus::Color(255, 255, 255, 255), std::max(1.3f, 1.45f * scale));
        chkPen.SetStartCap(Gdiplus::LineCapRound);
        chkPen.SetEndCap(Gdiplus::LineCapRound);
        chkPen.SetLineJoin(Gdiplus::LineJoinRound);
        Gdiplus::PointF chkPts[3] = {
            Gdiplus::PointF(bx - br * 0.44f, by + br * 0.04f),
            Gdiplus::PointF(bx - br * 0.10f, by + br * 0.38f),
            Gdiplus::PointF(bx + br * 0.46f, by - br * 0.34f)
        };
        g.DrawLines(&chkPen, chkPts, 3);
    } else {
        Gdiplus::Color borderCol = (tilePreset == ThemePreset::Obsidian)
            ? Gdiplus::Color(255, 203, 213, 225)
            : Gdiplus::Color(255, 62, 74, 94);
        if (focused) borderCol = Gdiplus::Color(255, 96, 165, 250);
        Gdiplus::Pen defPen(borderCol, 1.15f * scale);
        g.DrawPath(&defPen, &cardPath);
    }

    Gdiplus::Graphics screenG(dis->hDC);
    screenG.DrawImage(&backBmp, static_cast<INT>(dis->rcItem.left), static_cast<INT>(dis->rcItem.top));
}

LRESULT CALLBACK SettingsUI::StaticWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    SettingsUI* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        self = static_cast<SettingsUI*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    } else {
        self = reinterpret_cast<SettingsUI*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    if (self) return self->WndProc(hwnd, msg, wParam, lParam);
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

LRESULT SettingsUI::WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_ERASEBKGND: {
        if (bgBrush_) {
            RECT rc{};
            GetClientRect(hwnd, &rc);
            FillRect(reinterpret_cast<HDC>(wParam), &rc, bgBrush_);
            return 1;
        }
        break;
    }

    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLORBTN: {
        HDC hdc = reinterpret_cast<HDC>(wParam);
        SetBkColor(hdc, RGB(247, 249, 252));
        SetTextColor(hdc, RGB(28, 34, 46));
        return reinterpret_cast<LRESULT>(bgBrush_ ? bgBrush_ : GetStockObject(WHITE_BRUSH));
    }

    case WM_DRAWITEM: {
        auto* dis = reinterpret_cast<const DRAWITEMSTRUCT*>(lParam);
        if (!dis) break;
        const int id = static_cast<int>(dis->CtlID);
        if (id == IDC_BTN_COLOR_MAIN || id == IDC_BTN_COLOR_ACCENT || id == IDC_BTN_COLOR_TRAIL) {
            DrawColorButton(dis);
            return TRUE;
        }
        if ((id >= IDC_BTN_THEME_FIRST  && id < IDC_BTN_THEME_FIRST  + static_cast<int>(kThemeCount)) ||
            (id >= IDC_BTN_CURSOR_FIRST && id < IDC_BTN_CURSOR_FIRST + static_cast<int>(kCursorStyleCount)) ||
            (id >= IDC_BTN_TRAIL_FIRST  && id < IDC_BTN_TRAIL_FIRST  + static_cast<int>(kTrailStyleCount))) {
            DrawPreviewTile(dis);
            return TRUE;
        }
        break;
    }

    case WM_HSCROLL: {
        if (!suppressEvents_) {
            WORD code = LOWORD(wParam);
            bool save = (code == TB_ENDTRACK || code == TB_THUMBPOSITION || code == TB_PAGEUP || code == TB_PAGEDOWN);
            ReadControlsAndNotify(save);
        }
        return 0;
    }

    case WM_COMMAND: {
        if (suppressEvents_) return 0;
        const int id = LOWORD(wParam);
        const int code = HIWORD(wParam);

        if (code == BN_CLICKED && id >= IDC_BTN_THEME_FIRST && id < IDC_BTN_THEME_FIRST + static_cast<int>(kThemeCount)) {
            currentCfg_.preset = kThemeOrder[id - IDC_BTN_THEME_FIRST];
            InvalidatePreviewButtons();
            if (callbacks_.onConfigChanged) callbacks_.onConfigChanged(currentCfg_, true);
            return 0;
        }
        if (code == BN_CLICKED && id >= IDC_BTN_CURSOR_FIRST && id < IDC_BTN_CURSOR_FIRST + static_cast<int>(kCursorStyleCount)) {
            currentCfg_.cursorStyle = static_cast<CursorStyle>(id - IDC_BTN_CURSOR_FIRST);
            InvalidatePreviewButtons();
            if (callbacks_.onConfigChanged) callbacks_.onConfigChanged(currentCfg_, true);
            return 0;
        }
        if (code == BN_CLICKED && id >= IDC_BTN_TRAIL_FIRST && id < IDC_BTN_TRAIL_FIRST + static_cast<int>(kTrailStyleCount)) {
            currentCfg_.trailStyle = static_cast<TrailStyle>(id - IDC_BTN_TRAIL_FIRST);
            InvalidatePreviewButtons();
            if (callbacks_.onConfigChanged) callbacks_.onConfigChanged(currentCfg_, true);
            return 0;
        }

        const size_t effectIndex = static_cast<size_t>(id - IDC_CHK_EFFECT_FIRST);
        if (code == BN_CLICKED && effectIndex < effects_.size()) {
            const auto& effect = effects_[effectIndex];
            currentCfg_.*effect.flag = GetCheck(effect.check);
            if (callbacks_.onConfigChanged) callbacks_.onConfigChanged(currentCfg_, true);
            return 0;
        }
        if (id == IDC_CHK_ENABLED && code == BN_CLICKED) {
            currentEnabled_ = GetCheck(chkEnabled_);
            if (callbacks_.onEnabledChanged) callbacks_.onEnabledChanged(currentEnabled_);
            return 0;
        }
        if (id == IDC_CHK_AUTOSTART && code == BN_CLICKED) {
            currentAutoStart_ = GetCheck(chkAutoStart_);
            if (callbacks_.onAutoStartChanged) callbacks_.onAutoStartChanged(currentAutoStart_);
            return 0;
        }
        if ((id == IDC_CHK_PHYSICS_BLUR || id == IDC_CHK_SHAKE_LOCATE || id == IDC_CHK_EXCLUDE_CAPTURE ||
             id == IDC_CHK_CLICK_PULSE || id == IDC_CHK_FULLSCREEN || id == IDC_CHK_ENABLE_HOTKEYS ||
             id == IDC_CHK_HIDE_TRAY) && code == BN_CLICKED) {
            ReadControlsAndNotify(true);
            return 0;
        }
        if ((id == IDC_BTN_COLOR_MAIN || id == IDC_BTN_COLOR_ACCENT || id == IDC_BTN_COLOR_TRAIL) && code == BN_CLICKED) {
            PickColorForButton(id);
            return 0;
        }
        if (id == IDC_BTN_UIACCESS && code == BN_CLICKED) {
            if (callbacks_.onToggleUIAccess) callbacks_.onToggleUIAccess();
            return 0;
        }
        if (id == IDC_BTN_CHECK_UPDATES && code == BN_CLICKED) {
            if (callbacks_.onCheckUpdates) callbacks_.onCheckUpdates();
            return 0;
        }
        if (id == IDC_BTN_RESET && code == BN_CLICKED) {
            if (callbacks_.onResetDefaults) callbacks_.onResetDefaults();
            return 0;
        }
        if (id == IDC_BTN_OPEN_JSON && code == BN_CLICKED) {
            if (callbacks_.onOpenConfigFile) callbacks_.onOpenConfigFile();
            return 0;
        }
        if (id == IDC_BTN_RESTORE_CUR && code == BN_CLICKED) {
            if (callbacks_.onRestoreCursors) callbacks_.onRestoreCursors();
            return 0;
        }
        if (id == IDC_BTN_CLOSE && code == BN_CLICKED) {
            DestroyWindow(hwnd);
            return 0;
        }
        break;
    }

    case WM_CLOSE:
        DestroyWindow(hwnd);
        return 0;

    case WM_NCDESTROY:
        hwnd_ = nullptr;
        tooltipHwnd_ = nullptr;
        if (fontRegular_) { DeleteObject(fontRegular_); fontRegular_ = nullptr; }
        if (fontBold_)    { DeleteObject(fontBold_);    fontBold_ = nullptr; }
        if (fontTitle_)   { DeleteObject(fontTitle_);   fontTitle_ = nullptr; }
        if (bgBrush_)     { DeleteObject(bgBrush_);     bgBrush_ = nullptr; }
        if (callbacks_.onSettingsClosed) callbacks_.onSettingsClosed();
        return 0;
    }

    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

} // namespace fc
