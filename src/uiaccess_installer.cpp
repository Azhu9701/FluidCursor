#include "uiaccess_installer.h"
#include "cursor_guard.h"
#include "tray_ui.h"

#include <shellapi.h>
#include <shlobj.h>
#include <string>
#include <vector>

namespace fc {

namespace {

constexpr const char* kUIAccessManifestXml =
    "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\r\n"
    "<assembly xmlns=\"urn:schemas-microsoft-com:asm.v1\" manifestVersion=\"1.0\">\r\n"
    "  <dependency>\r\n"
    "    <dependentAssembly>\r\n"
    "      <assemblyIdentity type=\"win32\" name=\"Microsoft.Windows.Common-Controls\" "
    "version=\"6.0.0.0\" processorArchitecture=\"amd64\" publicKeyToken=\"6595b64144ccf1df\" language=\"*\"/>\r\n"
    "    </dependentAssembly>\r\n"
    "  </dependency>\r\n"
    "  <trustInfo xmlns=\"urn:schemas-microsoft-com:asm.v3\">\r\n"
    "    <security>\r\n"
    "      <requestedPrivileges>\r\n"
    "        <requestedExecutionLevel level=\"asInvoker\" uiAccess=\"true\"/>\r\n"
    "      </requestedPrivileges>\r\n"
    "    </security>\r\n"
    "  </trustInfo>\r\n"
    "</assembly>\r\n";

std::wstring GetProgramFilesInstallDir() {
    wchar_t pfBuf[MAX_PATH]{};
    DWORD n = GetEnvironmentVariableW(L"ProgramFiles", pfBuf, MAX_PATH);
    std::wstring base = (n > 0 && n < MAX_PATH) ? std::wstring(pfBuf) : L"C:\\Program Files";
    return base + L"\\FluidCursor";
}

std::wstring DirOfPath(const std::wstring& path) {
    size_t pos = path.find_last_of(L"\\/");
    return (pos == std::wstring::npos) ? L"." : path.substr(0, pos);
}

// Both install_uiaccess.ps1 and the settings window use this installer.
// Treat an existing destination as authoritative, including unknown keys.
bool SeedInstallConfig(const std::wstring& source, const std::wstring& destination) {
    DWORD attrs = GetFileAttributesW(destination.c_str());
    if (attrs != INVALID_FILE_ATTRIBUTES) return (attrs & FILE_ATTRIBUTE_DIRECTORY) == 0;
    if (GetLastError() != ERROR_FILE_NOT_FOUND) return false;

    if (GetFileAttributesW(source.c_str()) == INVALID_FILE_ATTRIBUTES) {
        // A standalone executable can start with defaults on its first run.
        return GetLastError() == ERROR_FILE_NOT_FOUND;
    }
    // Never overwrite a file created concurrently by another installer.
    if (CopyFileW(source.c_str(), destination.c_str(), TRUE)) return true;
    const DWORD error = GetLastError();
    return error == ERROR_FILE_EXISTS || error == ERROR_ALREADY_EXISTS;
}

bool EmbedUIAccessManifestInExe(const std::wstring& exePath) {
    HANDLE hUpdate = BeginUpdateResourceW(exePath.c_str(), FALSE);
    if (!hUpdate) return false;

    const DWORD len = static_cast<DWORD>(std::strlen(kUIAccessManifestXml));
    BOOL ok = UpdateResourceW(
        hUpdate,
        RT_MANIFEST,
        MAKEINTRESOURCEW(1),
        MAKELANGID(LANG_NEUTRAL, SUBLANG_NEUTRAL),
        const_cast<char*>(kUIAccessManifestXml),
        len);

    if (!ok) {
        EndUpdateResourceW(hUpdate, TRUE);
        return false;
    }
    return EndUpdateResourceW(hUpdate, FALSE) != FALSE;
}

bool RunHiddenPowerShellScript(const std::wstring& scriptText, DWORD& outExitCode) {
    wchar_t tempDir[MAX_PATH]{};
    if (GetTempPathW(MAX_PATH, tempDir) == 0) return false;

    std::wstring ps1Path = std::wstring(tempDir) + L"FluidCursor_uiaccess_helper.ps1";
    HANDLE hFile = CreateFileW(ps1Path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hFile == INVALID_HANDLE_VALUE) return false;

    // Write UTF-8 with BOM so Windows PowerShell 5.1 reads any Unicode path cleanly
    int utf8Len = WideCharToMultiByte(CP_UTF8, 0, scriptText.c_str(), -1, nullptr, 0, nullptr, nullptr);
    std::vector<char> bytes;
    bytes.push_back(static_cast<char>(0xEF));
    bytes.push_back(static_cast<char>(0xBB));
    bytes.push_back(static_cast<char>(0xBF));
    if (utf8Len > 1) {
        size_t oldSz = bytes.size();
        bytes.resize(oldSz + static_cast<size_t>(utf8Len - 1));
        WideCharToMultiByte(CP_UTF8, 0, scriptText.c_str(), -1, bytes.data() + oldSz, utf8Len - 1, nullptr, nullptr);
    }
    DWORD written = 0;
    WriteFile(hFile, bytes.data(), static_cast<DWORD>(bytes.size()), &written, nullptr);
    CloseHandle(hFile);

    std::wstring cmd = L"powershell.exe -NoProfile -NonInteractive -ExecutionPolicy Bypass -File \"" + ps1Path + L"\"";
    std::vector<wchar_t> cmdBuf(cmd.begin(), cmd.end());
    cmdBuf.push_back(L'\0');

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION pi{};

    BOOL started = CreateProcessW(
        nullptr, cmdBuf.data(), nullptr, nullptr, FALSE,
        CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
    if (!started) {
        DeleteFileW(ps1Path.c_str());
        return false;
    }

    WaitForSingleObject(pi.hProcess, 45000);
    outExitCode = 1;
    GetExitCodeProcess(pi.hProcess, &outExitCode);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    DeleteFileW(ps1Path.c_str());
    return true;
}

void StopRunningFluidCursorInstances(DWORD skipPid) {
    // Gracefully signal existing FluidCursorHost to exit first so cursors restore cleanly
    if (HWND existing = FindWindowW(L"FluidCursorHostWindowClass", nullptr)) {
        DWORD hostPid = 0;
        GetWindowThreadProcessId(existing, &hostPid);
        if (hostPid != 0 && hostPid != skipPid) {
            PostMessageW(existing, WM_CLOSE, 0, 0);
            HANDLE hProc = OpenProcess(SYNCHRONIZE, FALSE, hostPid);
            if (hProc) {
                WaitForSingleObject(hProc, 1500);
                CloseHandle(hProc);
            }
        }
    }
    if (skipPid != 0 && skipPid != GetCurrentProcessId()) {
        HANDLE hCaller = OpenProcess(SYNCHRONIZE | PROCESS_TERMINATE, FALSE, skipPid);
        if (hCaller) {
            if (WaitForSingleObject(hCaller, 500) == WAIT_TIMEOUT) {
                TerminateProcess(hCaller, 0);
                WaitForSingleObject(hCaller, 500);
            }
            CloseHandle(hCaller);
        }
    }
    CursorGuard::EmergencyRestoreSystemCursors();
}

bool LaunchNonElevatedFromElevated(const std::wstring& exePath, const std::wstring& args) {
    // Starting via explorer.exe launches the signed Program Files binary under the user's
    // interactive desktop token so Windows automatically grants genuine TokenUIAccess = 1!
    std::wstring cmd = L"\"";
    cmd += exePath;
    cmd += L"\"";
    if (!args.empty()) {
        cmd += L" ";
        cmd += args;
    }
    HINSTANCE res = ShellExecuteW(nullptr, L"open", exePath.c_str(), args.empty() ? nullptr : args.c_str(),
                                  DirOfPath(exePath).c_str(), SW_SHOWNORMAL);
    return reinterpret_cast<INT_PTR>(res) > 32;
}

} // namespace

bool UIAccessInstaller::IsProcessElevated() {
    HANDLE hToken = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &hToken)) return false;
    TOKEN_ELEVATION elev{};
    DWORD retLen = 0;
    bool isElev = (GetTokenInformation(hToken, TokenElevation, &elev, sizeof(elev), &retLen) && elev.TokenIsElevated != 0);
    CloseHandle(hToken);
    return isElev;
}

bool UIAccessInstaller::IsInstalledInProgramFiles() {
    std::wstring target = GetProgramFilesInstallDir() + L"\\FluidCursor.exe";
    DWORD attr = GetFileAttributesW(target.c_str());
    return (attr != INVALID_FILE_ATTRIBUTES) && ((attr & FILE_ATTRIBUTE_DIRECTORY) == 0);
}

bool UIAccessInstaller::LaunchElevatedInstall(HWND parentHwnd) {
    wchar_t selfExe[MAX_PATH]{};
    if (GetModuleFileNameW(nullptr, selfExe, MAX_PATH) == 0) return false;

    std::wstring params = L"--install-uiaccess \"";
    params += selfExe;
    params += L"\" ";
    params += std::to_wstring(GetCurrentProcessId());

    SHELLEXECUTEINFOW sei{};
    sei.cbSize = sizeof(sei);
    sei.hwnd = parentHwnd;
    sei.lpVerb = L"runas";
    sei.lpFile = selfExe;
    sei.lpParameters = params.c_str();
    sei.nShow = SW_HIDE;
    return ShellExecuteExW(&sei) != FALSE;
}

bool UIAccessInstaller::LaunchElevatedUninstall(HWND parentHwnd) {
    wchar_t selfExe[MAX_PATH]{};
    if (GetModuleFileNameW(nullptr, selfExe, MAX_PATH) == 0) return false;

    // Copy helper binary to TEMP before elevated uninstall so Program Files\FluidCursor can be deleted cleanly!
    wchar_t tempDir[MAX_PATH]{};
    if (GetTempPathW(MAX_PATH, tempDir) == 0) return false;
    std::wstring tempExe = std::wstring(tempDir) + L"FluidCursor_uninstaller.exe";
    CopyFileW(selfExe, tempExe.c_str(), FALSE);

    std::wstring params = L"--uninstall-uiaccess ";
    params += std::to_wstring(GetCurrentProcessId());

    SHELLEXECUTEINFOW sei{};
    sei.cbSize = sizeof(sei);
    sei.hwnd = parentHwnd;
    sei.lpVerb = L"runas";
    sei.lpFile = tempExe.c_str();
    sei.lpParameters = params.c_str();
    sei.nShow = SW_HIDE;
    return ShellExecuteExW(&sei) != FALSE;
}

int UIAccessInstaller::RunElevatedInstall(const std::wstring& sourceExePath, DWORD callerPid) {
    std::wstring srcExe = sourceExePath;
    if (srcExe.empty()) {
        wchar_t selfBuf[MAX_PATH]{};
        GetModuleFileNameW(nullptr, selfBuf, MAX_PATH);
        srcExe = selfBuf;
    }

    const std::wstring installDir = GetProgramFilesInstallDir();
    const std::wstring targetExe = installDir + L"\\FluidCursor.exe";
    const std::wstring targetCfg = installDir + L"\\config.json";
    const std::wstring srcCfg = DirOfPath(srcExe) + L"\\config.json";

    const bool hadAutoStart = TrayUI::IsAutoStartEnabled();

    StopRunningFluidCursorInstances(callerPid);
    Sleep(250);

    CreateDirectoryW(installDir.c_str(), nullptr);

    if (!SeedInstallConfig(srcCfg, targetCfg)) {
        MessageBoxW(nullptr, L"无法初始化安装目录的 config.json，请检查文件和目录权限。未覆盖现有设置。",
                    L"FluidCursor 系统界面覆盖安装失败", MB_OK | MB_ICONERROR);
        return 4;
    }

    // Only replace the executable on subsequent installs.
    bool copied = false;
    for (int attempt = 0; attempt < 5; ++attempt) {
        if (CopyFileW(srcExe.c_str(), targetExe.c_str(), FALSE)) {
            copied = true;
            break;
        }
        Sleep(250);
    }
    if (!copied) {
        MessageBoxW(nullptr, L"无法复制 FluidCursor.exe 到 Program Files\\FluidCursor，请先退出正在运行的实例后重试。",
                    L"FluidCursor 系统界面覆盖安装失败", MB_OK | MB_ICONERROR);
        return 1;
    }

    // 1. Embed uiAccess="true" manifest directly via pure Win32 Resource API (ZERO Windows SDK / mt.exe needed!)
    if (!EmbedUIAccessManifestInExe(targetExe)) {
        MessageBoxW(nullptr, L"写入 uiAccess 清单失败，请检查杀毒软件是否拦截了 Program Files 写入。",
                    L"FluidCursor 系统界面覆盖安装失败", MB_OK | MB_ICONERROR);
        return 2;
    }

    // 2. Create/reuse local-only self-signed code signing certificate & sign targetExe
    std::wstring psScript =
        L"$ErrorActionPreference = 'Stop'\r\n"
        L"$target = '" + targetExe + L"'\r\n"
        L"$subject = 'CN=FluidCursor Local UIAccess'\r\n"
        L"$cert = Get-ChildItem Cert:\\LocalMachine\\My | Where-Object { $_.Subject -eq $subject } | Select-Object -First 1\r\n"
        L"if (-not $cert) {\r\n"
        L"  $cert = New-SelfSignedCertificate -Type CodeSigningCert -Subject $subject "
        L"-CertStoreLocation 'Cert:\\LocalMachine\\My' -KeyAlgorithm RSA -KeyLength 2048 "
        L"-HashAlgorithm SHA256 -NotAfter (Get-Date).AddYears(5)\r\n"
        L"}\r\n"
        L"$cer = Join-Path $env:TEMP 'FluidCursor_LocalUIAccess.cer'\r\n"
        L"Export-Certificate -Cert $cert -FilePath $cer -Force | Out-Null\r\n"
        L"Import-Certificate -FilePath $cer -CertStoreLocation 'Cert:\\LocalMachine\\Root' | Out-Null\r\n"
        L"Import-Certificate -FilePath $cer -CertStoreLocation 'Cert:\\LocalMachine\\TrustedPublisher' | Out-Null\r\n"
        L"Remove-Item $cer -Force -ErrorAction SilentlyContinue\r\n"
        L"$sig = Set-AuthenticodeSignature -FilePath $target -Certificate $cert -HashAlgorithm SHA256\r\n"
        L"if ($sig.Status -ne 'Valid') { throw ('Signature status: ' + $sig.Status) }\r\n";

    DWORD psExit = 1;
    if (!RunHiddenPowerShellScript(psScript, psExit) || psExit != 0) {
        MessageBoxW(nullptr, L"创建本机自签名证书或签名失败，请确认本机 PowerShell 未被策略禁用。",
                    L"FluidCursor 系统界面覆盖安装失败", MB_OK | MB_ICONERROR);
        return 3;
    }

    // 3. Keep AutoStart pointing at the installed UIAccess binary if user had AutoStart enabled
    if (hadAutoStart) {
        HKEY hKey = nullptr;
        if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", 0, KEY_SET_VALUE, &hKey) == ERROR_SUCCESS) {
            std::wstring val = L"\"" + targetExe + L"\"";
            RegSetValueExW(hKey, L"FluidCursor", 0, REG_SZ,
                           reinterpret_cast<const BYTE*>(val.c_str()),
                           static_cast<DWORD>((val.size() + 1) * sizeof(wchar_t)));
            RegCloseKey(hKey);
        }
    }

    // 4. Launch installed UIAccess binary cleanly (and open Settings so user immediately sees "已启用"!)
    LaunchNonElevatedFromElevated(targetExe, L"--settings");
    return 0;
}

int UIAccessInstaller::RunElevatedUninstall(DWORD callerPid) {
    StopRunningFluidCursorInstances(callerPid);
    Sleep(300);

    const std::wstring installDir = GetProgramFilesInstallDir();
    std::wstring psScript =
        L"$ErrorActionPreference = 'SilentlyContinue'\r\n"
        L"$dir = '" + installDir + L"'\r\n"
        L"if (Test-Path $dir) { Remove-Item $dir -Recurse -Force }\r\n"
        L"$subject = 'CN=FluidCursor Local UIAccess'\r\n"
        L"foreach ($store in @('Cert:\\LocalMachine\\My', 'Cert:\\LocalMachine\\Root', 'Cert:\\LocalMachine\\TrustedPublisher')) {\r\n"
        L"  Get-ChildItem $store | Where-Object { $_.Subject -eq $subject } | ForEach-Object { Remove-Item $_.PSPath -Force }\r\n"
        L"}\r\n";

    DWORD psExit = 0;
    RunHiddenPowerShellScript(psScript, psExit);

    // Clear Run entry if it still pointed inside Program Files\FluidCursor
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", 0, KEY_READ | KEY_SET_VALUE, &hKey) == ERROR_SUCCESS) {
        wchar_t valBuf[MAX_PATH * 2]{};
        DWORD bytes = sizeof(valBuf);
        if (RegQueryValueExW(hKey, L"FluidCursor", nullptr, nullptr, reinterpret_cast<BYTE*>(valBuf), &bytes) == ERROR_SUCCESS) {
            std::wstring cur(valBuf);
            if (cur.find(L"\\FluidCursor\\FluidCursor.exe") != std::wstring::npos &&
                cur.find(L"Program Files") != std::wstring::npos) {
                RegDeleteValueW(hKey, L"FluidCursor");
            }
        }
        RegCloseKey(hKey);
    }

    CursorGuard::EmergencyRestoreSystemCursors();
    MessageBoxW(nullptr,
                L"已彻底卸载 Program Files 中的系统界面覆盖版并清理本机自签名证书。",
                L"FluidCursor 卸载完成", MB_OK | MB_ICONINFORMATION);
    return 0;
}

} // namespace fc
