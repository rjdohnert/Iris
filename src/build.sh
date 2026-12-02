#!/usr/bin/env bash
set -e
SRC_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
cd "$SRC_DIR"

ACTION="${1:-build}"

if [ "$ACTION" = "clean" ]; then
    rm -f iris iris.exe *.o *.obj *.pdb *.ilk
    echo "[iris] Clean complete."
    exit 0
fi

CXX="${CXX:-}"
if [ -z "$CXX" ]; then
    if command -v clang++ >/dev/null 2>&1; then
        CXX="clang++"
    elif command -v g++ >/dev/null 2>&1; then
        CXX="g++"
    else
        echo "[iris] Error: Neither clang++ nor g++ found in PATH." >&2
        exit 1
    fi
fi

CC="${CC:-}"
if [ -z "$CC" ]; then
    if command -v clang >/dev/null 2>&1; then
        CC="clang"
    elif command -v gcc >/dev/null 2>&1; then
        CC="gcc"
    else
        CC="cc"
    fi
fi

SOURCES="iris.cpp iris_app.cpp iris_console.cpp iris_editor.cpp iris_file_io.cpp iris_fuzzy.cpp iris_git.cpp iris_grep.cpp iris_largefile.cpp iris_lsp.cpp iris_pipe.cpp iris_script.cpp iris_theme.cpp"

case "$OSTYPE" in
    msys*|cygwin*|win32*)
        echo "[iris] Compiling Lua runtime..."
        $CC -c -O2 lua_all.c -o lua_all.o
        echo "[iris] Compiling modular sources with $CXX (Windows)..."
        $CXX -std=c++17 -O2 -Wall -Wextra -Wpedantic $SOURCES lua_all.o -Wl,/subsystem:console -o iris.exe
        TARGET="iris.exe"
        ;;
    *)
        echo "[iris] Compiling Lua runtime..."
        $CC -c -O2 -DLUA_USE_LINUX lua_all.c -o lua_all.o
        echo "[iris] Compiling modular sources with $CXX (Linux/POSIX)..."
        $CXX -std=c++17 -O2 -Wall -Wextra -Wpedantic -pthread $SOURCES lua_all.o -ldl -lm -o iris
        TARGET="iris"
        ;;
esac

echo "[iris] Build successful: $TARGET"
if [ "$ACTION" != "noinstall" ]; then
    mkdir -p "../bin"
    cp -f "$TARGET" "../bin/$TARGET"
    echo "[iris] Installed: ../bin/$TARGET"
fi
