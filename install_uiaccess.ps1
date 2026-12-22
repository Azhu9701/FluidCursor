#Requires -Version 5.1
<#
.SYNOPSIS
    Installs FluidCursor with genuine Windows UIAccess (ZBID_UIACCESS) using FluidCursor's
    built-in Win32 manifest embedder — NO Windows SDK or mt.exe required!
    Allows FluidCursor to render cleanly ABOVE Start Menu, Quick Settings Control Center,
    Taskbar, System Tray Popups, OpenWith, and Windows IME candidate windows.
#>

param(
    [string]$SourceExe = ""
)

$ErrorActionPreference = "Stop"

$ScriptDir = Split-Path -Parent $MyInvocation.MyCommand.Path
if (-not $SourceExe) {
    $candidates = @(
        (Join-Path $ScriptDir "FluidCursor.exe"),
        (Join-Path $ScriptDir "build\FluidCursor.exe")
    )
    foreach ($c in $candidates) {
        if (Test-Path $c) { $SourceExe = $c; break }
    }
}
if (-not $SourceExe -or -not (Test-Path $SourceExe)) {
    throw "FluidCursor.exe not found. Please place this script next to FluidCursor.exe or pass -SourceExe <path>."
}

$principal = New-Object Security.Principal.WindowsPrincipal([Security.Principal.WindowsIdentity]::GetCurrent())
# The built-in installer copies config.json only if the destination is missing.
$installedConfig = Join-Path $env:ProgramFiles "FluidCursor\config.json"
if (Test-Path -LiteralPath $installedConfig -PathType Leaf) {
    Write-Host "Keeping existing settings in $installedConfig" -ForegroundColor Cyan
}
if (-not $principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
    Write-Host "Requesting Administrator elevation for UIAccess installation..." -ForegroundColor Cyan
    Start-Process -FilePath $SourceExe -ArgumentList "--install-uiaccess `"$SourceExe`" 0" -Verb RunAs
    exit 0
}

Write-Host "Installing FluidCursor UIAccess edition (no Windows SDK required)..." -ForegroundColor Cyan
$proc = Start-Process -FilePath $SourceExe -ArgumentList "--install-uiaccess `"$SourceExe`" 0" -Wait -PassThru
if ($proc.ExitCode -ne 0) {
    throw "FluidCursor --install-uiaccess exited with code $($proc.ExitCode)"
}
Write-Host "Installed successfully to C:\Program Files\FluidCursor!" -ForegroundColor Green
