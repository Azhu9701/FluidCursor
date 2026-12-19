#pragma once

#include "config.h"
#include "motion_engine.h"

#include <Windows.h>
#include <d3d11.h>
#include <dxgi1_3.h>
#include <dcomp.h>
#include <wrl/client.h>

#include <string>
#include <vector>

namespace fc {

struct MonitorOverlay {
    HMONITOR hMonitor = nullptr;
    RECT bounds{};           // Physical virtual screen coordinates
    float dpiScale = 1.0f;
    HWND hwnd = nullptr;

    Microsoft::WRL::ComPtr<IDXGISwapChain1> swapChain;
    Microsoft::WRL::ComPtr<ID3D11RenderTargetView> rtv;
    Microsoft::WRL::ComPtr<IDCompositionTarget> dcompTarget;
    Microsoft::WRL::ComPtr<IDCompositionVisual> dcompVisual;
    Microsoft::WRL::ComPtr<IDXGIOutput> dxgiOutput;

    bool hasDrawnContent = false;
};

class D3DRenderer {
public:
    D3DRenderer();
    ~D3DRenderer();

    bool Initialize(HINSTANCE hInstance);
    void Shutdown();

    // Recreate per-monitor overlays when displays change or device is lost
    bool RebuildMonitors();
    bool HandleDeviceLostIfNeeded();

    // Render one frame across all monitors that overlap the active motion bounds
    void RenderFrame(
        const MotionSnapshot& snap,
        const AppConfig& cfg,
        bool showArrow,
        bool visible);

    // Synchronize to the refresh rate of the monitor currently containing (x, y)
    void WaitForVBlankAt(POINT pt);

    // Get DPI scale of monitor containing point
    float GetDpiScaleAt(POINT pt) const;

    // Retrieve all overlay HWNDs (for Z-order occlusion checks)
    std::vector<HWND> GetOverlayWindows() const;

    // Ensure overlays remain topmost when appropriate
    void RefreshTopmost();

    // Offline GPU verification: renders multi-stage velocity morph & multi-shape showcase PNGs
    bool RenderVerificationSheet(const std::wstring& outPngPath, const AppConfig& cfg);
    bool RenderShapesShowcase(const std::wstring& outPngPath, const AppConfig& cfg);

private:
    struct alignas(16) FrameCBData {
        float viewportOriginSize[4];
        float quadBounds[4];
        float headState[4];
        float geomParams[4];
        float clickState[4];
        float styleParams[4];
        float shapeState[4];

        float arrowFillColor[4];
        float arrowRimColor[4];
        float arrowShadowColor[4];
        float trailCoreColor[4];
        float trailEdgeColor[4];

        float trailNodes[MotionEngine::kMaxShaderTrailPoints][4];
    };

    bool CreateDeviceAndPipeline();
    void DestroyMonitors();
    bool CreateMonitorOverlay(HMONITOR hMon, const RECT& rect);
    void FillConstantBuffer(
        FrameCBData& cb,
        float originX,
        float originY,
        float width,
        float height,
        const MotionSnapshot& snap,
        const AppConfig& cfg,
        bool showArrow) const;

    static LRESULT CALLBACK OverlayWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);

    HINSTANCE hInstance_ = nullptr;
    ATOM overlayClassAtom_ = 0;

    Microsoft::WRL::ComPtr<IDXGIFactory2> dxgiFactory_;
    Microsoft::WRL::ComPtr<ID3D11Device> device_;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> context_;
    Microsoft::WRL::ComPtr<IDCompositionDevice> dcompDevice_;

    Microsoft::WRL::ComPtr<ID3D11VertexShader> vs_;
    Microsoft::WRL::ComPtr<ID3D11PixelShader> ps_;
    Microsoft::WRL::ComPtr<ID3D11Buffer> frameCB_;
    Microsoft::WRL::ComPtr<ID3D11BlendState> blendState_;
    Microsoft::WRL::ComPtr<ID3D11RasterizerState> rastState_;

    std::vector<MonitorOverlay> monitors_;
};

} // namespace fc
