#pragma once

#include "config.h"
#include "motion_engine.h"

#include <Windows.h>
#include <d3d11_1.h>
#include <dxgi1_3.h>
#include <dcomp.h>
#include <wrl/client.h>

#include <string>
#include <vector>

namespace fc {

// Overlay window descriptor created & owned strictly by the main UI message-pump thread
struct MonitorWindowDesc {
    HMONITOR hMonitor = nullptr;
    RECT bounds{};           // Physical virtual screen coordinates (inset 1px on auto-hide taskbar edge if active)
    float dpiScale = 1.0f;
    float refreshHz = 60.0f; // Native display refresh rate (e.g. 160Hz, 240Hz, 60Hz)
    HWND hwnd = nullptr;     // Owned by main UI thread (never created/destroyed on render thread)
};

struct MonitorOverlay {
    HMONITOR hMonitor = nullptr;
    RECT bounds{};
    float dpiScale = 1.0f;
    float refreshHz = 60.0f;
    HWND hwnd = nullptr;

    Microsoft::WRL::ComPtr<IDXGISwapChain1> swapChain;
    Microsoft::WRL::ComPtr<ID3D11RenderTargetView> rtv;
    Microsoft::WRL::ComPtr<IDCompositionTarget> dcompTarget;
    Microsoft::WRL::ComPtr<IDCompositionVisual> dcompVisual;
    HANDLE frameWaitable = nullptr;

    bool hasDrawnContent = false;
};

class D3DRenderer {
public:
    D3DRenderer();
    ~D3DRenderer();

    // --- Main-thread HWND lifecycle helpers (keeps overlay windows 100% responsive!) ---
    static bool RegisterOverlayClass(HINSTANCE hInstance);
    static std::vector<MonitorWindowDesc> CreateOverlayWindows(HINSTANCE hInstance, bool excludeFromCapture = false);
    static void ApplyCaptureExclusion(const std::vector<MonitorWindowDesc>& windows, bool excludeFromCapture);
    static void RefreshOverlayTopmost(const std::vector<MonitorWindowDesc>& windows);
    static void DestroyOverlayWindows(std::vector<MonitorWindowDesc>& windows);

    // --- Render-thread D3D11 + DirectComposition GPU lifecycle (owns ZERO HWNDs) ---
    bool InitializeDeviceOnly();
    void Shutdown();

    // Bind/unbind per-monitor swap chains & DirectComposition targets to main-thread HWNDs
    bool AttachMonitors(const std::vector<MonitorWindowDesc>& windows);
    void DetachMonitors();

    // Recover automatically if GPU device was removed/reset (e.g. driver TDR / display change)
    bool HandleDeviceLostIfNeeded(const std::vector<MonitorWindowDesc>& windows);
    bool NeedsDeviceReset() const { return deviceLost_; }

    // Render one frame across all monitors that overlap the active motion bounds.
    // Returns false if skipped due to low-end GPU backpressure (keeps latency strictly <= 1 frame!).
    bool RenderFrame(
        const MotionSnapshot& snap,
        const AppConfig& cfg,
        bool showArrow,
        bool visible,
        bool forceSubmit = false);

    // Query DPI scale and native refresh rate of the monitor containing point
    float GetDpiScaleAt(POINT pt) const;
    float GetRefreshHzAt(POINT pt) const;

    // Retrieve attached overlay HWNDs (for Z-order occlusion checks)
    std::vector<HWND> GetOverlayWindows() const;

    // Offline GPU verification: renders multi-stage velocity morph & multi-shape/style showcase PNGs
    bool RenderVerificationSheet(const std::wstring& outPngPath, const AppConfig& cfg);
    bool RenderShapesShowcase(const std::wstring& outPngPath, const AppConfig& cfg);

private:
    struct alignas(16) FrameCBData {
        float viewportOriginSize[4];
        float quadCorners01[4];
        float quadCorners23[4];
        float trailBounds[4];
        float headState[4];
        float geomParams[4];
        float clickState[4];
        float styleParams[4];
        float shapeState[4];
        float variantParams[4];
        float arrowFillColor[4];
        float arrowRimColor[4];
        float arrowShadowColor[4];
        float trailCoreColor[4];
        float trailEdgeColor[4];
        float slashParams[4];
        float trailNodes[MotionEngine::kMaxShaderTrailPoints][4];
        float sparkSegments[MotionEngine::kMaxSparks][4];
        float sparkStyles[MotionEngine::kMaxSparks][4];
    };

    static LRESULT CALLBACK OverlayWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);

    bool CreateDeviceAndPipeline();
    bool AttachMonitor(const MonitorWindowDesc& desc);
    void FillConstantBuffer(
        FrameCBData& cb,
        float originX,
        float originY,
        float width,
        float height,
        const MotionSnapshot& snap,
        const AppConfig& cfg,
        bool showArrow) const;

    Microsoft::WRL::ComPtr<IDXGIFactory2> dxgiFactory_;
    Microsoft::WRL::ComPtr<ID3D11Device> device_;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> context_;
    Microsoft::WRL::ComPtr<IDCompositionDevice> dcompDevice_;
    Microsoft::WRL::ComPtr<ID3DBlob> vsBlob_;
    Microsoft::WRL::ComPtr<ID3DBlob> psBlob_;
    Microsoft::WRL::ComPtr<ID3D11VertexShader> vs_;
    Microsoft::WRL::ComPtr<ID3D11PixelShader> ps_;
    Microsoft::WRL::ComPtr<ID3D11Buffer> frameCB_;
    Microsoft::WRL::ComPtr<ID3D11BlendState> blendState_;
    Microsoft::WRL::ComPtr<ID3D11RasterizerState> rastState_;

    std::vector<MonitorOverlay> monitors_;
    bool deviceLost_ = false;
};

} // namespace fc
