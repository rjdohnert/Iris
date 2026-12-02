param(
    [string]$Action = "build"
)

$scriptDir = Split-Path -Parent $MyInvocation.MyCommand.Path
Push-Location $scriptDir

try {
    if ($Action -eq "clean") {
        Remove-Item -Force -ErrorAction SilentlyContinue iris.exe, *.obj, *.o, *.pdb, *.ilk
        Write-Host "[iris] Clean complete."
        return
    }

    if (-not (Get-Command clang++ -ErrorAction SilentlyContinue)) {
        Write-Error "[iris] Error: clang++ not found in PATH."
        exit 1
    }

    $sources = @(
        "iris.cpp",
        "iris_app.cpp",
        "iris_console.cpp",
        "iris_editor.cpp",
        "iris_file_io.cpp",
        "iris_fuzzy.cpp",
        "iris_git.cpp",
        "iris_grep.cpp",
        "iris_largefile.cpp",
        "iris_lsp.cpp",
        "iris_pipe.cpp",
        "iris_script.cpp",
        "iris_theme.cpp"
    )
    Write-Host "[iris] Compiling Lua runtime..."
    & clang -c -O2 lua_all.c -o lua_all.o
    if ($LASTEXITCODE -ne 0) {
        Write-Error "[iris] Lua compilation failed."
        exit $LASTEXITCODE
    }
    Write-Host "[iris] Compiling modular sources with clang++..."
    & clang++ -std=c++17 -O2 -Wall -Wextra -Wpedantic $sources lua_all.o "-Wl,/subsystem:console" -o iris.exe
    if ($LASTEXITCODE -ne 0) {
        Write-Error "[iris] Build failed."
        exit $LASTEXITCODE
    }

    Write-Host "[iris] Build successful: iris.exe"
    if ($Action -ne "noinstall") {
        try {
            New-Item -ItemType Directory -Force "..\bin" -ErrorAction Stop | Out-Null
            Copy-Item -Force iris.exe "..\bin\iris.exe" -ErrorAction Stop
        }
        catch {
            Write-Error "[iris] Installation to bin failed: $_"
            exit 1
        }
        Write-Host "[iris] Installed: ..\bin\iris.exe"
    }
}
finally {
    Pop-Location
}
