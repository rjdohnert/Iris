<#
.SYNOPSIS
    Installs Iris console text editor and adds it to the PATH environment variable.

.DESCRIPTION
    This script installs Iris on Windows:
    1. Installs machine-wide to C:\Program Files\iris\bin.
    2. Copies iris.exe to the destination bin directory.
    3. Copies the user guide and documentation.
    4. Adds C:\Program Files\iris\bin to the Machine PATH.
    5. Broadcasts the environment change so new terminal windows recognize iris immediately.
#>

[CmdletBinding()]
param(
    [switch]$Unattended
)

$ErrorActionPreference = "Stop"

Write-Host "====================================================" -ForegroundColor Cyan
Write-Host "         Iris Editor - Windows Installer           " -ForegroundColor Cyan
Write-Host "====================================================" -ForegroundColor Cyan
Write-Host ""

# 1. Check Privileges
$currentIdentity = [Security.Principal.WindowsIdentity]::GetCurrent()
$principal = New-Object Security.Principal.WindowsPrincipal($currentIdentity)
$isAdmin = $principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)

if (-not $isAdmin) {
    Write-Host "[*] Administrator privileges required for installation." -ForegroundColor Yellow
    Write-Host "[*] Requesting elevation via UAC..." -ForegroundColor Yellow

    $scriptPath = $MyInvocation.MyCommand.Path
    if (-not $scriptPath -or -not (Test-Path $scriptPath)) {
        $scriptPath = "$PSScriptRoot\install.ps1"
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

$InstallPath = "C:\Program Files\iris"
$targetEnvVar = [EnvironmentVariableTarget]::Machine
Write-Host "[+] Installation scope: All Users (Machine-wide)" -ForegroundColor Green

# 2. Locate Source Files
$sourceDir = $PSScriptRoot
if (-not $sourceDir) {
    $sourceDir = Split-Path -Parent $MyInvocation.MyCommand.Path
}

$exeCandidates = @(
    (Join-Path $sourceDir "iris.exe"),
    (Join-Path $sourceDir "..\bin\iris.exe"),
    (Join-Path $sourceDir "..\src\iris.exe")
)
$sourceExe = $exeCandidates | Where-Object { Test-Path $_ } | Select-Object -First 1

if (-not $sourceExe) {
    Write-Error "Could not find 'iris.exe' in '$sourceDir' or related project folders."
    exit 1
}

$guideCandidates = @(
    (Join-Path $sourceDir "user_guide.md"),
    (Join-Path $sourceDir "..\user_guide.md")
)
$sourceGuide = $guideCandidates | Where-Object { Test-Path $_ } | Select-Object -First 1

$readmeCandidates = @(
    (Join-Path $sourceDir "readme.md"),
    (Join-Path $sourceDir "..\readme.md")
)
$sourceReadme = $readmeCandidates | Where-Object { Test-Path $_ } | Select-Object -First 1

$licenseCandidates = @(
    (Join-Path $sourceDir "LICENSE"),
    (Join-Path $sourceDir "..\LICENSE")
)
$sourceLicense = $licenseCandidates | Where-Object { Test-Path $_ } | Select-Object -First 1

# 3. Create Target Directories
$binDir = Join-Path $InstallPath "bin"
Write-Host "[+] Destination directory: $binDir" -ForegroundColor Green

if (-not (Test-Path $binDir)) {
    Write-Host "    Creating directory: $binDir" -ForegroundColor DarkGray
    New-Item -ItemType Directory -Path $binDir -Force | Out-Null
}

# 4. Copy Executable and Documentation
Write-Host "[+] Installing iris.exe..." -ForegroundColor Green
Copy-Item -Path $sourceExe -Destination (Join-Path $binDir "iris.exe") -Force
Write-Host "    Installed: $(Join-Path $binDir 'iris.exe')" -ForegroundColor DarkGray

if ($sourceGuide) {
    Write-Host "[+] Installing User Guide..." -ForegroundColor Green
    Copy-Item -Path $sourceGuide -Destination (Join-Path $InstallPath "user_guide.md") -Force
    Copy-Item -Path $sourceGuide -Destination (Join-Path $binDir "user_guide.md") -Force
    Write-Host "    Installed: $(Join-Path $InstallPath 'user_guide.md')" -ForegroundColor DarkGray
}

if ($sourceReadme) {
    Copy-Item -Path $sourceReadme -Destination (Join-Path $InstallPath "readme.md") -Force
}

if ($sourceLicense) {
    Copy-Item -Path $sourceLicense -Destination (Join-Path $InstallPath "LICENSE") -Force
}

# 5. Add to PATH
Write-Host "[+] Updating PATH ($targetEnvVar)..." -ForegroundColor Green
$targetPath = $binDir.TrimEnd('\')
$existingPath = [Environment]::GetEnvironmentVariable("PATH", $targetEnvVar)

$pathSegments = ($existingPath -split ';' | Where-Object { [string]::IsNullOrWhiteSpace($_) -eq $false }) | ForEach-Object { $_.Trim().TrimEnd('\') }

$alreadyInPath = $false
foreach ($seg in $pathSegments) {
    if ($seg -ieq $targetPath) {
        $alreadyInPath = $true
        break
    }
}

if (-not $alreadyInPath) {
    $newPath = if ([string]::IsNullOrWhiteSpace($existingPath)) {
        $targetPath
    } else {
        $existingPath.TrimEnd(';') + ";$targetPath"
    }
    [Environment]::SetEnvironmentVariable("PATH", $newPath, $targetEnvVar)
    Write-Host "    Successfully added '$targetPath' to PATH." -ForegroundColor Green
} else {
    Write-Host "    '$targetPath' is already present in PATH." -ForegroundColor Yellow
}

# Update current session environment PATH as well
$currentSessionPaths = ($env:PATH -split ';' | Where-Object { [string]::IsNullOrWhiteSpace($_) -eq $false }) | ForEach-Object { $_.Trim().TrimEnd('\') }
$inSessionPath = $false
foreach ($seg in $currentSessionPaths) {
    if ($seg -ieq $targetPath) {
        $inSessionPath = $true
        break
    }
}
if (-not $inSessionPath) {
    $env:PATH = "$env:PATH;$targetPath"
}

# 6. Broadcast WM_SETTINGCHANGE message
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
} catch {
    # Non-critical if broadcast fails
}

Write-Host ""
Write-Host "====================================================" -ForegroundColor Cyan
Write-Host "        Iris has been successfully installed!        " -ForegroundColor Green
Write-Host "====================================================" -ForegroundColor Cyan
Write-Host ""
Write-Host "To launch Iris, open a new terminal window and type:" -ForegroundColor White
Write-Host "    iris" -ForegroundColor Yellow
Write-Host ""
