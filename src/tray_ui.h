#pragma once

#include "config.h"
#include <Windows.h>
#include <shellapi.h>
#include <functional>

namespace fc {

enum TrayCmd : UINT {
    CMD_TOGGLE_ENABLE      = 1001,
    CMD_PRESET_MIST        = 1010,
    CMD_PRESET_SKYDIVE     = 1011,
    CMD_PRESET_OBSIDIAN    = 1012,
    CMD_PRESET_PURE        = 1013,
    CMD_TOGGLE_HIDE_ARROW  = 1020,
    CMD_TOGGLE_CLICK_PULSE = 1021,
    CMD_TOGGLE_FULLSCREEN  = 1022,
    CMD_OPEN_CONFIG        = 1030,
    CMD_TOGGLE_AUTOSTART   = 1031,
    CMD_RESTORE_CURSOR     = 1040,
    CMD_EXIT               = 1099
};

constexpr UINT WM_TRAY_ICON = WM_APP + 101;
constexpr int HOTKEY_TOGGLE_ID = 1;

class TrayUI {
public:
    TrayUI();
    ~TrayUI();

    bool Initialize(HWND hostHwnd);
    void Shutdown();

    void UpdateTooltip(bool enabled, ThemePreset preset);
    void ShowContextMenu(
        HWND hostHwnd,
        bool enabled,
        const AppConfig& cfg,
        const std::function<void(bool)>& onMenuOpenState);

    static bool IsAutoStartEnabled();
    static bool SetAutoStartEnabled(bool enable);

private:
    HICON CreateDynamicTrayIcon();

    NOTIFYICONDATAW nid_{};
    HICON icon_ = nullptr;
    bool added_ = false;
};

} // namespace fc
