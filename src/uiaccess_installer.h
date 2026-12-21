#pragma once

#include <Windows.h>
#include <string>

namespace fc {

class UIAccessInstaller {
public:
    static bool IsProcessElevated();
    static bool IsInstalledInProgramFiles();

    // Relaunch self with UAC ("runas") to run --install-uiaccess or --uninstall-uiaccess
    static bool LaunchElevatedInstall(HWND parentHwnd);
    static bool LaunchElevatedUninstall(HWND parentHwnd);

    // Executed inside elevated --install-uiaccess / --uninstall-uiaccess worker process.
    // Embeds uiAccess="true" manifest directly via Win32 UpdateResourceW (ZERO Windows SDK / mt.exe needed!),
    // signs with a local-only self-signed code-signing cert trusted in LocalMachine\Root & TrustedPublisher,
    // installs to C:\Program Files\FluidCursor, and launches the UIAccess instance.
    static int RunElevatedInstall(const std::wstring& sourceExePath, DWORD callerPid);
    static int RunElevatedUninstall(DWORD callerPid);
};

} // namespace fc
