#pragma once

#include "config.h"
#include <Windows.h>
#include <array>
#include <functional>
#include <vector>

namespace fc {

struct SettingsCallbacks {
    std::function<void(const AppConfig& cfg, bool saveToDisk)> onConfigChanged;
    std::function<void(bool enabled)> onEnabledChanged;
    std::function<void()> onResetDefaults;
    std::function<void()> onOpenConfigFile;
    std::function<void()> onRestoreCursors;
    std::function<void(bool enabled)> onAutoStartChanged;
    std::function<void()> onToggleUIAccess;
    std::function<void()> onCheckUpdates;
    std::function<void()> onSettingsClosed;
};

class SettingsUI {
public:
    SettingsUI();
    ~SettingsUI();

    void ShowOrFocus(
        HINSTANCE hInstance,
        HICON windowIcon,
        bool enabled,
        const AppConfig& cfg,
        bool autoStart,
        bool uiAccessActive,
        const SettingsCallbacks& callbacks);

    // Sync controls when config/enabled changes externally (hotkey, tray menu, config.json hot-reload)
    void SyncFromState(bool enabled, const AppConfig& cfg, bool autoStart, bool uiAccessActive);

    void Close();
    bool IsOpen() const { return hwnd_ != nullptr && IsWindow(hwnd_); }
    HWND Handle() const { return hwnd_; }

private:
    static LRESULT CALLBACK StaticWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    LRESULT WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);

    void CreateControls(HWND hwnd);
    void PopulateFromState();
    void ReadControlsAndNotify(bool saveToDisk);
    void UpdateSliderValueLabels();
    void InvalidatePreviewButtons();
    void PickColorForButton(int ctrlId);
    void DrawColorButton(const DRAWITEMSTRUCT* dis);
    void DrawPreviewTile(const DRAWITEMSTRUCT* dis);
    void AddTooltip(HWND ctrl, const wchar_t* text);

    int S(int dip) const;

    HINSTANCE hInstance_ = nullptr;
    HWND hwnd_ = nullptr;
    HWND tooltipHwnd_ = nullptr;
    UINT dpi_ = 96;
    ULONG_PTR gdiplusToken_ = 0;
    HFONT fontRegular_ = nullptr;
    HFONT fontBold_ = nullptr;
    HFONT fontTitle_ = nullptr;
    HBRUSH bgBrush_ = nullptr;

    SettingsCallbacks callbacks_{};
    AppConfig currentCfg_{};
    bool currentEnabled_ = true;
    bool currentAutoStart_ = false;
    bool currentUIAccess_ = false;
    bool suppressEvents_ = false;
    COLORREF customColorSlots_[16]{};

    // Control handles
    HWND chkEnabled_ = nullptr;

    // Owner-drawn graphical preview buttons (no dropdowns, no text labels!)
    static constexpr size_t kThemeCount = 6;
    static constexpr size_t kCursorStyleCount = 4;
    static constexpr size_t kTrailStyleCount = 5;
    std::array<HWND, kThemeCount> btnThemeTiles_{};
    std::array<HWND, kCursorStyleCount> btnCursorTiles_{};
    std::array<HWND, kTrailStyleCount> btnTrailTiles_{};

    struct EffectControl {
        HWND check;
        bool AppConfig::* flag;
    };
    std::vector<EffectControl> effects_;

    HWND btnColorMain_ = nullptr;
    HWND btnColorAccent_ = nullptr;
    HWND btnColorTrail_ = nullptr;

    struct SliderRow {
        HWND slider = nullptr;
        HWND valLabel = nullptr;
    };
    SliderRow sldArrowSize_{};
    SliderRow sldTrailWidth_{};
    SliderRow sldTrailDur_{};
    SliderRow sldTrailOpacity_{};
    SliderRow sldMorphSpeed_{};
    SliderRow sldMorphIn_{};
    SliderRow sldMorphOut_{};
    SliderRow sldAutoHide_{};
    SliderRow sldTrailNodes_{};

    HWND chkPhysicsBlur_ = nullptr;
    HWND chkShakeLocate_ = nullptr;
    HWND chkExcludeCapture_ = nullptr;
    HWND chkClickPulse_ = nullptr;
    HWND chkFullscreen_ = nullptr;
    HWND chkEnableHotkeys_ = nullptr;
    HWND chkAutoStart_ = nullptr;
    HWND chkHideTray_ = nullptr;
    HWND btnUIAccess_ = nullptr;
};

} // namespace fc
