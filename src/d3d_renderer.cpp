#include "d3d_renderer.h"
#include "shaders.h"

#include <d3dcompiler.h>
#include <dwmapi.h>
#include <shellscalingapi.h>
#include <wincodec.h>
#include <algorithm>
#include <cmath>
#include <cstring>

using Microsoft::WRL::ComPtr;

namespace fc {

namespace {

constexpr wchar_t kOverlayClassName[] = L"FluidCursorOverlayClass";

float QueryMonitorDpiScale(HMONITOR hMon) {
    UINT dpiX = 96, dpiY = 96;
    if (SUCCEEDED(GetDpiForMonitor(hMon, MDT_EFFECTIVE_DPI, &dpiX, &dpiY)) && dpiX >= 72) {
        return static_cast<float>(dpiX) / 96.0f;
    }
    return 1.0f;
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

bool D3DRenderer::Initialize(HINSTANCE hInstance) {
    hInstance_ = hInstance;

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = OverlayWndProc;
    wc.hInstance = hInstance_;
    wc.lpszClassName = kOverlayClassName;
    overlayClassAtom_ = RegisterClassExW(&wc);
    if (!overlayClassAtom_ && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        return false;
    }

    if (!CreateDeviceAndPipeline()) {
        return false;
    }

    return RebuildMonitors();
}

void D3DRenderer::Shutdown() {
    DestroyMonitors();
    rastState_.Reset();
    blendState_.Reset();
    frameCB_.Reset();
    ps_.Reset();
    vs_.Reset();
    dcompDevice_.Reset();
    context_.Reset();
    device_.Reset();
    dxgiFactory_.Reset();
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
        // Fallback to WARP software adapter if needed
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

    ComPtr<IDXGIDevice> dxgiDevice;
    hr = device_.As(&dxgiDevice);
    if (FAILED(hr)) return false;

    hr = DCompositionCreateDevice(dxgiDevice.Get(), IID_PPV_ARGS(&dcompDevice_));
    if (FAILED(hr)) return false;

    // Compile embedded HLSL shaders
    ComPtr<ID3DBlob> vsBlob, psBlob, errBlob;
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
        &vsBlob,
        &errBlob);
    if (FAILED(hr)) {
        if (errBlob) {
            OutputDebugStringA(static_cast<const char*>(errBlob->GetBufferPointer()));
        }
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
        &psBlob,
        &errBlob);
    if (FAILED(hr)) {
        if (errBlob) {
            OutputDebugStringA(static_cast<const char*>(errBlob->GetBufferPointer()));
        }
        return false;
    }

    hr = device_->CreateVertexShader(vsBlob->GetBufferPointer(), vsBlob->GetBufferSize(), nullptr, &vs_);
    if (FAILED(hr)) return false;

    hr = device_->CreatePixelShader(psBlob->GetBufferPointer(), psBlob->GetBufferSize(), nullptr, &ps_);
    if (FAILED(hr)) return false;

    // Constant buffer
    D3D11_BUFFER_DESC cbDesc{};
    cbDesc.ByteWidth = sizeof(FrameCBData);
    cbDesc.Usage = D3D11_USAGE_DYNAMIC;
    cbDesc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    cbDesc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    hr = device_->CreateBuffer(&cbDesc, nullptr, &frameCB_);
    if (FAILED(hr)) return false;

    // Premultiplied alpha overwrite blend (single unified SDF quad writes exact premul RGBA)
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
    hr = device_->CreateRasterizerState(&rd, &rastState_);
    if (FAILED(hr)) return false;

    return true;
}

void D3DRenderer::DestroyMonitors() {
    for (auto& m : monitors_) {
        if (m.dcompVisual) m.dcompVisual->SetContent(nullptr);
        if (m.dcompTarget) m.dcompTarget->SetRoot(nullptr);
        m.dcompVisual.Reset();
        m.dcompTarget.Reset();
        m.rtv.Reset();
        m.swapChain.Reset();
        m.dxgiOutput.Reset();
        if (m.hwnd) {
            DestroyWindow(m.hwnd);
            m.hwnd = nullptr;
        }
    }
    monitors_.clear();
    if (dcompDevice_) {
        dcompDevice_->Commit();
    }
}

bool D3DRenderer::CreateMonitorOverlay(HMONITOR hMon, const RECT& rect) {
    const int width = rect.right - rect.left;
    const int height = rect.bottom - rect.top;
    if (width <= 0 || height <= 0) return false;

    MonitorOverlay ov{};
    ov.hMonitor = hMon;
    ov.bounds = rect;
    ov.dpiScale = QueryMonitorDpiScale(hMon);

    // WS_EX_NOREDIRECTIONBITMAP: zero-copy GPU DirectComposition surface without GDI redirection bitmap
    // WS_EX_LAYERED | WS_EX_TRANSPARENT: REQUIRED pair on Windows 10/11 for cross-process click & wheel pass-through
    DWORD exStyle = WS_EX_NOREDIRECTIONBITMAP |
                    WS_EX_LAYERED |
                    WS_EX_TRANSPARENT |
                    WS_EX_TOPMOST |
                    WS_EX_TOOLWINDOW |
                    WS_EX_NOACTIVATE;

    ov.hwnd = CreateWindowExW(
        exStyle,
        kOverlayClassName,
        L"FluidCursorOverlay",
        WS_POPUP,
        rect.left, rect.top, width, height,
        nullptr, nullptr, hInstance_, nullptr);
    if (!ov.hwnd) return false;

    // Required whenever WS_EX_LAYERED is set so DWM composes the DirectComposition visual
    SetLayeredWindowAttributes(ov.hwnd, 0, 255, LWA_ALPHA);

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

    HRESULT hr = dxgiFactory_->CreateSwapChainForComposition(
        device_.Get(), &scDesc, nullptr, &ov.swapChain);
    if (FAILED(hr)) {
        DestroyWindow(ov.hwnd);
        return false;
    }

    ComPtr<ID3D11Texture2D> backBuffer;
    hr = ov.swapChain->GetBuffer(0, IID_PPV_ARGS(&backBuffer));
    if (FAILED(hr)) {
        DestroyWindow(ov.hwnd);
        return false;
    }
    hr = device_->CreateRenderTargetView(backBuffer.Get(), nullptr, &ov.rtv);
    if (FAILED(hr)) {
        DestroyWindow(ov.hwnd);
        return false;
    }

    hr = dcompDevice_->CreateTargetForHwnd(ov.hwnd, TRUE, &ov.dcompTarget);
    if (FAILED(hr)) {
        DestroyWindow(ov.hwnd);
        return false;
    }
    hr = dcompDevice_->CreateVisual(&ov.dcompVisual);
    if (FAILED(hr)) {
        DestroyWindow(ov.hwnd);
        return false;
    }
    hr = ov.dcompVisual->SetContent(ov.swapChain.Get());
    if (FAILED(hr)) {
        DestroyWindow(ov.hwnd);
        return false;
    }
    hr = ov.dcompTarget->SetRoot(ov.dcompVisual.Get());
    if (FAILED(hr)) {
        DestroyWindow(ov.hwnd);
        return false;
    }

    // Match IDXGIOutput for native per-monitor VBlank sync (e.g. 160Hz primary vs 60Hz secondary)
    ComPtr<IDXGIAdapter> adapter;
    for (UINT a = 0; dxgiFactory_->EnumAdapters(a, &adapter) != DXGI_ERROR_NOT_FOUND; ++a) {
        ComPtr<IDXGIOutput> output;
        for (UINT o = 0; adapter->EnumOutputs(o, &output) != DXGI_ERROR_NOT_FOUND; ++o) {
            DXGI_OUTPUT_DESC od{};
            if (SUCCEEDED(output->GetDesc(&od)) && od.Monitor == hMon) {
                ov.dxgiOutput = output;
                break;
            }
            output.Reset();
        }
        adapter.Reset();
        if (ov.dxgiOutput) break;
    }

    // Present initial clear frame before showing window to avoid any flicker
    const float clearColor[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
    context_->ClearRenderTargetView(ov.rtv.Get(), clearColor);
    ov.swapChain->Present(0, 0);
    dcompDevice_->Commit();

    ShowWindow(ov.hwnd, SW_SHOWNOACTIVATE);
    SetWindowPos(
        ov.hwnd, HWND_TOPMOST,
        rect.left, rect.top, width, height,
        SWP_NOACTIVATE | SWP_SHOWWINDOW);

    monitors_.push_back(std::move(ov));
    return true;
}

bool D3DRenderer::RebuildMonitors() {
    DestroyMonitors();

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

    bool anyOk = false;
    for (const auto& entry : found) {
        if (CreateMonitorOverlay(entry.hMon, entry.rect)) {
            anyOk = true;
        }
    }
    return anyOk;
}

bool D3DRenderer::HandleDeviceLostIfNeeded() {
    if (!device_) return false;
    HRESULT reason = device_->GetDeviceRemovedReason();
    if (reason == S_OK) return true;

    DestroyMonitors();
    rastState_.Reset();
    blendState_.Reset();
    frameCB_.Reset();
    ps_.Reset();
    vs_.Reset();
    dcompDevice_.Reset();
    context_.Reset();
    device_.Reset();
    dxgiFactory_.Reset();

    if (!CreateDeviceAndPipeline()) return false;
    return RebuildMonitors();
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

    cb.quadBounds[0] = std::clamp(snap.minX - originX, 0.0f, width);
    cb.quadBounds[1] = std::clamp(snap.minY - originY, 0.0f, height);
    cb.quadBounds[2] = std::clamp(snap.maxX - originX, 0.0f, width);
    cb.quadBounds[3] = std::clamp(snap.maxY - originY, 0.0f, height);

    cb.headState[0] = snap.headX - originX;
    cb.headState[1] = snap.headY - originY;
    cb.headState[2] = snap.morph;
    cb.headState[3] = snap.arrowAngle;

    cb.geomParams[0] = cfg.arrowSize * snap.dpiScale;
    cb.geomParams[1] = (cfg.trailWidth * 0.5f) * snap.dpiScale;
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
    cb.styleParams[3] = 0.0f;

    cb.shapeState[0] = static_cast<float>(snap.prevShape);
    cb.shapeState[1] = static_cast<float>(snap.currShape);
    cb.shapeState[2] = snap.shapeBlend;
    cb.shapeState[3] = 0.0f;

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

    for (size_t i = 0; i < nodeCount; ++i) {
        cb.trailNodes[i][0] = snap.trail[i].x - originX;
        cb.trailNodes[i][1] = snap.trail[i].y - originY;
        cb.trailNodes[i][2] = snap.trail[i].radius;
        cb.trailNodes[i][3] = snap.trail[i].alpha;
    }
}

void D3DRenderer::RenderFrame(
    const MotionSnapshot& snap,
    const AppConfig& cfg,
    bool showArrow,
    bool visible) {

    if (!device_ || !context_ || monitors_.empty()) return;

    const float clearColor[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
    bool anyPresented = false;

    const bool hasAnything = visible && (showArrow || !snap.trail.empty() || snap.clickPulse > 0.001f);

    for (auto& m : monitors_) {
        const float originX = static_cast<float>(m.bounds.left);
        const float originY = static_cast<float>(m.bounds.top);
        const float width = static_cast<float>(m.bounds.right - m.bounds.left);
        const float height = static_cast<float>(m.bounds.bottom - m.bounds.top);

        bool overlaps = hasAnything &&
            (snap.maxX > originX) && (snap.minX < originX + width) &&
            (snap.maxY > originY) && (snap.minY < originY + height);

        if (!overlaps) {
            // Only clear once if monitor previously had content; zero work when clean!
            if (m.hasDrawnContent) {
                context_->ClearRenderTargetView(m.rtv.Get(), clearColor);
                HRESULT hr = m.swapChain->Present(0, 0);
                if (hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET) {
                    HandleDeviceLostIfNeeded();
                    return;
                }
                m.hasDrawnContent = false;
                anyPresented = true;
            }
            continue;
        }

        // Bind render target and viewport
        ID3D11RenderTargetView* rtvs[] = { m.rtv.Get() };
        context_->OMSetRenderTargets(1, rtvs, nullptr);
        context_->ClearRenderTargetView(m.rtv.Get(), clearColor);

        D3D11_VIEWPORT vp{};
        vp.Width = width;
        vp.Height = height;
        vp.MinDepth = 0.0f;
        vp.MaxDepth = 1.0f;
        context_->RSSetViewports(1, &vp);

        FrameCBData cb{};
        FillConstantBuffer(cb, originX, originY, width, height, snap, cfg, showArrow);

        if (cb.quadBounds[2] > cb.quadBounds[0] + 0.5f &&
            cb.quadBounds[3] > cb.quadBounds[1] + 0.5f) {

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

        HRESULT hr = m.swapChain->Present(0, 0);
        if (hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET) {
            HandleDeviceLostIfNeeded();
            return;
        }
        m.hasDrawnContent = true;
        anyPresented = true;
    }

    if (anyPresented && dcompDevice_) {
        dcompDevice_->Commit();
    }
}

void D3DRenderer::WaitForVBlankAt(POINT pt) {
    for (const auto& m : monitors_) {
        if (PtInRect(&m.bounds, pt)) {
            if (m.dxgiOutput && SUCCEEDED(m.dxgiOutput->WaitForVBlank())) {
                return;
            }
            break;
        }
    }
    // Fallback to DWM composition sync
    if (FAILED(DwmFlush())) {
        Sleep(6);
    }
}

float D3DRenderer::GetDpiScaleAt(POINT pt) const {
    for (const auto& m : monitors_) {
        if (PtInRect(&m.bounds, pt)) {
            return m.dpiScale;
        }
    }
    return monitors_.empty() ? 1.0f : monitors_[0].dpiScale;
}

std::vector<HWND> D3DRenderer::GetOverlayWindows() const {
    std::vector<HWND> out;
    out.reserve(monitors_.size());
    for (const auto& m : monitors_) {
        if (m.hwnd) out.push_back(m.hwnd);
    }
    return out;
}

void D3DRenderer::RefreshTopmost() {
    for (const auto& m : monitors_) {
        if (m.hwnd) {
            SetWindowPos(
                m.hwnd, HWND_TOPMOST,
                0, 0, 0, 0,
                SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
        }
    }
}

bool D3DRenderer::RenderVerificationSheet(const std::wstring& outPngPath, const AppConfig& baseCfg) {
    if (!device_ || !context_) return false;

    // 4 morph stages (columns) x 4 background/theme rows:
    // Row 0: Mist on Dark (matching reference video RGB 17,18,21)
    // Row 1: Mist on Light (white window RGB 248,249,251)
    // Row 2: Skydive Ice-Blue on Dark
    // Row 3: Obsidian on Light
    const UINT cellW = 320;
    const UINT cellH = 220;
    const UINT cols = 4;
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

    // Background CPU buffer for crisp grid cells, then composite GPU premultiplied result over it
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

    D3D11_VIEWPORT vp{};
    vp.Width = static_cast<float>(totalW);
    vp.Height = static_cast<float>(totalH);
    vp.MaxDepth = 1.0f;
    context_->RSSetViewports(1, &vp);

    struct RowSpec {
        ThemePreset preset;
        uint8_t bgR, bgG, bgB;
    };
    const RowSpec rowSpecs[rows] = {
        { ThemePreset::Mist,     17,  18,  21  },
        { ThemePreset::Mist,     246, 248, 251 },
        { ThemePreset::Skydive,  16,  20,  28  },
        { ThemePreset::Obsidian, 246, 248, 251 }
    };

    const float morphStages[cols] = { 0.0f, 0.35f, 0.72f, 1.0f };
    const float dpi = 1.5f; // Verify at native 4K 150% DPI scale!

    for (UINT r = 0; r < rows; ++r) {
        AppConfig cfg = baseCfg;
        cfg.preset = rowSpecs[r].preset;

        for (UINT c = 0; c < cols; ++c) {
            float m = morphStages[c];
            float cx = static_cast<float>(c * cellW) + 215.0f;
            float cy = static_cast<float>(r * cellH) + 88.0f;

            MotionSnapshot snap{};
            snap.dpiScale = dpi;
            snap.headX = cx;
            snap.headY = cy;
            snap.morph = m;
            snap.clickScale = 1.0f;
            snap.clickPulse = (c == 0) ? 0.0f : 0.0f;

            // Sweep arc going upper-right (matching reference video smooth crescent curve!)
            const float travelAngle = -0.35f; // slight upward-right arc tangent
            float orientBlend = std::clamp((m - 0.02f) / 0.34f, 0.0f, 1.0f);
            orientBlend = orientBlend * orientBlend * (3.0f - 2.0f * orientBlend);
            // Shortest angle blend from -116 deg to travelAngle
            float delta = travelAngle - MotionEngine::kRestAngleRad;
            while (delta > 3.14159265f) delta -= 6.2831853f;
            while (delta < -3.14159265f) delta += 6.2831853f;
            snap.arrowAngle = MotionEngine::kRestAngleRad + delta * orientBlend;

            if (m > 0.05f) {
                const float trailLen = (c == 1) ? 75.0f : (c == 2 ? 150.0f : 210.0f);
                const float headR = (cfg.trailWidth * 0.5f) * dpi;
                const int N = 36;
                for (int i = 0; i < N; ++i) {
                    float frac = static_cast<float>(i) / static_cast<float>(N - 1);
                    float u = 1.0f - frac;
                    // Graceful crescent sweep behind head
                    float dist = frac * trailLen;
                    float curveAngle = travelAngle + 3.14159265f - frac * 0.42f;
                    float px = cx + std::cos(curveAngle) * dist;
                    float py = cy + std::sin(curveAngle) * dist * 0.92f + frac * frac * 22.0f;
                    float rad = (i == 0) ? headR : headR * std::pow(u, 1.18f);
                    float vis = std::clamp(m * 1.4f, 0.0f, 1.0f);
                    float alp = (i == 0) ? vis : vis * std::pow(u, 1.25f);
                    snap.trail.push_back({ px, py, rad, alp });
                }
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
            UINT c = std::min(x / cellW, cols - 1);
            bool border = (x % cellW == 0) || (y % cellH == 0);
            float bgB = border ? 75.0f : static_cast<float>(rowSpecs[r].bgB);
            float bgG = border ? 80.0f : static_cast<float>(rowSpecs[r].bgG);
            float bgR = border ? 90.0f : static_cast<float>(rowSpecs[r].bgR);
            (void)c;

            // Premultiplied BGRA from GPU over solid cell background
            float sB = static_cast<float>(rowSrc[x * 4 + 0]);
            float sG = static_cast<float>(rowSrc[x * 4 + 1]);
            float sR = static_cast<float>(rowSrc[x * 4 + 2]);
            float sA = static_cast<float>(rowSrc[x * 4 + 3]) / 255.0f;

            uint8_t outB = static_cast<uint8_t>(std::clamp(sB + bgB * (1.0f - sA), 0.0f, 255.0f));
            uint8_t outG = static_cast<uint8_t>(std::clamp(sG + bgG * (1.0f - sA), 0.0f, 255.0f));
            uint8_t outR = static_cast<uint8_t>(std::clamp(sR + bgR * (1.0f - sA), 0.0f, 255.0f));

            size_t idx = (y * totalW + x) * 4;
            finalImg[idx + 0] = outB;
            finalImg[idx + 1] = outG;
            finalImg[idx + 2] = outR;
            finalImg[idx + 3] = 255;
        }
    }

    context_->Unmap(staging.Get(), 0);
    return SaveBGRA32ToPng(outPngPath, totalW, totalH, finalImg);
}

bool D3DRenderer::RenderShapesShowcase(const std::wstring& outPngPath, const AppConfig& baseCfg) {
    if (!device_ || !context_) return false;

    // 5 columns x 4 rows showcase (3.0x enlarged crisp SDF inspection):
    // Row 0 (Dark Mist):    Arrow, Hand, IBeam, ResizeH, ResizeV
    // Row 1 (Light Mist):   ResizeNWSE, ResizeNESW, Cross, MoveAll, Hand (Skydive)
    // Row 2 (Dark Skydive): Arrow -> Hand smooth morph at t = 0.0, 0.25, 0.50, 0.75, 1.0
    // Row 3 (Dark Skydive): Arrow -> IBeam (0.0, 0.35, 0.70, 1.0) + ResizeH->ResizeNWSE (0.5)
    const UINT cellW = 240;
    const UINT cellH = 220;
    const UINT cols = 5;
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

    D3D11_VIEWPORT vp{ 0, 0, static_cast<float>(totalW), static_cast<float>(totalH), 0, 1 };
    context_->RSSetViewports(1, &vp);

    struct CellSpec {
        ThemePreset preset;
        uint8_t bgR, bgG, bgB;
        int prevShape, currShape;
        float blend;
    };

    const CellSpec grid[rows][cols] = {
        {
            { ThemePreset::Mist,    17, 18, 21, 0, 0, 1.0f }, // Arrow
            { ThemePreset::Mist,    17, 18, 21, 1, 1, 1.0f }, // Hand
            { ThemePreset::Mist,    17, 18, 21, 2, 2, 1.0f }, // IBeam
            { ThemePreset::Mist,    17, 18, 21, 3, 3, 1.0f }, // ResizeH
            { ThemePreset::Mist,    17, 18, 21, 4, 4, 1.0f }, // ResizeV
        },
        {
            { ThemePreset::Mist,     246, 248, 251, 5, 5, 1.0f }, // ResizeNWSE
            { ThemePreset::Mist,     246, 248, 251, 6, 6, 1.0f }, // ResizeNESW
            { ThemePreset::Mist,     246, 248, 251, 7, 7, 1.0f }, // Cross
            { ThemePreset::Mist,     246, 248, 251, 8, 8, 1.0f }, // MoveAll
            { ThemePreset::Obsidian, 246, 248, 251, 1, 1, 1.0f }, // Hand Obsidian on Light
        },
        {
            { ThemePreset::Skydive, 15, 20, 29, 0, 1, 0.00f }, // Arrow -> Hand 0%
            { ThemePreset::Skydive, 15, 20, 29, 0, 1, 0.25f }, // Arrow -> Hand 25%
            { ThemePreset::Skydive, 15, 20, 29, 0, 1, 0.50f }, // Arrow -> Hand 50%
            { ThemePreset::Skydive, 15, 20, 29, 0, 1, 0.75f }, // Arrow -> Hand 75%
            { ThemePreset::Skydive, 15, 20, 29, 0, 1, 1.00f }, // Arrow -> Hand 100%
        },
        {
            { ThemePreset::Skydive, 15, 20, 29, 0, 2, 0.00f }, // Arrow -> IBeam 0%
            { ThemePreset::Skydive, 15, 20, 29, 0, 2, 0.35f }, // Arrow -> IBeam 35%
            { ThemePreset::Skydive, 15, 20, 29, 0, 2, 0.70f }, // Arrow -> IBeam 70%
            { ThemePreset::Skydive, 15, 20, 29, 0, 2, 1.00f }, // Arrow -> IBeam 100%
            { ThemePreset::Skydive, 15, 20, 29, 3, 5, 0.50f }, // ResizeH -> ResizeNWSE 50% (22.5 deg)
        }
    };

    const float dpi = 3.2f; // Giant magnified SDF quality audit
    for (UINT r = 0; r < rows; ++r) {
        for (UINT c = 0; c < cols; ++c) {
            const auto& sp = grid[r][c];
            AppConfig cfg = baseCfg;
            cfg.preset = sp.preset;

            MotionSnapshot snap{};
            snap.dpiScale = dpi;
            snap.headX = static_cast<float>(c * cellW + cellW / 2);
            snap.headY = static_cast<float>(r * cellH + cellH / 2 - ((sp.currShape == 1 || sp.currShape == 0) ? 24 : 0));
            snap.morph = 0.0f;
            snap.arrowAngle = MotionEngine::kRestAngleRad;
            snap.clickScale = 1.0f;
            snap.prevShape = sp.prevShape;
            snap.currShape = sp.currShape;
            snap.shapeBlend = sp.blend;
            snap.minX = static_cast<float>(c * cellW + 4);
            snap.minY = static_cast<float>(r * cellH + 4);
            snap.maxX = static_cast<float>((c + 1) * cellW - 4);
            snap.maxY = static_cast<float>((r + 1) * cellH - 4);

            FrameCBData cb{};
            FillConstantBuffer(cb, 0, 0, static_cast<float>(totalW), static_cast<float>(totalH), snap, cfg, true);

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
            UINT c = std::min(x / cellW, cols - 1);
            bool border = (x % cellW == 0) || (y % cellH == 0);
            float bgB = border ? 75.0f : static_cast<float>(grid[r][c].bgB);
            float bgG = border ? 80.0f : static_cast<float>(grid[r][c].bgG);
            float bgR = border ? 90.0f : static_cast<float>(grid[r][c].bgR);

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
