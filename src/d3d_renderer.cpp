#include "d3d_renderer.h"
#include "shaders.h"

#include <d3dcompiler.h>
#include <dwmapi.h>
#include <shellapi.h>
#include <shellscalingapi.h>
#include <wincodec.h>
#include <algorithm>
#include <cmath>
#include <cstring>

using Microsoft::WRL::ComPtr;

namespace fc {

namespace {

constexpr wchar_t kOverlayClassName[] = L"FluidCursorOverlayClass";
constexpr DWORD kZbidUIAccess = 2;

using CreateWindowInBandFn = HWND(WINAPI*)(
    DWORD dwExStyle,
    LPCWSTR lpClassName,
    LPCWSTR lpWindowName,
    DWORD dwStyle,
    int X, int Y, int nWidth, int nHeight,
    HWND hWndParent,
    HMENU hMenu,
    HINSTANCE hInstance,
    LPVOID lpParam,
    DWORD dwBand);

bool CurrentProcessHasUIAccess() {
    HANDLE hToken = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &hToken)) {
        return false;
    }
    DWORD uiAccess = 0;
    DWORD retLen = 0;
    bool has = (GetTokenInformation(hToken, TokenUIAccess, &uiAccess, sizeof(uiAccess), &retLen) && uiAccess != 0);
    CloseHandle(hToken);
    return has;
}

float QueryMonitorDpiScale(HMONITOR hMon) {
    UINT dpiX = 96, dpiY = 96;
    if (SUCCEEDED(GetDpiForMonitor(hMon, MDT_EFFECTIVE_DPI, &dpiX, &dpiY)) && dpiX >= 72) {
        return static_cast<float>(dpiX) / 96.0f;
    }
    return 1.0f;
}

float QueryMonitorRefreshHz(HMONITOR hMon) {
    MONITORINFOEXW mi{};
    mi.cbSize = sizeof(mi);
    if (GetMonitorInfoW(hMon, &mi)) {
        DEVMODEW dm{};
        dm.dmSize = sizeof(dm);
        if (EnumDisplaySettingsW(mi.szDevice, ENUM_CURRENT_SETTINGS, &dm) && dm.dmDisplayFrequency > 1) {
            return std::clamp(static_cast<float>(dm.dmDisplayFrequency), 30.0f, 360.0f);
        }
    }
    return 60.0f;
}

struct AutoHideTaskbarInfo {
    bool enabled = false;
    UINT edge = ABE_BOTTOM;
    HMONITOR hMon = nullptr;
};

// Pure local Win32 check (ZERO Explorer/Shell RPC such as SHAppBarMessage, which can block
// the main UI thread when installers or voice overlays exit and stall explorer.exe!).
// Detects auto-hide taskbar edge purely via Shell_TrayWnd geometry vs monitor bounds.
AutoHideTaskbarInfo QueryAutoHideTaskbar() {
    AutoHideTaskbarInfo info{};
    HWND tb = FindWindowW(L"Shell_TrayWnd", nullptr);
    if (!tb) return info;

    HMONITOR mon = MonitorFromWindow(tb, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    RECT tbRc{};
    if (!GetMonitorInfoW(mon, &mi) || !GetWindowRect(tb, &tbRc)) {
        return info;
    }

    const bool workEqualsMonitor =
        (mi.rcWork.left == mi.rcMonitor.left) &&
        (mi.rcWork.top == mi.rcMonitor.top) &&
        (mi.rcWork.right == mi.rcMonitor.right) &&
        (mi.rcWork.bottom == mi.rcMonitor.bottom);
    const LONG tbW = tbRc.right - tbRc.left;
    const LONG tbH = tbRc.bottom - tbRc.top;
    if (!workEqualsMonitor && tbW > 8 && tbH > 8) {
        return info;
    }

    info.enabled = true;
    info.hMon = mon;
    const LONG monW = mi.rcMonitor.right - mi.rcMonitor.left;
    const LONG monH = mi.rcMonitor.bottom - mi.rcMonitor.top;
    const LONG cx = (tbRc.left + tbRc.right) / 2;
    const LONG cy = (tbRc.top + tbRc.bottom) / 2;
    if (tbH < tbW) {
        info.edge = (cy < mi.rcMonitor.top + monH / 2) ? ABE_TOP : ABE_BOTTOM;
    } else {
        info.edge = (cx < mi.rcMonitor.left + monW / 2) ? ABE_LEFT : ABE_RIGHT;
    }
    return info;
}

RECT ClampRectToSize(RECT r, LONG width, LONG height) {
    RECT out{};
    out.left   = std::clamp(r.left,   0L, width);
    out.top    = std::clamp(r.top,    0L, height);
    out.right  = std::clamp(r.right,  0L, width);
    out.bottom = std::clamp(r.bottom, 0L, height);
    return out;
}

bool IsValidRect(const RECT& r) {
    return (r.right > r.left) && (r.bottom > r.top);
}

bool SaveBGRA32ToPng(const std::wstring& path, UINT width, UINT height, const std::vector<uint8_t>& bgra) {
    ComPtr<IWICImagingFactory> factory;
    HRESULT hr = CoCreateInstance(
        CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory));
    if (FAILED(hr)) return false;

    ComPtr<IWICStream> stream;
    hr = factory->CreateStream(&stream);
    if (FAILED(hr)) return false;
    hr = stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE);
    if (FAILED(hr)) return false;

    ComPtr<IWICBitmapEncoder> encoder;
    hr = factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder);
    if (FAILED(hr)) return false;
    hr = encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache);
    if (FAILED(hr)) return false;

    ComPtr<IWICBitmapFrameEncode> frame;
    hr = encoder->CreateNewFrame(&frame, nullptr);
    if (FAILED(hr)) return false;
    hr = frame->Initialize(nullptr);
    if (FAILED(hr)) return false;
    hr = frame->SetSize(width, height);
    if (FAILED(hr)) return false;

    WICPixelFormatGUID fmt = GUID_WICPixelFormat32bppBGRA;
    hr = frame->SetPixelFormat(&fmt);
    if (FAILED(hr)) return false;

    hr = frame->WritePixels(
        height,
        width * 4,
        static_cast<UINT>(bgra.size()),
        const_cast<BYTE*>(bgra.data()));
    if (FAILED(hr)) return false;

    hr = frame->Commit();
    if (FAILED(hr)) return false;
    return SUCCEEDED(encoder->Commit());
}

} // namespace

D3DRenderer::D3DRenderer() = default;

D3DRenderer::~D3DRenderer() {
    Shutdown();
}

LRESULT CALLBACK D3DRenderer::OverlayWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_NCHITTEST:
        return HTTRANSPARENT;
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    case WM_ERASEBKGND:
        return 1;
    default:
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
}

bool D3DRenderer::RegisterOverlayClass(HINSTANCE hInstance) {
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = OverlayWndProc;
    wc.hInstance = hInstance;
    wc.lpszClassName = kOverlayClassName;
    ATOM atom = RegisterClassExW(&wc);
    return atom != 0 || GetLastError() == ERROR_CLASS_ALREADY_EXISTS;
}

std::vector<MonitorWindowDesc> D3DRenderer::CreateOverlayWindows(HINSTANCE hInstance, bool excludeFromCapture) {
    struct MonEntry {
        HMONITOR hMon;
        RECT rect;
    };
    std::vector<MonEntry> found;

    EnumDisplayMonitors(
        nullptr, nullptr,
        [](HMONITOR hMon, HDC, LPRECT lprc, LPARAM data) -> BOOL {
            auto* vec = reinterpret_cast<std::vector<MonEntry>*>(data);
            MONITORINFO mi{};
            mi.cbSize = sizeof(mi);
            if (GetMonitorInfoW(hMon, &mi)) {
                vec->push_back({ hMon, mi.rcMonitor });
            } else if (lprc) {
                vec->push_back({ hMon, *lprc });
            }
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&found));

    const AutoHideTaskbarInfo autoHideTb = QueryAutoHideTaskbar();

    std::vector<MonitorWindowDesc> result;
    result.reserve(found.size());

    CreateWindowInBandFn createInBand = nullptr;
    if (CurrentProcessHasUIAccess()) {
        HMODULE hUser32 = GetModuleHandleW(L"user32.dll");
        if (hUser32) {
            createInBand = reinterpret_cast<CreateWindowInBandFn>(
                GetProcAddress(hUser32, "CreateWindowInBand"));
        }
    }

    // WS_EX_NOREDIRECTIONBITMAP: zero-copy GPU DirectComposition surface without GDI redirection bitmap
    // WS_EX_LAYERED | WS_EX_TRANSPARENT: REQUIRED pair on Windows 10/11 for cross-process click & wheel pass-through
    const DWORD exStyle = WS_EX_NOREDIRECTIONBITMAP |
                          WS_EX_LAYERED |
                          WS_EX_TRANSPARENT |
                          WS_EX_TOPMOST |
                          WS_EX_TOOLWINDOW |
                          WS_EX_NOACTIVATE;

    for (auto entry : found) {
        // Always inset every monitor overlay by 1px (along the auto-hide taskbar edge when active,
        // or the bottom edge otherwise). This accomplishes two critical stability guarantees:
        //  1) Shell's RudeWindowManager NEVER classifies FluidCursorOverlay as fullscreen (auto-hide taskbar works 100%).
        //  2) Windows DWM / Optimus / AMD MPO drivers NEVER promote this transparent overlay into
        //     Fullscreen Independent Flip / MPO plane, preventing black-screen lockups on mixed-DPI laptops!
        if (autoHideTb.enabled && (autoHideTb.hMon == nullptr || autoHideTb.hMon == entry.hMon)) {
            switch (autoHideTb.edge) {
            case ABE_TOP:    entry.rect.top    += 1; break;
            case ABE_LEFT:   entry.rect.left   += 1; break;
            case ABE_RIGHT:  entry.rect.right  -= 1; break;
            case ABE_BOTTOM:
            default:         entry.rect.bottom -= 1; break;
            }
        } else {
            entry.rect.bottom -= 1;
        }

        const int width = entry.rect.right - entry.rect.left;
        const int height = entry.rect.bottom - entry.rect.top;
        if (width <= 0 || height <= 0) continue;

        HWND hwnd = nullptr;
        if (createInBand) {
            hwnd = createInBand(
                exStyle,
                kOverlayClassName,
                L"FluidCursorOverlay",
                WS_POPUP,
                entry.rect.left, entry.rect.top, width, height,
                nullptr, nullptr, hInstance, nullptr,
                kZbidUIAccess);
        }
        if (!hwnd) {
            hwnd = CreateWindowExW(
                exStyle,
                kOverlayClassName,
                L"FluidCursorOverlay",
                WS_POPUP,
                entry.rect.left, entry.rect.top, width, height,
                nullptr, nullptr, hInstance, nullptr);
        }
        if (!hwnd) continue;

        // Explicitly tell Windows Explorer's RudeWindowManager NOT to treat this transparent
        // overlay as a fullscreen app (prevents blocking auto-hide taskbar & notifications!).
        SetPropW(hwnd, L"NonRudeHWND", reinterpret_cast<HANDLE>(TRUE));

        // Taskbar thumbnail Peek can fade even a topmost window without changing its Z-order.
        const BOOL excludeFromPeek = TRUE;
        DwmSetWindowAttribute(hwnd, DWMWA_EXCLUDED_FROM_PEEK, &excludeFromPeek, sizeof(excludeFromPeek));

        // Optional: exclude overlay cursor from screenshots & screen capture (Win10 2004+)
#ifndef WDA_EXCLUDEFROMCAPTURE
#define WDA_EXCLUDEFROMCAPTURE 0x00000011
#endif
        if (excludeFromCapture) {
            SetWindowDisplayAffinity(hwnd, WDA_EXCLUDEFROMCAPTURE);
        }

        // Required for WS_EX_LAYERED windows so DWM composites the DirectComposition visual at full alpha
        SetLayeredWindowAttributes(hwnd, 0, 255, LWA_ALPHA);
        ShowWindow(hwnd, SW_SHOWNOACTIVATE);
        SetWindowPos(
            hwnd, HWND_TOPMOST,
            entry.rect.left, entry.rect.top, width, height,
            SWP_NOACTIVATE | SWP_SHOWWINDOW | SWP_NOOWNERZORDER);

        MonitorWindowDesc desc{};
        desc.hMonitor = entry.hMon;
        desc.bounds = entry.rect;
        desc.dpiScale = QueryMonitorDpiScale(entry.hMon);
        desc.refreshHz = QueryMonitorRefreshHz(entry.hMon);
        desc.hwnd = hwnd;
        result.push_back(desc);
    }

    return result;
}

void D3DRenderer::ApplyCaptureExclusion(const std::vector<MonitorWindowDesc>& windows, bool excludeFromCapture) {
#ifndef WDA_EXCLUDEFROMCAPTURE
#define WDA_EXCLUDEFROMCAPTURE 0x00000011
#endif
    const DWORD affinity = excludeFromCapture ? WDA_EXCLUDEFROMCAPTURE : WDA_NONE;
    for (const auto& w : windows) {
        if (w.hwnd && IsWindow(w.hwnd)) {
            SetWindowDisplayAffinity(w.hwnd, affinity);
        }
    }
}

void D3DRenderer::RefreshOverlayTopmost(const std::vector<MonitorWindowDesc>& windows) {
    for (const auto& w : windows) {
        if (w.hwnd && IsWindow(w.hwnd)) {
            SetWindowPos(
                w.hwnd, HWND_TOPMOST,
                0, 0, 0, 0,
                SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER | SWP_ASYNCWINDOWPOS);
        }
    }
}

void D3DRenderer::DestroyOverlayWindows(std::vector<MonitorWindowDesc>& windows) {
    for (auto& w : windows) {
        if (w.hwnd && IsWindow(w.hwnd)) {
            RemovePropW(w.hwnd, L"NonRudeHWND");
            DestroyWindow(w.hwnd);
        }
        w.hwnd = nullptr;
    }
    windows.clear();
}

bool D3DRenderer::InitializeDeviceOnly() {
    deviceLost_ = false;
    return CreateDeviceAndPipeline();
}

void D3DRenderer::Shutdown() {
    DetachMonitors();
    rastState_.Reset();
    blendState_.Reset();
    frameCB_.Reset();
    ps_.Reset();
    vs_.Reset();
    dcompDevice_.Reset();
    context_.Reset();
    device_.Reset();
    dxgiFactory_.Reset();
    deviceLost_ = false;
}

bool D3DRenderer::CreateDeviceAndPipeline() {
    HRESULT hr = CreateDXGIFactory2(0, IID_PPV_ARGS(&dxgiFactory_));
    if (FAILED(hr)) return false;

    const D3D_FEATURE_LEVEL levels[] = {
        D3D_FEATURE_LEVEL_11_1,
        D3D_FEATURE_LEVEL_11_0,
        D3D_FEATURE_LEVEL_10_1,
        D3D_FEATURE_LEVEL_10_0
    };
    D3D_FEATURE_LEVEL actualLevel{};
    UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;

    hr = D3D11CreateDevice(
        nullptr,
        D3D_DRIVER_TYPE_HARDWARE,
        nullptr,
        flags,
        levels,
        static_cast<UINT>(std::size(levels)),
        D3D11_SDK_VERSION,
        &device_,
        &actualLevel,
        &context_);
    if (FAILED(hr)) {
        hr = D3D11CreateDevice(
            nullptr,
            D3D_DRIVER_TYPE_WARP,
            nullptr,
            flags,
            levels,
            static_cast<UINT>(std::size(levels)),
            D3D11_SDK_VERSION,
            &device_,
            &actualLevel,
            &context_);
        if (FAILED(hr)) return false;
    }

    ComPtr<IDXGIDevice1> dxgiDevice1;
    if (SUCCEEDED(device_.As(&dxgiDevice1))) {
        dxgiDevice1->SetMaximumFrameLatency(1);
    }

    ComPtr<IDXGIDevice> dxgiDevice;
    hr = device_.As(&dxgiDevice);
    if (FAILED(hr)) return false;

    hr = DCompositionCreateDevice(dxgiDevice.Get(), IID_PPV_ARGS(&dcompDevice_));
    if (FAILED(hr)) return false;

    if (!vsBlob_ || !psBlob_) {
        ComPtr<ID3DBlob> errBlob;
        UINT compileFlags = D3DCOMPILE_ENABLE_STRICTNESS | D3DCOMPILE_OPTIMIZATION_LEVEL3;
        const std::string hlslSrc = GetFluidCursorHLSL();

        hr = D3DCompile(
            hlslSrc.c_str(),
            hlslSrc.size(),
            "FluidCursor.hlsl",
            nullptr,
            nullptr,
            "VSMain",
            "vs_4_0",
            compileFlags,
            0,
            &vsBlob_,
            &errBlob);
        if (FAILED(hr)) {
            if (errBlob) {
                OutputDebugStringA(static_cast<const char*>(errBlob->GetBufferPointer()));
            }
            vsBlob_.Reset();
            return false;
        }

        errBlob.Reset();
        hr = D3DCompile(
            hlslSrc.c_str(),
            hlslSrc.size(),
            "FluidCursor.hlsl",
            nullptr,
            nullptr,
            "PSMain",
            "ps_4_0",
            compileFlags,
            0,
            &psBlob_,
            &errBlob);
        if (FAILED(hr)) {
            if (errBlob) {
                OutputDebugStringA(static_cast<const char*>(errBlob->GetBufferPointer()));
            }
            psBlob_.Reset();
            return false;
        }
    }

    hr = device_->CreateVertexShader(vsBlob_->GetBufferPointer(), vsBlob_->GetBufferSize(), nullptr, &vs_);
    if (FAILED(hr)) return false;

    hr = device_->CreatePixelShader(psBlob_->GetBufferPointer(), psBlob_->GetBufferSize(), nullptr, &ps_);
    if (FAILED(hr)) return false;

    D3D11_BUFFER_DESC cbDesc{};
    cbDesc.ByteWidth = sizeof(FrameCBData);
    cbDesc.Usage = D3D11_USAGE_DYNAMIC;
    cbDesc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    cbDesc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    hr = device_->CreateBuffer(&cbDesc, nullptr, &frameCB_);
    if (FAILED(hr)) return false;

    D3D11_BLEND_DESC bd{};
    bd.RenderTarget[0].BlendEnable = TRUE;
    bd.RenderTarget[0].SrcBlend = D3D11_BLEND_ONE;
    bd.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
    bd.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
    bd.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
    bd.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
    bd.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
    bd.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    hr = device_->CreateBlendState(&bd, &blendState_);
    if (FAILED(hr)) return false;

    D3D11_RASTERIZER_DESC rd{};
    rd.FillMode = D3D11_FILL_SOLID;
    rd.CullMode = D3D11_CULL_NONE;
    rd.DepthClipEnable = FALSE;
    rd.ScissorEnable = TRUE;
    hr = device_->CreateRasterizerState(&rd, &rastState_);
    if (FAILED(hr)) return false;

    return true;
}

void D3DRenderer::DetachMonitors() {
    for (auto& m : monitors_) {
        if (m.frameWaitable) {
            CloseHandle(m.frameWaitable);
            m.frameWaitable = nullptr;
        }
        if (m.dcompVisual) m.dcompVisual->SetContent(nullptr);
        if (m.dcompTarget) m.dcompTarget->SetRoot(nullptr);
        m.dcompVisual.Reset();
        m.dcompTarget.Reset();
        m.rtv.Reset();
        m.swapChain.Reset();
        m.hwnd = nullptr;
    }
    monitors_.clear();
    if (dcompDevice_) {
        dcompDevice_->Commit();
    }
}

bool D3DRenderer::AttachMonitor(const MonitorWindowDesc& desc) {
    const int width = desc.bounds.right - desc.bounds.left;
    const int height = desc.bounds.bottom - desc.bounds.top;
    if (width <= 0 || height <= 0 || !desc.hwnd || !IsWindow(desc.hwnd)) return false;

    MonitorOverlay ov{};
    ov.hMonitor = desc.hMonitor;
    ov.bounds = desc.bounds;
    ov.dpiScale = desc.dpiScale;
    ov.refreshHz = desc.refreshHz;
    ov.hwnd = desc.hwnd;

    // FLIP_DISCARD + full-surface GPU Fast Clear (ClearRenderTargetView) + FRAME_LATENCY_WAITABLE_OBJECT:
    //  1) Guarantees 100% of pixels outside our tight OBB cursor/trail are ALWAYS transparent (0,0,0,0),
    //     eliminating FLIP_SEQUENTIAL + Present1 dirty-rect black-screen / "eraser" corruption on any GPU driver!
    //  2) Preserves strict 1-frame low-end GPU backpressure, OBB pixel reduction, and 0% idle GPU sleep!
    DXGI_SWAP_CHAIN_DESC1 scDesc{};
    scDesc.Width = static_cast<UINT>(width);
    scDesc.Height = static_cast<UINT>(height);
    scDesc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    scDesc.SampleDesc.Count = 1;
    scDesc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    scDesc.BufferCount = 2;
    scDesc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    scDesc.AlphaMode = DXGI_ALPHA_MODE_PREMULTIPLIED;
    scDesc.Scaling = DXGI_SCALING_STRETCH;
    scDesc.Flags = DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT;

    HRESULT hr = dxgiFactory_->CreateSwapChainForComposition(
        device_.Get(), &scDesc, nullptr, &ov.swapChain);
    if (FAILED(hr)) {
        scDesc.Flags = 0;
        hr = dxgiFactory_->CreateSwapChainForComposition(
            device_.Get(), &scDesc, nullptr, &ov.swapChain);
        if (FAILED(hr)) return false;
    }

    if (scDesc.Flags & DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT) {
        ComPtr<IDXGISwapChain2> sc2;
        if (SUCCEEDED(ov.swapChain.As(&sc2))) {
            sc2->SetMaximumFrameLatency(1);
            ov.frameWaitable = sc2->GetFrameLatencyWaitableObject();
        }
    }

    ComPtr<ID3D11Texture2D> backBuffer;
    hr = ov.swapChain->GetBuffer(0, IID_PPV_ARGS(&backBuffer));
    if (FAILED(hr)) {
        if (ov.frameWaitable) CloseHandle(ov.frameWaitable);
        return false;
    }

    hr = device_->CreateRenderTargetView(backBuffer.Get(), nullptr, &ov.rtv);
    if (FAILED(hr)) {
        if (ov.frameWaitable) CloseHandle(ov.frameWaitable);
        return false;
    }

    hr = dcompDevice_->CreateTargetForHwnd(ov.hwnd, TRUE, &ov.dcompTarget);
    if (FAILED(hr)) {
        if (ov.frameWaitable) CloseHandle(ov.frameWaitable);
        return false;
    }

    hr = dcompDevice_->CreateVisual(&ov.dcompVisual);
    if (FAILED(hr)) {
        if (ov.frameWaitable) CloseHandle(ov.frameWaitable);
        return false;
    }

    hr = ov.dcompVisual->SetContent(ov.swapChain.Get());
    if (FAILED(hr)) {
        if (ov.frameWaitable) CloseHandle(ov.frameWaitable);
        return false;
    }

    hr = ov.dcompTarget->SetRoot(ov.dcompVisual.Get());
    if (FAILED(hr)) {
        if (ov.frameWaitable) CloseHandle(ov.frameWaitable);
        return false;
    }

    // Present an initial 100% transparent frame so DWM immediately binds a clean alpha=0 surface
    const float clearColor[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
    if (ov.frameWaitable) WaitForSingleObject(ov.frameWaitable, 16);
    context_->ClearRenderTargetView(ov.rtv.Get(), clearColor);
    ov.swapChain->Present(0, 0);
    dcompDevice_->Commit();

    ov.hasDrawnContent = false;

    monitors_.push_back(std::move(ov));
    return true;
}

bool D3DRenderer::AttachMonitors(const std::vector<MonitorWindowDesc>& windows) {
    DetachMonitors();
    if (!device_ || !dcompDevice_) return false;

    bool anyOk = false;
    for (const auto& desc : windows) {
        if (AttachMonitor(desc)) {
            anyOk = true;
        }
    }
    return anyOk;
}

bool D3DRenderer::HandleDeviceLostIfNeeded(const std::vector<MonitorWindowDesc>& windows) {
    if (!device_) return false;
    if (!deviceLost_ && device_->GetDeviceRemovedReason() == S_OK) {
        return true;
    }

    Shutdown();
    if (!CreateDeviceAndPipeline()) return false;
    return AttachMonitors(windows);
}

void D3DRenderer::FillConstantBuffer(
    FrameCBData& cb,
    float originX,
    float originY,
    float width,
    float height,
    const MotionSnapshot& snap,
    const AppConfig& cfg,
    bool showArrow) const {

    std::memset(&cb, 0, sizeof(cb));
    ThemeColors theme = cfg.ResolveTheme();

    cb.viewportOriginSize[0] = originX;
    cb.viewportOriginSize[1] = originY;
    cb.viewportOriginSize[2] = width;
    cb.viewportOriginSize[3] = height;

    bool hasCustomCorners = (std::abs(snap.quadCorners[1][0] - snap.quadCorners[0][0]) > 0.5f ||
                             std::abs(snap.quadCorners[2][1] - snap.quadCorners[0][1]) > 0.5f ||
                             std::abs(snap.quadCorners[1][1] - snap.quadCorners[0][1]) > 0.5f);
    if (hasCustomCorners) {
        cb.quadCorners01[0] = snap.quadCorners[0][0] - originX;
        cb.quadCorners01[1] = snap.quadCorners[0][1] - originY;
        cb.quadCorners01[2] = snap.quadCorners[1][0] - originX;
        cb.quadCorners01[3] = snap.quadCorners[1][1] - originY;
        cb.quadCorners23[0] = snap.quadCorners[2][0] - originX;
        cb.quadCorners23[1] = snap.quadCorners[2][1] - originY;
        cb.quadCorners23[2] = snap.quadCorners[3][0] - originX;
        cb.quadCorners23[3] = snap.quadCorners[3][1] - originY;
    } else {
        float x0 = std::clamp(snap.minX - originX, 0.0f, width);
        float y0 = std::clamp(snap.minY - originY, 0.0f, height);
        float x1 = std::clamp(snap.maxX - originX, 0.0f, width);
        float y1 = std::clamp(snap.maxY - originY, 0.0f, height);
        cb.quadCorners01[0] = x0; cb.quadCorners01[1] = y0;
        cb.quadCorners01[2] = x1; cb.quadCorners01[3] = y0;
        cb.quadCorners23[0] = x0; cb.quadCorners23[1] = y1;
        cb.quadCorners23[2] = x1; cb.quadCorners23[3] = y1;
    }

    if (snap.trailMaxX > snap.trailMinX && snap.trailMaxY > snap.trailMinY) {
        cb.trailBounds[0] = snap.trailMinX - originX;
        cb.trailBounds[1] = snap.trailMinY - originY;
        cb.trailBounds[2] = snap.trailMaxX - originX;
        cb.trailBounds[3] = snap.trailMaxY - originY;
    } else {
        cb.trailBounds[0] = 0.0f;
        cb.trailBounds[1] = 0.0f;
        cb.trailBounds[2] = width;
        cb.trailBounds[3] = height;
    }

    cb.headState[0] = snap.headX - originX;
    cb.headState[1] = snap.headY - originY;
    cb.headState[2] = snap.morph;
    cb.headState[3] = snap.arrowAngle;

    float widthMult = 1.0f;
    if (cfg.trailStyle == TrailStyle::Minimal) widthMult = 0.62f;
    else if (cfg.trailStyle == TrailStyle::Neon) widthMult = 1.08f;
    else if (cfg.trailStyle == TrailStyle::Beads) widthMult = 0.92f;
    else if (cfg.trailStyle == TrailStyle::Fluid) widthMult = 1.12f;

    cb.geomParams[0] = cfg.arrowSize * snap.dpiScale;
    cb.geomParams[1] = (cfg.trailWidth * 0.5f * widthMult) * snap.dpiScale;
    cb.geomParams[2] = snap.dpiScale;
    cb.geomParams[3] = showArrow ? 1.0f : 0.0f;

    cb.clickState[0] = snap.clickScale;
    cb.clickState[1] = snap.clickPulse;
    cb.clickState[2] = snap.clickX - originX;
    cb.clickState[3] = snap.clickY - originY;

    const float peakOpacity = std::clamp(cfg.trailOpacity * theme.trailAlphaScale, 0.04f, 0.98f);
    cb.styleParams[0] = peakOpacity;
    cb.styleParams[1] = theme.glowBoost;
    const size_t nodeCount = std::min(snap.trail.size(), MotionEngine::kMaxShaderTrailPoints);
    cb.styleParams[2] = static_cast<float>(nodeCount);
    cb.styleParams[3] = std::clamp(snap.masterOpacity, 0.0f, 1.0f);

    cb.shapeState[0] = static_cast<float>(snap.prevShape);
    cb.shapeState[1] = static_cast<float>(snap.currShape);
    cb.shapeState[2] = snap.shapeBlend;
    cb.shapeState[3] = snap.curveSpin;

    cb.variantParams[0] = static_cast<float>(static_cast<int>(cfg.cursorStyle));
    cb.variantParams[1] = static_cast<float>(static_cast<int>(cfg.trailStyle));
    cb.variantParams[2] = snap.timeSec;
    // Continue warming past full morph. Use logical speed so DPI and shutter
    // duration don't change the palette, even after the shape has saturated.
    const float range = std::max(1.0f, cfg.morphFullSpeed - cfg.morphStartSpeed);
    const float t = std::clamp((snap.speedDip - cfg.morphStartSpeed) / (2.0f * range), 0.0f, 1.0f);
    cb.variantParams[3] = cfg.speedColors ? t * t * (3.0f - 2.0f * t) : 0.0f;

    cb.arrowFillColor[0] = theme.arrowFill.r;
    cb.arrowFillColor[1] = theme.arrowFill.g;
    cb.arrowFillColor[2] = theme.arrowFill.b;
    cb.arrowFillColor[3] = theme.arrowFill.a;

    cb.arrowRimColor[0] = theme.arrowRim.r;
    cb.arrowRimColor[1] = theme.arrowRim.g;
    cb.arrowRimColor[2] = theme.arrowRim.b;
    cb.arrowRimColor[3] = theme.arrowRim.a;

    cb.arrowShadowColor[0] = theme.arrowShadow.r;
    cb.arrowShadowColor[1] = theme.arrowShadow.g;
    cb.arrowShadowColor[2] = theme.arrowShadow.b;
    cb.arrowShadowColor[3] = theme.arrowShadow.a;

    cb.trailCoreColor[0] = theme.trailCore.r;
    cb.trailCoreColor[1] = theme.trailCore.g;
    cb.trailCoreColor[2] = theme.trailCore.b;
    cb.trailCoreColor[3] = theme.trailCore.a;

    cb.trailEdgeColor[0] = theme.trailEdge.r;
    cb.trailEdgeColor[1] = theme.trailEdge.g;
    cb.trailEdgeColor[2] = theme.trailEdge.b;
    cb.trailEdgeColor[3] = theme.trailEdge.a;

    // Use the spline tangent rather than the cursor's lagging recovery angle.
    if (cfg.slashEffect && snap.slash > 0.0f && nodeCount >= 2) {
        const float dx = snap.trail[0].x - snap.trail[1].x;
        const float dy = snap.trail[0].y - snap.trail[1].y;
        const float len = std::hypot(dx, dy);
        if (len > 0.001f) {
            cb.slashParams[0] = dx / len;
            cb.slashParams[1] = dy / len;
            cb.slashParams[2] = snap.slash;
        }
    }

    for (size_t i = 0; i < nodeCount; ++i) {
        cb.trailNodes[i][0] = snap.trail[i].x - originX;
        cb.trailNodes[i][1] = snap.trail[i].y - originY;
        cb.trailNodes[i][2] = snap.trail[i].radius;
        cb.trailNodes[i][3] = snap.trail[i].alpha;
    }
    for (size_t i = 0; i < snap.sparks.size() && i < MotionEngine::kMaxSparks; ++i) {
        const auto& spark = snap.sparks[i];
        cb.sparkSegments[i][0] = spark.x - originX;
        cb.sparkSegments[i][1] = spark.y - originY;
        cb.sparkSegments[i][2] = spark.dx;
        cb.sparkSegments[i][3] = spark.dy;
        cb.sparkStyles[i][0] = spark.radius;
        cb.sparkStyles[i][1] = spark.alpha;
    }
}

static UINT InstanceCount(const MotionSnapshot& snap) {
    return 1u + static_cast<UINT>(std::min(snap.sparks.size(), MotionEngine::kMaxSparks));
}

bool D3DRenderer::RenderFrame(
    const MotionSnapshot& snap,
    const AppConfig& cfg,
    bool showArrow,
    bool visible,
    bool forceSubmit) {

    if (!device_ || !context_ || monitors_.empty()) return true;

    const float clearColor[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
    bool anyPresented = false;
    bool anySkippedForBackpressure = false;

    const bool hasAnything = visible &&
                             (snap.masterOpacity > 0.002f) &&
                             (showArrow || !snap.trail.empty() || !snap.sparks.empty() || snap.clickPulse > 0.001f);

    for (auto& m : monitors_) {
        const LONG widthL = m.bounds.right - m.bounds.left;
        const LONG heightL = m.bounds.bottom - m.bounds.top;
        const float originX = static_cast<float>(m.bounds.left);
        const float originY = static_cast<float>(m.bounds.top);
        const float width = static_cast<float>(widthL);
        const float height = static_cast<float>(heightL);

        bool overlaps = hasAnything &&
            (snap.maxX > originX) && (snap.minX < originX + width) &&
            (snap.maxY > originY) && (snap.minY < originY + height);

        if (!overlaps && !m.hasDrawnContent) {
            continue;
        }

        if (m.frameWaitable) {
            DWORD waitMs = forceSubmit ? 10 : 1;
            if (WaitForSingleObject(m.frameWaitable, waitMs) == WAIT_TIMEOUT && !forceSubmit) {
                anySkippedForBackpressure = true;
                continue;
            }
        }

        RECT currRect{};
        if (overlaps) {
            currRect.left   = static_cast<LONG>(std::floor(snap.minX - originX)) - 2;
            currRect.top    = static_cast<LONG>(std::floor(snap.minY - originY)) - 2;
            currRect.right  = static_cast<LONG>(std::ceil(snap.maxX - originX)) + 2;
            currRect.bottom = static_cast<LONG>(std::ceil(snap.maxY - originY)) + 2;
            currRect = ClampRectToSize(currRect, widthL, heightL);
            if (!IsValidRect(currRect)) {
                overlaps = false;
            }
        }

        // 1. Hardware Fast Clear the full swapchain backbuffer to 100% transparent (0,0,0,0)
        //    (Eliminates any partial-clear / driver black-screen "eraser" artifacts across all GPUs!)
        context_->ClearRenderTargetView(m.rtv.Get(), clearColor);

        // 2. Draw tight OBB quad inside hardware-scissored bounds
        if (overlaps) {
            ID3D11RenderTargetView* rtvs[] = { m.rtv.Get() };
            context_->OMSetRenderTargets(1, rtvs, nullptr);

            D3D11_VIEWPORT vp{ 0.0f, 0.0f, width, height, 0.0f, 1.0f };
            context_->RSSetViewports(1, &vp);

            D3D11_RECT scissor{ currRect.left, currRect.top, currRect.right, currRect.bottom };
            context_->RSSetScissorRects(1, &scissor);

            FrameCBData cb{};
            FillConstantBuffer(cb, originX, originY, width, height, snap, cfg, showArrow);

            D3D11_MAPPED_SUBRESOURCE mapped{};
            if (SUCCEEDED(context_->Map(frameCB_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
                std::memcpy(mapped.pData, &cb, sizeof(cb));
                context_->Unmap(frameCB_.Get(), 0);
            }

            ID3D11Buffer* cbs[] = { frameCB_.Get() };
            context_->VSSetShader(vs_.Get(), nullptr, 0);
            context_->VSSetConstantBuffers(0, 1, cbs);
            context_->PSSetShader(ps_.Get(), nullptr, 0);
            context_->PSSetConstantBuffers(0, 1, cbs);

            float blendFactor[4] = { 0, 0, 0, 0 };
            context_->OMSetBlendState(blendState_.Get(), blendFactor, 0xFFFFFFFF);
            context_->RSSetState(rastState_.Get());
            context_->IASetInputLayout(nullptr);
            context_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
            context_->DrawInstanced(4, InstanceCount(snap), 0, 0);
        }

        // 3. Present clean full frame via FLIP_DISCARD (non-blocking)
        HRESULT hr = m.swapChain->Present(0, DXGI_PRESENT_DO_NOT_WAIT);
        if (hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET) {
            deviceLost_ = true;
            return false;
        }
        if (SUCCEEDED(hr)) {
            m.hasDrawnContent = overlaps;
            anyPresented = true;
        } else if (hr == DXGI_ERROR_WAS_STILL_DRAWING) {
            m.hasDrawnContent = true;
            anySkippedForBackpressure = true;
        }
    }

    if (anyPresented && dcompDevice_) {
        HRESULT hr = dcompDevice_->Commit();
        if (hr == DXGI_ERROR_DEVICE_REMOVED) {
            deviceLost_ = true;
            return false;
        }
    }
    return !anySkippedForBackpressure;
}

float D3DRenderer::GetDpiScaleAt(POINT pt) const {
    for (const auto& m : monitors_) {
        if (PtInRect(&m.bounds, pt)) {
            return m.dpiScale;
        }
    }
    return monitors_.empty() ? 1.0f : monitors_[0].dpiScale;
}

float D3DRenderer::GetRefreshHzAt(POINT pt) const {
    for (const auto& m : monitors_) {
        if (PtInRect(&m.bounds, pt)) {
            return m.refreshHz;
        }
    }
    return monitors_.empty() ? 60.0f : monitors_[0].refreshHz;
}

std::vector<HWND> D3DRenderer::GetOverlayWindows() const {
    std::vector<HWND> out;
    out.reserve(monitors_.size());
    for (const auto& m : monitors_) {
        if (m.hwnd) out.push_back(m.hwnd);
    }
    return out;
}

bool D3DRenderer::RenderVerificationSheet(const std::wstring& outPngPath, const AppConfig& baseCfg) {
    if (!device_ || !context_) return false;

    const UINT cellW = 320;
    const UINT cellH = 220;
    const UINT cols = 4;
    const UINT rows = 5;
    const UINT totalW = cellW * cols;
    const UINT totalH = cellH * rows;

    D3D11_TEXTURE2D_DESC td{};
    td.Width = totalW;
    td.Height = totalH;
    td.MipLevels = 1;
    td.ArraySize = 1;
    td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = D3D11_BIND_RENDER_TARGET;

    ComPtr<ID3D11Texture2D> rtTex;
    if (FAILED(device_->CreateTexture2D(&td, nullptr, &rtTex))) return false;
    ComPtr<ID3D11RenderTargetView> rtv;
    if (FAILED(device_->CreateRenderTargetView(rtTex.Get(), nullptr, &rtv))) return false;

    D3D11_TEXTURE2D_DESC stageDesc = td;
    stageDesc.Usage = D3D11_USAGE_STAGING;
    stageDesc.BindFlags = 0;
    stageDesc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ComPtr<ID3D11Texture2D> staging;
    if (FAILED(device_->CreateTexture2D(&stageDesc, nullptr, &staging))) return false;

    const float clearZero[4] = { 0, 0, 0, 0 };
    ID3D11RenderTargetView* rtvs[] = { rtv.Get() };
    context_->OMSetRenderTargets(1, rtvs, nullptr);
    context_->ClearRenderTargetView(rtv.Get(), clearZero);

    D3D11_VIEWPORT vp{ 0.0f, 0.0f, static_cast<float>(totalW), static_cast<float>(totalH), 0.0f, 1.0f };
    context_->RSSetViewports(1, &vp);
    D3D11_RECT scAll{ 0, 0, static_cast<LONG>(totalW), static_cast<LONG>(totalH) };
    context_->RSSetScissorRects(1, &scAll);

    struct RowSpec {
        ThemePreset preset;
        CursorStyle cStyle;
        TrailStyle tStyle;
        uint8_t bgR, bgG, bgB;
        const char* customColor;
        const char* customAccent;
    };
    const RowSpec rowSpecs[rows] = {
        { ThemePreset::Mist,     CursorStyle::Skydive, TrailStyle::Comet, 17,  18,  21,  "#DCE4F0", "#7EC8FF" },
        { ThemePreset::Skydive,  CursorStyle::Classic, TrailStyle::Neon,  16,  20,  28,  "#DCE4F0", "#7EC8FF" },
        { ThemePreset::Custom,   CursorStyle::Osu,     TrailStyle::Beads, 18,  15,  26,  "#FFE8F5", "#FF66B2" },
        { ThemePreset::Obsidian, CursorStyle::Dot,     TrailStyle::Comet, 246, 248, 251, "#DCE4F0", "#7EC8FF" },
        { ThemePreset::Skydive,  CursorStyle::Skydive, TrailStyle::Fluid, 14,  15,  24,  "#DCE4F0", "#7EC8FF" }
    };

    const float morphStages[cols] = { 0.0f, 0.35f, 0.72f, 1.0f };
    const float dpi = 1.5f;

    for (UINT r = 0; r < rows; ++r) {
        AppConfig cfg = baseCfg;
        cfg.preset = rowSpecs[r].preset;
        cfg.cursorStyle = rowSpecs[r].cStyle;
        cfg.trailStyle = rowSpecs[r].tStyle;
        cfg.customColorHex = rowSpecs[r].customColor;
        cfg.customAccentHex = rowSpecs[r].customAccent;

        for (UINT c = 0; c < cols; ++c) {
            float m = morphStages[c];
            float cx = static_cast<float>(c * cellW) + 215.0f;
            float cy = static_cast<float>(r * cellH) + 88.0f;

            MotionSnapshot snap{};
            snap.dpiScale = dpi;
            snap.timeSec = 1.85f;
            snap.speedDip = m * (2.0f * cfg.morphFullSpeed - cfg.morphStartSpeed);
            snap.headX = cx;
            snap.headY = cy;
            snap.morph = m;
            snap.clickScale = 1.0f;
            snap.masterOpacity = 1.0f;
            snap.curveSpin = (r == 0 && c == 1) ? 0.85f : ((r == 1 && c == 1) ? -0.85f : 0.0f);

            const float travelAngle = -0.35f;
            float orientBlend = std::clamp((m - 0.14f) / 0.42f, 0.0f, 1.0f);
            orientBlend = orientBlend * orientBlend * (3.0f - 2.0f * orientBlend);
            float delta = travelAngle - MotionEngine::kRestAngleRad;
            while (delta > 3.14159265f) delta -= 6.2831853f;
            while (delta < -3.14159265f) delta += 6.2831853f;
            snap.arrowAngle = MotionEngine::kRestAngleRad + delta * orientBlend;
            snap.slash = (c == 3) ? 1.0f : (c == 2 ? 0.42f : 0.0f);

            if (m > 0.05f) {
                const float trailLen = (c == 1) ? 75.0f : (c == 2 ? 150.0f : 210.0f);
                const float headR = (cfg.trailWidth * 0.5f) * dpi;
                const int N = (cfg.trailStyle == TrailStyle::Beads) ? 14 : 64;
                for (int i = 0; i < N; ++i) {
                    float frac = static_cast<float>(i) / static_cast<float>(N - 1);
                    float u = 1.0f - frac;
                    float dist = frac * trailLen;
                    float curveAngle = travelAngle + 3.14159265f - frac * 0.42f;
                    float px = cx + std::cos(curveAngle) * dist;
                    float py = cy + std::sin(curveAngle) * dist * 0.92f + frac * frac * 22.0f;
                    float rad = (i == 0) ? headR : headR * std::pow(u, 1.18f);
                    float vis = std::clamp(m * 1.4f, 0.0f, 1.0f);
                    float alp = (i == 0) ? vis : vis * std::pow(u, 1.25f);
                    snap.trail.push_back({ px, py, rad, alp });
                }
                // Replay the preview spline through the live emitter at high speed.
                if (c == cols - 1 && cfg.sparkParticles) {
                    MotionEngine emitter;
                    emitter.Reset(snap.trail.back().x, snap.trail.back().y, 0.0, dpi);
                    double t = 0.0;
                    for (int j = N - 2; j >= 0; --j) {
                        const auto& point = snap.trail[j];
                        t += 0.090 / (N - 1);
                        emitter.PushSample(point.x, point.y, t);
                        snap.sparks = emitter.Step(t, dpi, cfg, true).sparks;
                    }
                }
            }

            snap.minX = static_cast<float>(c * cellW + 4);
            snap.minY = static_cast<float>(r * cellH + 4);
            snap.maxX = static_cast<float>((c + 1) * cellW - 4);
            snap.maxY = static_cast<float>((r + 1) * cellH - 4);
            snap.trailMinX = snap.minX; snap.trailMinY = snap.minY;
            snap.trailMaxX = snap.maxX; snap.trailMaxY = snap.maxY;

            FrameCBData cb{};
            FillConstantBuffer(
                cb, 0.0f, 0.0f,
                static_cast<float>(totalW), static_cast<float>(totalH),
                snap, cfg, true);

            D3D11_MAPPED_SUBRESOURCE mapped{};
            if (SUCCEEDED(context_->Map(frameCB_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
                std::memcpy(mapped.pData, &cb, sizeof(cb));
                context_->Unmap(frameCB_.Get(), 0);
            }

            ID3D11Buffer* cbs[] = { frameCB_.Get() };
            context_->VSSetShader(vs_.Get(), nullptr, 0);
            context_->VSSetConstantBuffers(0, 1, cbs);
            context_->PSSetShader(ps_.Get(), nullptr, 0);
            context_->PSSetConstantBuffers(0, 1, cbs);
            float blendFactor[4] = { 0, 0, 0, 0 };
            context_->OMSetBlendState(blendState_.Get(), blendFactor, 0xFFFFFFFF);
            context_->RSSetState(rastState_.Get());
            context_->IASetInputLayout(nullptr);
            context_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
            context_->DrawInstanced(4, InstanceCount(snap), 0, 0);
        }
    }

    context_->CopyResource(staging.Get(), rtTex.Get());

    D3D11_MAPPED_SUBRESOURCE readMap{};
    if (FAILED(context_->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &readMap))) return false;

    std::vector<uint8_t> finalImg(totalW * totalH * 4, 255);
    const uint8_t* srcBytes = static_cast<const uint8_t*>(readMap.pData);

    for (UINT y = 0; y < totalH; ++y) {
        UINT r = std::min(y / cellH, rows - 1);
        const uint8_t* rowSrc = srcBytes + y * readMap.RowPitch;
        for (UINT x = 0; x < totalW; ++x) {
            bool border = (x % cellW == 0) || (y % cellH == 0);
            float bgB = border ? 75.0f : static_cast<float>(rowSpecs[r].bgB);
            float bgG = border ? 80.0f : static_cast<float>(rowSpecs[r].bgG);
            float bgR = border ? 90.0f : static_cast<float>(rowSpecs[r].bgR);

            float sB = static_cast<float>(rowSrc[x * 4 + 0]);
            float sG = static_cast<float>(rowSrc[x * 4 + 1]);
            float sR = static_cast<float>(rowSrc[x * 4 + 2]);
            float sA = static_cast<float>(rowSrc[x * 4 + 3]) / 255.0f;

            size_t idx = (y * totalW + x) * 4;
            finalImg[idx + 0] = static_cast<uint8_t>(std::clamp(sB + bgB * (1.0f - sA), 0.0f, 255.0f));
            finalImg[idx + 1] = static_cast<uint8_t>(std::clamp(sG + bgG * (1.0f - sA), 0.0f, 255.0f));
            finalImg[idx + 2] = static_cast<uint8_t>(std::clamp(sR + bgR * (1.0f - sA), 0.0f, 255.0f));
            finalImg[idx + 3] = 255;
        }
    }

    context_->Unmap(staging.Get(), 0);
    return SaveBGRA32ToPng(outPngPath, totalW, totalH, finalImg);
}

bool D3DRenderer::RenderShapesShowcase(const std::wstring& outPngPath, const AppConfig& baseCfg) {
    if (!device_ || !context_) return false;

    // Two rows of system shapes, row 3 for I-Beam folding, row 4 for browser grab transition.
    const UINT cellW = 240;
    const UINT cellH = 220;
    const UINT cols = 6;
    const UINT rows = 4;
    const UINT totalW = cellW * cols;
    const UINT totalH = cellH * rows;

    D3D11_TEXTURE2D_DESC td{};
    td.Width = totalW;
    td.Height = totalH;
    td.MipLevels = 1;
    td.ArraySize = 1;
    td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = D3D11_BIND_RENDER_TARGET;

    ComPtr<ID3D11Texture2D> rtTex;
    if (FAILED(device_->CreateTexture2D(&td, nullptr, &rtTex))) return false;
    ComPtr<ID3D11RenderTargetView> rtv;
    if (FAILED(device_->CreateRenderTargetView(rtTex.Get(), nullptr, &rtv))) return false;

    D3D11_TEXTURE2D_DESC stageDesc = td;
    stageDesc.Usage = D3D11_USAGE_STAGING;
    stageDesc.BindFlags = 0;
    stageDesc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ComPtr<ID3D11Texture2D> staging;
    if (FAILED(device_->CreateTexture2D(&stageDesc, nullptr, &staging))) return false;

    const float clearZero[4] = { 0, 0, 0, 0 };
    ID3D11RenderTargetView* rtvs[] = { rtv.Get() };
    context_->OMSetRenderTargets(1, rtvs, nullptr);
    context_->ClearRenderTargetView(rtv.Get(), clearZero);

    D3D11_VIEWPORT vp{ 0.0f, 0.0f, static_cast<float>(totalW), static_cast<float>(totalH), 0.0f, 1.0f };
    context_->RSSetViewports(1, &vp);
    D3D11_RECT scAll{ 0, 0, static_cast<LONG>(totalW), static_cast<LONG>(totalH) };
    context_->RSSetScissorRects(1, &scAll);

    AppConfig cfg = baseCfg;
    cfg.preset = ThemePreset::Skydive;
    cfg.cursorStyle = CursorStyle::Skydive;
    cfg.arrowSize = 26.0f;

    struct CellSpec { int prevS; int currS; float blend; };
    const CellSpec cells[12] = {
        { 0, 0, 1.0f }, { 1, 1, 1.0f }, { 2, 2, 1.0f }, { 3, 3, 1.0f }, { 4, 4, 1.0f }, { 5, 5, 1.0f },
        { 6, 6, 1.0f }, { 7, 7, 1.0f }, { 8, 8, 1.0f }, { 9, 9, 1.0f }, { 10, 10, 1.0f }, { 0, 1, 0.50f }
    };

    for (UINT idx = 0; idx < rows * cols; ++idx) {
        UINT r = idx / cols;
        UINT c = idx % cols;
        float cx = static_cast<float>(c * cellW + cellW / 2);
        float cy = static_cast<float>(r * cellH + cellH / 2);

        MotionSnapshot snap{};
        snap.dpiScale = 2.6f;
        snap.timeSec = 1.25f;
        snap.headX = cx;
        snap.headY = cy;
        snap.morph = 0.0f;
        snap.arrowAngle = MotionEngine::kRestAngleRad;
        snap.clickScale = 1.0f;
        snap.masterOpacity = 1.0f;
        if (r == 2) {
            snap.prevShape = snap.currShape = static_cast<int>(CursorShape::IBeam);
            snap.morph = static_cast<float>(c) / (cols - 1);
        } else if (r == 3) {
            snap.prevShape = static_cast<int>(CursorShape::Grab);
            snap.currShape = static_cast<int>(CursorShape::Grabbing);
            snap.shapeBlend = static_cast<float>(c) / (cols - 1);
        } else {
            snap.prevShape = cells[idx].prevS;
            snap.currShape = cells[idx].currS;
            snap.shapeBlend = cells[idx].blend;
        }
        snap.minX = static_cast<float>(c * cellW + 4);
        snap.minY = static_cast<float>(r * cellH + 4);
        snap.maxX = static_cast<float>((c + 1) * cellW - 4);
        snap.maxY = static_cast<float>((r + 1) * cellH - 4);

        FrameCBData cb{};
        FillConstantBuffer(
            cb, 0.0f, 0.0f,
            static_cast<float>(totalW), static_cast<float>(totalH),
            snap, cfg, true);

        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (SUCCEEDED(context_->Map(frameCB_.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
            std::memcpy(mapped.pData, &cb, sizeof(cb));
            context_->Unmap(frameCB_.Get(), 0);
        }

        ID3D11Buffer* cbs[] = { frameCB_.Get() };
        context_->VSSetShader(vs_.Get(), nullptr, 0);
        context_->VSSetConstantBuffers(0, 1, cbs);
        context_->PSSetShader(ps_.Get(), nullptr, 0);
        context_->PSSetConstantBuffers(0, 1, cbs);
        float blendFactor[4] = { 0, 0, 0, 0 };
        context_->OMSetBlendState(blendState_.Get(), blendFactor, 0xFFFFFFFF);
        context_->RSSetState(rastState_.Get());
        context_->IASetInputLayout(nullptr);
        context_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
        context_->Draw(4, 0);
    }

    context_->CopyResource(staging.Get(), rtTex.Get());

    D3D11_MAPPED_SUBRESOURCE readMap{};
    if (FAILED(context_->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &readMap))) return false;

    std::vector<uint8_t> finalImg(totalW * totalH * 4, 255);
    const uint8_t* srcBytes = static_cast<const uint8_t*>(readMap.pData);

    for (UINT y = 0; y < totalH; ++y) {
        const uint8_t* rowSrc = srcBytes + y * readMap.RowPitch;
        for (UINT x = 0; x < totalW; ++x) {
            bool border = (x % cellW == 0) || (y % cellH == 0);
            float bgB = border ? 55.0f : 22.0f;
            float bgG = border ? 45.0f : 18.0f;
            float bgR = border ? 40.0f : 14.0f;

            float sB = static_cast<float>(rowSrc[x * 4 + 0]);
            float sG = static_cast<float>(rowSrc[x * 4 + 1]);
            float sR = static_cast<float>(rowSrc[x * 4 + 2]);
            float sA = static_cast<float>(rowSrc[x * 4 + 3]) / 255.0f;

            size_t idx = (y * totalW + x) * 4;
            finalImg[idx + 0] = static_cast<uint8_t>(std::clamp(sB + bgB * (1.0f - sA), 0.0f, 255.0f));
            finalImg[idx + 1] = static_cast<uint8_t>(std::clamp(sG + bgG * (1.0f - sA), 0.0f, 255.0f));
            finalImg[idx + 2] = static_cast<uint8_t>(std::clamp(sR + bgR * (1.0f - sA), 0.0f, 255.0f));
            finalImg[idx + 3] = 255;
        }
    }

    context_->Unmap(staging.Get(), 0);
    return SaveBGRA32ToPng(outPngPath, totalW, totalH, finalImg);
}

} // namespace fc
