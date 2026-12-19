#include "config.h"
#include "cursor_guard.h"
#include "motion_engine.h"
#include "d3d_renderer.h"
#include "tray_ui.h"

#include <Windows.h>
#include <shellapi.h>
#include <objbase.h>
#include <timeapi.h>

#include <atomic>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace {

using namespace fc;

struct PendingSample {
    float x;
    float y;
    double t;
};

struct PendingClick {
    bool down;
    float x;
    float y;
    double t;
};

class AppController {
public:
    AppController() {
        LARGE_INTEGER freq{};
        QueryPerformanceFrequency(&freq);
        qpcFreq_ = static_cast<double>(freq.QuadPart);
    }

    double NowSec() const {
        LARGE_INTEGER now{};
        QueryPerformanceCounter(&now);
        return static_cast<double>(now.QuadPart) / qpcFreq_;
    }

    std::wstring GetExeDirectory() const {
        wchar_t buf[MAX_PATH]{};
        GetModuleFileNameW(nullptr, buf, MAX_PATH);
        std::wstring path(buf);
        size_t pos = path.find_last_of(L"\\/");
        return (pos == std::wstring::npos) ? L"." : path.substr(0, pos);
    }

    int Run(HINSTANCE hInstance, const std::wstring& previewOutPath, const std::wstring& shapesOutPath) {
        hInstance_ = hInstance;
        std::wstring cfgPath = GetExeDirectory() + L"\\config.json";
        configMgr_ = std::make_unique<ConfigManager>(cfgPath);
        configMgr_->Load();

        // Offline GPU visual verification modes
        if (!previewOutPath.empty() || !shapesOutPath.empty()) {
            D3DRenderer renderer;
            if (!renderer.Initialize(hInstance)) return 2;
            bool ok = true;
            if (!previewOutPath.empty()) {
                ok = ok && renderer.RenderVerificationSheet(previewOutPath, configMgr_->Get());
            }
            if (!shapesOutPath.empty()) {
                ok = ok && renderer.RenderShapesShowcase(shapesOutPath, configMgr_->Get());
            }
            renderer.Shutdown();
            return ok ? 0 : 3;
        }

        // Single-instance check
        HANDLE mutex = CreateMutexW(nullptr, TRUE, L"Local\\FluidCursor_SingleInstance_Mutex");
        if (!mutex || GetLastError() == ERROR_ALREADY_EXISTS) {
            if (mutex) CloseHandle(mutex);
            return 0;
        }

        // Launch tiny zero-CPU guardian child process so even Task Manager "End Task"
        // (TerminateProcess) immediately restores Windows system cursors within 1ms!
        SpawnCursorGuardian();

        wakeEvent_ = CreateEventW(nullptr, FALSE, TRUE, nullptr);

        // Register hidden message window for Raw Input, Tray Icon, Hotkey & Display changes
        if (!CreateHostWindow()) {
            CloseHandle(wakeEvent_);
            CloseHandle(mutex);
            return 1;
        }

        if (!tray_.Initialize(hostHwnd_)) {
            DestroyWindow(hostHwnd_);
            CloseHandle(wakeEvent_);
            CloseHandle(mutex);
            return 1;
        }

        RegisterRawMouseInput();
        RegisterHotKey(hostHwnd_, HOTKEY_TOGGLE_ID, MOD_CONTROL | MOD_ALT | MOD_NOREPEAT, 'M');

        // Start dedicated D3D11 + DirectComposition render thread (decoupled from UI/menu pump)
        running_.store(true, std::memory_order_release);
        renderThread_ = std::thread(&AppController::RenderThreadMain, this);

        // Standard Win32 UI message loop
        MSG msg{};
        while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }

        // Graceful shutdown
        running_.store(false, std::memory_order_release);
        SetEvent(wakeEvent_);
        if (renderThread_.joinable()) {
            renderThread_.join();
        }

        UnregisterHotKey(hostHwnd_, HOTKEY_TOGGLE_ID);
        tray_.Shutdown();
        DestroyWindow(hostHwnd_);
        CloseHandle(wakeEvent_);
        CloseHandle(mutex);

        // Final guarantee: system cursors restored cleanly
        CursorGuard::EmergencyRestoreSystemCursors();
        return 0;
    }

private:
    void SpawnCursorGuardian() const {
        wchar_t exePath[MAX_PATH]{};
        if (GetModuleFileNameW(nullptr, exePath, MAX_PATH) == 0) return;
        DWORD selfPid = GetCurrentProcessId();
        std::wstring cmdLine = L"\"";
        cmdLine += exePath;
        cmdLine += L"\" --cursor-guardian ";
        cmdLine += std::to_wstring(selfPid);

        STARTUPINFOW si{};
        si.cb = sizeof(si);
        PROCESS_INFORMATION pi{};
        std::vector<wchar_t> cmdBuf(cmdLine.begin(), cmdLine.end());
        cmdBuf.push_back(L'\0');

        if (CreateProcessW(
                exePath,
                cmdBuf.data(),
                nullptr, nullptr, FALSE,
                CREATE_NO_WINDOW | BELOW_NORMAL_PRIORITY_CLASS,
                nullptr, nullptr, &si, &pi)) {
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
        }
    }

    bool CreateHostWindow() {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = StaticHostWndProc;
        wc.hInstance = hInstance_;
        wc.lpszClassName = L"FluidCursorHostWindowClass";
        RegisterClassExW(&wc);

        hostHwnd_ = CreateWindowExW(
            0,
            wc.lpszClassName,
            L"FluidCursorHost",
            WS_OVERLAPPEDWINDOW,
            0, 0, 0, 0,
            nullptr, nullptr, hInstance_, this);
        return hostHwnd_ != nullptr;
    }

    void RegisterRawMouseInput() {
        RAWINPUTDEVICE rid{};
        rid.usUsagePage = 0x01; // Generic desktop controls
        rid.usUsage = 0x02;     // Mouse
        rid.dwFlags = RIDEV_INPUTSINK;
        rid.hwndTarget = hostHwnd_;
        RegisterRawInputDevices(&rid, 1, sizeof(rid));
    }

    void PushMousePositionFromOS() {
        POINT pt{};
        if (!GetCursorPos(&pt)) return;
        double now = NowSec();
        {
            std::lock_guard<std::mutex> lk(inputMutex_);
            pendingSamples_.push_back({ static_cast<float>(pt.x), static_cast<float>(pt.y), now });
            if (pendingSamples_.size() > 256) {
                pendingSamples_.erase(pendingSamples_.begin(), pendingSamples_.begin() + 128);
            }
        }
        SetEvent(wakeEvent_);
    }

    void HandleRawInput(HRAWINPUT hRaw) {
        UINT size = 0;
        if (GetRawInputData(hRaw, RID_INPUT, nullptr, &size, sizeof(RAWINPUTHEADER)) != 0 || size == 0) {
            return;
        }
        if (size > rawBuf_.size()) rawBuf_.resize(size);
        if (GetRawInputData(hRaw, RID_INPUT, rawBuf_.data(), &size, sizeof(RAWINPUTHEADER)) != size) {
            return;
        }

        const auto* raw = reinterpret_cast<const RAWINPUT*>(rawBuf_.data());
        if (raw->header.dwType != RIM_TYPEMOUSE) return;

        const RAWMOUSE& m = raw->data.mouse;
        POINT pt{};
        if (!GetCursorPos(&pt)) return;
        double now = NowSec();

        bool wake = false;
        {
            std::lock_guard<std::mutex> lk(inputMutex_);
            if (m.lLastX != 0 || m.lLastY != 0) {
                pendingSamples_.push_back({ static_cast<float>(pt.x), static_cast<float>(pt.y), now });
                if (pendingSamples_.size() > 256) {
                    pendingSamples_.erase(pendingSamples_.begin(), pendingSamples_.begin() + 128);
                }
                wake = true;
            }
            if (m.usButtonFlags & (RI_MOUSE_LEFT_BUTTON_DOWN | RI_MOUSE_RIGHT_BUTTON_DOWN)) {
                pendingClicks_.push_back({ true, static_cast<float>(pt.x), static_cast<float>(pt.y), now });
                wake = true;
            }
            if (m.usButtonFlags & (RI_MOUSE_LEFT_BUTTON_UP | RI_MOUSE_RIGHT_BUTTON_UP)) {
                pendingClicks_.push_back({ false, static_cast<float>(pt.x), static_cast<float>(pt.y), now });
                wake = true;
            }
        }
        if (wake) {
            SetEvent(wakeEvent_);
        }
    }

    void HandleCommand(UINT cmd) {
        std::lock_guard<std::mutex> lk(configMutex_);
        switch (cmd) {
        case CMD_TOGGLE_ENABLE: {
            bool next = !userEnabled_.load(std::memory_order_acquire);
            userEnabled_.store(next, std::memory_order_release);
            tray_.UpdateTooltip(next, configMgr_->Get().preset);
            configDirty_.store(true, std::memory_order_release);
            SetEvent(wakeEvent_);
            break;
        }
        case CMD_PRESET_MIST:
            configMgr_->SetPreset(ThemePreset::Mist);
            tray_.UpdateTooltip(userEnabled_.load(), ThemePreset::Mist);
            configDirty_.store(true, std::memory_order_release);
            SetEvent(wakeEvent_);
            break;
        case CMD_PRESET_SKYDIVE:
            configMgr_->SetPreset(ThemePreset::Skydive);
            tray_.UpdateTooltip(userEnabled_.load(), ThemePreset::Skydive);
            configDirty_.store(true, std::memory_order_release);
            SetEvent(wakeEvent_);
            break;
        case CMD_PRESET_OBSIDIAN:
            configMgr_->SetPreset(ThemePreset::Obsidian);
            tray_.UpdateTooltip(userEnabled_.load(), ThemePreset::Obsidian);
            configDirty_.store(true, std::memory_order_release);
            SetEvent(wakeEvent_);
            break;
        case CMD_PRESET_PURE:
            configMgr_->SetPreset(ThemePreset::Pure);
            tray_.UpdateTooltip(userEnabled_.load(), ThemePreset::Pure);
            configDirty_.store(true, std::memory_order_release);
            SetEvent(wakeEvent_);
            break;
        case CMD_TOGGLE_HIDE_ARROW:
            configMgr_->Mutable().hideSystemArrow = !configMgr_->Get().hideSystemArrow;
            configMgr_->Save();
            configDirty_.store(true, std::memory_order_release);
            SetEvent(wakeEvent_);
            break;
        case CMD_TOGGLE_CLICK_PULSE:
            configMgr_->Mutable().clickPulse = !configMgr_->Get().clickPulse;
            configMgr_->Save();
            configDirty_.store(true, std::memory_order_release);
            SetEvent(wakeEvent_);
            break;
        case CMD_TOGGLE_FULLSCREEN:
            configMgr_->Mutable().pauseInFullscreen = !configMgr_->Get().pauseInFullscreen;
            configMgr_->Save();
            configDirty_.store(true, std::memory_order_release);
            SetEvent(wakeEvent_);
            break;
        case CMD_OPEN_CONFIG:
            configMgr_->Save();
            ShellExecuteW(nullptr, L"open", configMgr_->Path().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            break;
        case CMD_TOGGLE_AUTOSTART:
            TrayUI::SetAutoStartEnabled(!TrayUI::IsAutoStartEnabled());
            break;
        case CMD_RESTORE_CURSOR:
            CursorGuard::EmergencyRestoreSystemCursors();
            break;
        case CMD_EXIT:
            PostQuitMessage(0);
            break;
        default:
            break;
        }
    }

    static LRESULT CALLBACK StaticHostWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
        AppController* self = nullptr;
        if (msg == WM_NCCREATE) {
            auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
            self = static_cast<AppController*>(cs->lpCreateParams);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        } else {
            self = reinterpret_cast<AppController*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        }
        if (self) return self->HostWndProc(hwnd, msg, wParam, lParam);
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }

    LRESULT HostWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
        switch (msg) {
        case WM_INPUT:
            HandleRawInput(reinterpret_cast<HRAWINPUT>(lParam));
            return 0;

        case WM_HOTKEY:
            if (wParam == HOTKEY_TOGGLE_ID) {
                HandleCommand(CMD_TOGGLE_ENABLE);
            }
            return 0;

        case WM_TRAY_ICON:
            if (lParam == WM_RBUTTONUP || lParam == WM_CONTEXTMENU || lParam == WM_LBUTTONUP) {
                AppConfig cfgCopy;
                {
                    std::lock_guard<std::mutex> lk(configMutex_);
                    cfgCopy = configMgr_->Get();
                }
                tray_.ShowContextMenu(
                    hwnd,
                    userEnabled_.load(std::memory_order_acquire),
                    cfgCopy,
                    [this](bool open) {
                        menuOpen_.store(open, std::memory_order_release);
                        SetEvent(wakeEvent_);
                    });
            }
            return 0;

        case WM_COMMAND:
            HandleCommand(LOWORD(wParam));
            return 0;

        case WM_DISPLAYCHANGE:
        case WM_DPICHANGED:
            displayChanged_.store(true, std::memory_order_release);
            SetEvent(wakeEvent_);
            return 0;

        case WM_POWERBROADCAST:
            if (wParam == PBT_APMRESUMEAUTOMATIC || wParam == PBT_APMRESUMESUSPEND) {
                displayChanged_.store(true, std::memory_order_release);
                SetEvent(wakeEvent_);
            }
            return TRUE;

        case WM_QUERYENDSESSION:
        case WM_ENDSESSION:
            CursorGuard::EmergencyRestoreSystemCursors();
            if (msg == WM_ENDSESSION && wParam) {
                PostQuitMessage(0);
            }
            return TRUE;

        case WM_CLOSE:
            DestroyWindow(hwnd);
            return 0;

        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;

        default:
            return DefWindowProcW(hwnd, msg, wParam, lParam);
        }
    }

    void RenderThreadMain() {
        // Elevate render thread slightly for ultra-consistent high-refresh-rate pacing
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);
        timeBeginPeriod(1);

        D3DRenderer renderer;
        CursorGuard cursorGuard;
        MotionEngine motion;

        if (!renderer.Initialize(hInstance_)) {
            timeEndPeriod(1);
            return;
        }
        cursorGuard.Initialize();

        POINT initPt{};
        GetCursorPos(&initPt);
        motion.Reset(
            static_cast<float>(initPt.x),
            static_cast<float>(initPt.y),
            NowSec(),
            renderer.GetDpiScaleAt(initPt));

        AppConfig activeCfg{};
        {
            std::lock_guard<std::mutex> lk(configMutex_);
            activeCfg = configMgr_->Get();
        }

        CursorControlMode prevMode = CursorControlMode::Suspended;
        CursorShape prevShape = CursorShape::Arrow;
        POINT lastSeenPt = initPt;
        bool needFinalStaticFrame = true;
        ULONGLONG lastHotReloadCheckMs = GetTickCount64();
        ULONGLONG lastTopmostCheckMs = GetTickCount64();

        std::vector<PendingSample> localSamples;
        std::vector<PendingClick> localClicks;
        localSamples.reserve(64);
        localClicks.reserve(16);

        while (running_.load(std::memory_order_acquire)) {
            // Drain render-thread overlay window messages (non-blocking)
            MSG rmsg{};
            while (PeekMessageW(&rmsg, nullptr, 0, 0, PM_REMOVE)) {
                TranslateMessage(&rmsg);
                DispatchMessageW(&rmsg);
            }

            // Rebuild monitor overlays if resolution/monitors changed or resumed from sleep
            if (displayChanged_.exchange(false, std::memory_order_acq_rel)) {
                renderer.HandleDeviceLostIfNeeded();
                renderer.RebuildMonitors();
                needFinalStaticFrame = true;
            }

            // Periodic config.json hot-reload check (every 600ms)
            ULONGLONG tickMs = GetTickCount64();
            bool cfgWasDirty = configDirty_.exchange(false, std::memory_order_acq_rel);
            if (cfgWasDirty || (tickMs - lastHotReloadCheckMs >= 600)) {
                lastHotReloadCheckMs = tickMs;
                std::lock_guard<std::mutex> lk(configMutex_);
                bool reloaded = configMgr_->PollHotReload();
                if (reloaded) {
                    tray_.UpdateTooltip(userEnabled_.load(), configMgr_->Get().preset);
                }
                if (cfgWasDirty || reloaded) {
                    activeCfg = configMgr_->Get();
                    needFinalStaticFrame = true;
                }
            }

            // Pull queued Raw Input samples & clicks
            localSamples.clear();
            localClicks.clear();
            {
                std::lock_guard<std::mutex> lk(inputMutex_);
                localSamples.swap(pendingSamples_);
                localClicks.swap(pendingClicks_);
            }

            double nowSec = NowSec();
            POINT curPt{};
            GetCursorPos(&curPt);

            for (const auto& s : localSamples) {
                motion.PushSample(s.x, s.y, s.t);
            }
            if (curPt.x != lastSeenPt.x || curPt.y != lastSeenPt.y) {
                motion.PushSample(static_cast<float>(curPt.x), static_cast<float>(curPt.y), nowSec);
                lastSeenPt = curPt;
                needFinalStaticFrame = true;
            }
            for (const auto& c : localClicks) {
                motion.OnMouseButton(c.down, c.x, c.y, c.t);
                needFinalStaticFrame = true;
            }

            // Gently refresh topmost Z-order every ~1.5s while active so newly opened normal windows don't bury us
            if (!localSamples.empty() && (tickMs - lastTopmostCheckMs >= 1500)) {
                lastTopmostCheckMs = tickMs;
                renderer.RefreshTopmost();
            }

            const bool effectiveEnabled =
                userEnabled_.load(std::memory_order_acquire) &&
                !menuOpen_.load(std::memory_order_acquire);

            auto overlays = renderer.GetOverlayWindows();
            CursorGuardState guard = cursorGuard.Update(
                effectiveEnabled,
                activeCfg.hideSystemArrow,
                activeCfg.pauseInFullscreen,
                curPt,
                overlays);

            if (guard.mode != prevMode || guard.shape != prevShape) {
                prevMode = guard.mode;
                prevShape = guard.shape;
                needFinalStaticFrame = true;
                if (guard.mode == CursorControlMode::Suspended) {
                    motion.Reset(
                        static_cast<float>(curPt.x),
                        static_cast<float>(curPt.y),
                        nowSec,
                        renderer.GetDpiScaleAt(curPt),
                        guard.shape);
                }
            }

            bool visible = (guard.mode != CursorControlMode::Suspended);
            bool showCursorShape = (guard.mode == CursorControlMode::CustomCursorAndTrail);

            float dpiScale = renderer.GetDpiScaleAt(curPt);
            MotionSnapshot snap = motion.Step(nowSec, dpiScale, activeCfg, showCursorShape, guard.shape);

            if (!snap.isIdle || needFinalStaticFrame) {
                renderer.RenderFrame(snap, activeCfg, showCursorShape, visible);
                needFinalStaticFrame = false;

                if (!snap.isIdle && visible) {
                    // Sync cleanly to native refresh rate of the active monitor (e.g. 160Hz)
                    renderer.WaitForVBlankAt(curPt);
                }
            } else {
                // Zero-CPU / Zero-GPU idle sleep: wake instantly on any Raw Input mouse movement,
                // or check periodically (45ms) for hover cursor shape changes or window changes.
                WaitForSingleObject(wakeEvent_, 45);
            }
        }

        cursorGuard.Shutdown();
        renderer.Shutdown();
        timeEndPeriod(1);
    }

    HINSTANCE hInstance_ = nullptr;
    HWND hostHwnd_ = nullptr;
    HANDLE wakeEvent_ = nullptr;
    double qpcFreq_ = 1.0;

    std::unique_ptr<ConfigManager> configMgr_;
    TrayUI tray_;

    std::mutex configMutex_;
    std::mutex inputMutex_;
    std::vector<PendingSample> pendingSamples_;
    std::vector<PendingClick> pendingClicks_;
    std::vector<BYTE> rawBuf_;

    std::atomic<bool> running_{ false };
    std::atomic<bool> userEnabled_{ true };
    std::atomic<bool> menuOpen_{ false };
    std::atomic<bool> displayChanged_{ false };
    std::atomic<bool> configDirty_{ false };

    std::thread renderThread_;
};

LONG WINAPI CrashHandler(EXCEPTION_POINTERS*) {
    fc::CursorGuard::EmergencyRestoreSystemCursors();
    return EXCEPTION_CONTINUE_SEARCH;
}

} // namespace

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE, PWSTR, int) {
    // Enable Per-Monitor DPI Awareness V2 for native 4K sharpness & exact virtual desktop coordinates
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

    // Ensure system cursors are always restored on any unexpected crash or abnormal exit
    SetUnhandledExceptionFilter(CrashHandler);
    std::atexit(fc::CursorGuard::EmergencyRestoreSystemCursors);

    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);

    // Parse optional CLI flags:
    //   --cursor-guardian <parentPid> : ultra-light watchdog restoring cursors on parent exit/kill
    //   --render-preview <path.png>   : offline GPU velocity-morph verification render
    //   --render-shapes <path.png>    : offline GPU 9-shape & cross-morph showcase render
    std::wstring previewPath;
    std::wstring shapesPath;
    DWORD guardianParentPid = 0;
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (argv) {
        for (int i = 1; i + 1 < argc; ++i) {
            if (wcscmp(argv[i], L"--render-preview") == 0) {
                previewPath = argv[i + 1];
            } else if (wcscmp(argv[i], L"--render-shapes") == 0) {
                shapesPath = argv[i + 1];
            } else if (wcscmp(argv[i], L"--cursor-guardian") == 0) {
                guardianParentPid = static_cast<DWORD>(wcstoul(argv[i + 1], nullptr, 10));
            }
        }
        LocalFree(argv);
    }

    if (guardianParentPid != 0) {
        HANDLE hParent = OpenProcess(SYNCHRONIZE, FALSE, guardianParentPid);
        if (hParent) {
            WaitForSingleObject(hParent, INFINITE);
            CloseHandle(hParent);
        }
        fc::CursorGuard::EmergencyRestoreSystemCursors();
        CoUninitialize();
        return 0;
    }

    AppController app;
    int exitCode = app.Run(hInstance, previewPath, shapesPath);

    CoUninitialize();
    return exitCode;
}
