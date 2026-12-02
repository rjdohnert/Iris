@echo off
setlocal
set "SRC_DIR=%~dp0"
pushd "%SRC_DIR%" || exit /b 1
if /I "%~1"=="clean" goto :clean
where clang++ >nul 2>nul
if errorlevel 1 (echo [iris] Error: clang++ not found.& popd& exit /b 1)
echo [iris] Compiling Lua runtime...
clang -c -O2 lua_all.c -o lua_all.o
if errorlevel 1 (echo [iris] Lua compilation failed.& popd& exit /b 1)
echo [iris] Compiling with clang++...
clang++ -std=c++17 -O2 -Wall -Wextra -Wpedantic iris.cpp iris_app.cpp iris_console.cpp iris_editor.cpp iris_file_io.cpp iris_fuzzy.cpp iris_git.cpp iris_grep.cpp iris_largefile.cpp iris_lsp.cpp iris_pipe.cpp iris_script.cpp iris_theme.cpp lua_all.o -Wl,/subsystem:console -o iris.exe
if errorlevel 1 (echo [iris] Build failed.& popd& exit /b 1)
echo [iris] Build successful: iris.exe
if /I "%~1"=="noinstall" goto :skip_install
if not exist "..\bin" mkdir "..\bin"
if errorlevel 1 (echo [iris] Error: unable to create bin directory.& popd& exit /b 1)
copy /y iris.exe "..\bin\iris.exe" >nul
if errorlevel 1 (echo [iris] Error: installation to bin failed.& popd& exit /b 1)
echo [iris] Installed: ..\bin\iris.exe
:skip_install
popd
exit /b 0
:clean
del /q iris.exe *.obj *.o *.pdb *.ilk 2>nul
popd
exit /b 0
