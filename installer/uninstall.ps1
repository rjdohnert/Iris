<#
.SYNOPSIS
    Uninstalls Iris console text editor and removes it from the system PATH.
#>

[CmdletBinding()]
param(
    [string]$InstallPath = "C:\Program Files\iris",
    [switch]$Unattended
)

$ErrorActionPreference = "Stop"

Write-Host "====================================================" -ForegroundColor Cyan
Write-Host "         Iris Editor - Windows Uninstaller         " -ForegroundColor Cyan
Write-Host "====================================================" -ForegroundColor Cyan
Write-Host ""

$currentIdentity = [Security.Principal.WindowsIdentity]::GetCurrent()
$principal = New-Object Security.Principal.WindowsPrincipal($currentIdentity)
$isAdmin = $principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)

if (-not $isAdmin) {
    Write-Host "[*] Administrator privileges required to uninstall Iris." -ForegroundColor Yellow
    Write-Host "[*] Requesting elevation via UAC..." -ForegroundColor Yellow
    
    $scriptPath = $MyInvocation.MyCommand.Path
    if (-not $scriptPath -or -not (Test-Path $scriptPath)) {
        $scriptPath = "$PSScriptRoot\uninstall.ps1"
    }

    $arguments = "-NoProfile -ExecutionPolicy Bypass -File `"$scriptPath`""
    if ($Unattended) {
        $arguments += " -Unattended"
    }

    try {
        Start-Process powershell.exe -ArgumentList $arguments -Verb RunAs
        exit 0
    } catch {
        Write-Error "Failed to elevate process: $_"
        exit 1
    }
}

$binDir = Join-Path $InstallPath "bin"
$targetPath = $binDir.TrimEnd('\')

# 1. Remove from Machine PATH
Write-Host "[+] Removing from System PATH..." -ForegroundColor Green
$machinePath = [Environment]::GetEnvironmentVariable("PATH", [EnvironmentVariableTarget]::Machine)
if ($machinePath) {
    $segments = $machinePath -split ';' | Where-Object { [string]::IsNullOrWhiteSpace($_) -eq $false }
    $filtered = $segments | Where-Object { $_.Trim().TrimEnd('\') -ine $targetPath }
    $newPath = $filtered -join ';'
    [Environment]::SetEnvironmentVariable("PATH", $newPath, [EnvironmentVariableTarget]::Machine)
    Write-Host "    System PATH updated." -ForegroundColor DarkGray
}

# 2. Delete files
if (Test-Path $InstallPath) {
    Write-Host "[+] Removing files from '$InstallPath'..." -ForegroundColor Green
    try {
        Remove-Item -Path $InstallPath -Recurse -Force
        Write-Host "    Directory removed." -ForegroundColor DarkGray
    } catch {
        Write-Warning "Could not completely remove '$InstallPath': $_"
    }
}

# 3. Broadcast WM_SETTINGCHANGE
try {
    Add-Type -TypeDefinition @"
    using System;
    using System.Runtime.InteropServices;
    public class Win32 {
        [DllImport("user32.dll", SetLastError = true, CharSet = CharSet.Auto)]
        public static extern IntPtr SendMessageTimeout(
            IntPtr hWnd,
            uint Msg,
            UIntPtr wParam,
            string lParam,
            uint fuFlags,
            uint uTimeout,
            out UIntPtr lpdwResult
        );
    }
"@ -ErrorAction SilentlyContinue
    $result = [UIntPtr]::Zero
    [Win32]::SendMessageTimeout([IntPtr]0xffff, 0x001A, [UIntPtr]::Zero, "Environment", 2, 5000, [ref]$result) | Out-Null
} catch {}

Write-Host ""
Write-Host "Iris has been successfully uninstalled." -ForegroundColor Green
Write-Host ""

if (-not $Unattended) {
    Write-Host "Press Enter to exit..." -ForegroundColor Gray
    Read-Host | Out-Null
}
