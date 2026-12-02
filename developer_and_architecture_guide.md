# Iris Developer and Architecture Guide

Welcome to the **Iris Developer and Architecture Guide**. This document provides an in-depth architectural breakdown, design rationale, subsystem specifications, and contribution workflows for the Iris console text editor.

---

## 1. System Overview & Philosophy

**Iris** is a high-performance, keyboard-friendly console text editor designed for both Windows (Win32 Console API) and Linux (POSIX `termios`). Drawing ergonomics from classic DEC/VMS editors (the LK201 `GOLD` key chord workflow and DCL-style command syntax), Iris pairs time-tested terminal productivity with a modern C++17 modular architecture.

### Core Architectural Principles

1. **Zero External Runtime Dependencies**: Standard OS libraries only. On Windows, links only against `kernel32` and `user32`. On Linux, links against standard POSIX libraries (`pthread`, `dl`, `m`). Lua 5.4 is embedded directly into the binary as an amalgamated C source (`src/lua_all.c`).
2. **Immutable Line Storage & Copy-on-Write**: Lines are held as `LinePtr = std::shared_ptr<const std::string>`. Buffer modifications clone only the affected line pointer slots. Undo/redo snapshots are $O(1)$ pointer vector copies rather than deep character copies.
3. **Resilient Crash Journaling & Atomic File I/O**: Edits are journaled continuously to user-isolated app data storage with collision-resistant hashes. Saves are guaranteed atomic through unique temporary files and flush-before-swap operations with automated `.bak` preservation.
4. **Platform Parity**: Identical terminal ergonomics, TrueColor themes, LSP integration, Git gutter diffs, and scripting capabilities across Windows Terminal, Command Prompt, PowerShell, and native Linux terminals / SSH.

---

## 2. Architecture & Subsystem Topology

```
+-------------------------------------------------------------------------+
|                                Iris Host                                |
|  (iris.cpp -> iris_app.cpp: RunIrisApplication CLI Parsing & Lifecycle)  |
+------------------------------------+------------------------------------+
                                     |
                                     v
+------------------------------------+------------------------------------+
|                         IrisEditor Core API                             |
|  - Active Buffer Management & Views                                     |
|  - Command Dispatcher (DCL verbs: OPEN, SAVE, SPLIT, DIFF, GREP, etc.)  |
|  - Multi-Cursor & Selection State Machine                               |
|  - Keyboard Chord State Machine (Normal, GOLD Armed, Command Mode)     |
+--------+------------------+-----------------+-----------------+---------+
         |                  |                 |                 |
         v                  v                 v                 v
+-----------------+ +---------------+ +---------------+ +---------------+
|  ConsoleSession | | IrisThemeMgr  | | IrisGitEngine | | IrisGrepEngine|
|  - Win32 Console| | - TrueColor   | | - Branch det. | | - Workspace   |
|  - POSIX termios| | - RGB ANSI    | | - 1D LCS diff | |   file scan   |
|  - Raw / VT100  | | - Lua themes  | | - Gutter mark | | - Fuzzy match |
+-----------------+ +---------------+ +---------------+ +---------------+
         |                  |                 |                 |
         v                  v                 v                 v
+-----------------+ +---------------+ +---------------+ +---------------+
|  IrisScriptEngine | IrisLspClient | | IrisLargeFile | |  IrisFileIO   |
|  - Embedded Lua | | - JSON-RPC    | | - 64-bit index| | - Atomic save |
|  - init.lua auto| | - Diagnostics | | - Virtual page| | - Crash journal|
|  - Custom verbs | | - Formatting  | | - Hex Viewer  | | - BOM / CRLF  |
+-----------------+ +---------------+ +---------------+ +---------------+
```

---

## 3. Subsystem Breakdown

### 3.1. Buffer Model & Copy-on-Write Line Tree
* **Module**: [src/iris_editor.cpp](file:///e:/Github/Iris/src/iris_editor.cpp)
* **Types**:
  ```cpp
  using LinePtr = std::shared_ptr<const std::string>;
  using BufferType = std::vector<LinePtr>;
  ```
* **Mechanism**:
  - `GetLine(buffer, y)`: Returns the string value without allocating memory.
  - `SetLine(buffer, y, value)`: Instantiates a new `std::shared_ptr<const std::string>` at slot `y`. All historical undo snapshots referencing previous versions of line `y` retain their existing pointers untouched.
  - **Undo / Redo Snapshots**: Pushing a snapshot only copies `std::vector<LinePtr>` (a vector of 64-bit pointers). Even a 50,000-line buffer can record an undo state in microseconds with negligible RAM impact.
  - **Persistent Undo**: Serialized to `%LOCALAPPDATA%\CrossShell\iris\recovery\<stem>.undo` on buffer close. Capped at the 25 most recent snapshots to prevent exit I/O latency.

### 3.2. Console Session & Cross-Platform Terminal Abstraction
* **Module**: [src/iris_console.h](file:///e:/Github/Iris/src/iris_console.h), [src/iris_console.cpp](file:///e:/Github/Iris/src/iris_console.cpp)
* **Windows Implementation**:
  - Configures `ENABLE_VIRTUAL_TERMINAL_PROCESSING`, `ENABLE_EXTENDED_FLAGS`, `ENABLE_WINDOW_INPUT`, `ENABLE_MOUSE_INPUT`.
  - Disables `ENABLE_QUICK_EDIT_MODE`, `ENABLE_LINE_INPUT`, `ENABLE_ECHO_INPUT`.
  - Dedicated win32 shutdown event (`shutdown_event`) and console control handler (`CTRL_C_EVENT`, `CTRL_CLOSE_EVENT`) to ensure terminal state is cleanly restored and crash recovery journals are flushed before process exit.
* **Linux Implementation**:
  - Configures `termios` raw mode (`tcsetattr(TCSAFLUSH, ...)`).
  - Handles `SIGWINCH` for terminal resize and `SIGINT`/`SIGTERM` for graceful recovery flush.

### 3.3. Git Integration & Diff Engine
* **Module**: [src/iris_git.h](file:///e:/Github/Iris/src/iris_git.h), [src/iris_git.cpp](file:///e:/Github/Iris/src/iris_git.cpp)
* **Branch Resolution**: Traverses directory ancestors looking for `.git/HEAD` or `.git/` directory pointers (including git worktree `gitdir:` indirection) directly in C++ filesystem code without spawning shell processes.
* **Gutter Markers Calculation**:
  - Uses an optimized 1D contiguous dynamic programming table `std::vector<int>((n + 1) * (m + 1), 0)` to calculate Longest Common Subsequence (LCS) against `git show "HEAD:<file>"`.
  - Avoids vector-of-vectors heap fragmentation.
  - Emits gutter marks:
    - `+` (Green): Line added in working copy.
    - `~` (Amber): Line modified in working copy.
    - `_` (Red): Line deleted immediately prior.

### 3.4. Workspace Project Grep & Fuzzy Matcher
* **Module**: [src/iris_fuzzy.h](file:///e:/Github/Iris/src/iris_fuzzy.h), [src/iris_fuzzy.cpp](file:///e:/Github/Iris/src/iris_fuzzy.cpp), [src/iris_grep.h](file:///e:/Github/Iris/src/iris_grep.h), [src/iris_grep.cpp](file:///e:/Github/Iris/src/iris_grep.cpp)
* **Fuzzy Matching Algorithm**:
  - Implements sub-sequence matching with scoring weights:
    - Base character score: +10
    - Consecutive matching streak bonus: `consecutive_bonus * 12`
    - Start-of-string bonus: +25
    - Word boundary / separator (`/`, `\`, `_`, `-`, `.`) bonus: +30
    - CamelCase transition bonus: +25
    - Filename component (post-path) bonus: +15
    - Exact case match bonus: +5
    - Length penalty: `-2 * candidate.size()`
* **Project Grep**:
  - Scans workspace files recursively (skipping `.git`, `node_modules`, `build`, `bin`, `target`).
  - Filters out binary files via null-byte sample heuristics.
  - Provides instant overlay search with line jump coordinates.

### 3.5. 24-Bit TrueColor Theme Architecture
* **Module**: [src/iris_theme.h](file:///e:/Github/Iris/src/iris_theme.h), [src/iris_theme.cpp](file:///e:/Github/Iris/src/iris_theme.cpp)
* **TrueColor Support**:
  - Emits standard 24-bit ANSI SGR escape sequences: `\x1b[38;2;R;G;Bm` for foreground and `\x1b[48;2;R;G;Bm` for background.
  - Built-in palettes: `DEFAULT`, `ONEDARK`, `MONOKAI`, `DRACULA`, `NORD`, `SOLARIZED`, `GRUVBOX`, `BLACK`, `ORANGE`, `GREEN`, `RED`, `BLUE`, `PINK`.
  - Dynamic user-registered themes via Lua: `iris.set_theme({ keyword = "#c678dd", ... })`.
  - Preferences persist active themes in `iris.ini` under the user data directory.

### 3.6. Language Server Protocol (LSP) Engine
* **Module**: [src/iris_lsp.h](file:///e:/Github/Iris/src/iris_lsp.h), [src/iris_lsp.cpp](file:///e:/Github/Iris/src/iris_lsp.cpp)
* **Protocol Transport**: Communicates via standard I/O pipes using HTTP-like framing (`Content-Length: ...\r\n\r\n{...}`).
* **Features**:
  - `LSP START <command>`: Starts language server child process (`clangd`, `pylsp`, `rust-analyzer`, etc.).
  - `LSP HOVER` / `GOLD-H`: Requests hover documentation and renders response overlay.
  - `LSP GOTO` / `GOLD-G`: Requests symbol definition location, jumping across files if necessary.
  - `LSP NEXT` / `GOLD-N`: Navigates to the next published diagnostic error/warning.
  - `LSP FORMAT`: Dispatches formatting requests and applies atomic text edits.

### 3.7. Embedded Lua 5.4 Scripting Engine
* **Module**: [src/iris_script.h](file:///e:/Github/Iris/src/iris_script.h), [src/iris_script.cpp](file:///e:/Github/Iris/src/iris_script.cpp), [src/lua_all.c](file:///e:/Github/Iris/src/lua_all.c)
* **Host Interface**: Exposes the `IIrisEditorAPI` interface to Lua:
  - `iris.execute(cmd)`
  - `iris.set_message(msg)`
  - `iris.get_line(n)` / `iris.set_line(n, text)` / `iris.insert_line(n, text)` / `iris.delete_line(n)`
  - `iris.insert_text(text)`
  - `iris.get_cursor()` / `iris.set_cursor(line, col)`
  - `iris.get_buffer_name()` / `iris.get_filename()`
  - `iris.register_command(name, callback)`
  - `iris.bind_gold(key, callback_or_command)`
  - `iris.set_theme(table)`
  - `iris.lsp_start(cmd)` / `iris.lsp_stop()` / `iris.lsp_hover()` / `iris.lsp_goto()`
* **Auto-Discovery**: On startup, loads `init.lua` from:
  1. Current workspace `./init.lua`
  2. `%LOCALAPPDATA%\CrossShell\init.lua` / `%LOCALAPPDATA%\Iris\init.lua` (Windows)
  3. `~/.config/iris/init.lua` / `~/.iris/init.lua` (Linux)

### 3.8. 64-Bit Chunked Large File & Hex Engine
* **Module**: [src/iris_largefile.h](file:///e:/Github/Iris/src/iris_largefile.h), [src/iris_largefile.cpp](file:///e:/Github/Iris/src/iris_largefile.cpp)
* **Architecture**:
  - Files larger than 25 MB bypass full in-memory buffering.
  - `IrisLargeFileReader` scans 64KB blocks, recording 64-bit offsets for every line start.
  - Lines are paged on-demand with an LRU cache (1,024 lines).
  - Trailing newlines are sanitized so that $N$-line files don't present phantom empty lines.
  - `HEX [file]`: 16-byte hex dump viewer reading directly from disk chunks via `ReadBytes(offset, buf, count)`.

---

## 4. Source Directory Structure

```
Iris/
├── CMakeLists.txt                # Unified CMake build (targets: iris, test_tiers)
├── Makefile                      # POSIX Makefile (targets: all, test, check, clean)
├── LICENSE                       # BSD 3-Clause License
├── readme.md                     # High-level overview & quickstart
├── user_guide.md                 # End-user command reference & manual
├── developer_and_architecture_guide.md # This guide
├── example_init.lua              # Starter configuration template for users
├── .gitignore                    # Build artifact and cache exclusion rules
├── .github/
│   └── workflows/
│       └── ci.yml                # Multi-platform CI (Windows Clang, Linux GCC/Clang)
├── bin/                          # Output binary directory (iris, iris.exe, test_tiers)
├── installer/
│   ├── install.bat               # Windows batch elevation launcher
│   ├── install.ps1               # PowerShell installer (CurrentUser / AllUsers scopes)
│   └── uninstall.ps1             # Windows uninstaller script
├── Linux/
│   └── iris.spec                 # RPM packaging specification for enterprise Linux
├── src/
│   ├── iris.cpp                  # Main entry point & global exception boundary
│   ├── iris_app.h / .cpp         # CLI option parsing, help, and formatters (--json, --pipe)
│   ├── iris_console.h / .cpp     # Win32 Console API & POSIX termios abstraction
│   ├── iris_editor.h / .cpp      # Core editor engine, buffer management, UI rendering
│   ├── iris_file_io.h / .cpp     # Atomic writes, backup creation, path canonicalization
│   ├── iris_fuzzy.h / .cpp       # Sub-sequence fuzzy matcher & directory scanner
│   ├── iris_git.h / .cpp         # Git branch detection, HEAD retrieval, LCS diff gutter
│   ├── iris_grep.h / .cpp        # Workspace multi-file text search
│   ├── iris_highlighter.h        # Language syntax highlight tokenizers (C, C++, Lua, Python, etc.)
│   ├── iris_largefile.h / .cpp   # 64-bit chunked offset indexing & binary hex inspection
│   ├── iris_lsp.h / .cpp         # JSON-RPC Language Server Protocol client
│   ├── iris_pipe.h / .cpp        # Subprocess pipeline integration with bounded timeouts
│   ├── iris_script.h / .cpp      # Embedded Lua 5.4 scripting host & API bindings
│   ├── iris_theme.h / .cpp       # 24-bit TrueColor themes & RGB ANSI formatting
│   ├── iris_types.h              # Shared types, key codes, and event structures
│   ├── lua_all.c                 # Amalgamated Lua 5.4 C runtime
│   ├── build.ps1                 # Windows Clang PowerShell build script
│   ├── build.bat                 # Windows CMD build launcher
│   └── build.sh                  # Linux / macOS shell build script
└── tests/
    └── test_tiers.cpp            # Modular test suite (Git, Grep, Fuzzy, Themes, LargeFile)
```

---

## 5. Building & Testing

### 5.1. Prerequisites
* **Windows**:
  - Clang (`clang` and `clang++`) or Visual Studio 2022 / 2025 (MSVC C++17).
  - PowerShell 5.1+ or PowerShell 7+.
* **Linux**:
  - `gcc` / `g++` (version 9+) or `clang` / `clang++` (version 10+).
  - `make` and/or `cmake` (3.16+).

### 5.2. Building with CMake (All Platforms)
```bash
# Configure build
cmake -B build -DCMAKE_BUILD_TYPE=Release

# Build iris and test_tiers
cmake --build build --config Release

# Run automated test suite
ctest --test-dir build --output-on-failure
```

### 5.3. Building on Windows (PowerShell)
```powershell
# Build and install to bin\iris.exe
.\src\build.ps1

# Clean artifacts
.\src\build.ps1 -Action clean
```

### 5.4. Building on Linux (Make)
```bash
# Compile iris
make

# Run automated tests
make test

# Clean artifacts
make clean
```

### 5.5. Running the Test Suite Directly
```bash
# Compile and execute modular test runner
clang++ -std=c++17 -O2 -Isrc tests/test_tiers.cpp \
    src/iris_fuzzy.cpp \
    src/iris_git.cpp \
    src/iris_grep.cpp \
    src/iris_largefile.cpp \
    src/iris_theme.cpp \
    -o bin/test_tiers

./bin/test_tiers
```

---

## 6. Extending Iris

### 6.1. Adding a New DCL Editor Command
1. Open [src/iris_editor.cpp](file:///e:/Github/Iris/src/iris_editor.cpp).
2. Register the verb string in the abbreviation completion table `known_verbs` (~line 2180).
3. In `ExecuteCommandPrompt()`, add an `else if (verb == "YOURCOMMAND")` branch.
4. If applicable, expose the functionality through `IIrisEditorAPI` in [src/iris_script.h](file:///e:/Github/Iris/src/iris_script.h) so Lua scripts can invoke it.

### 6.2. Adding a New Syntax Highlighter
1. Open [src/iris_highlighter.h](file:///e:/Github/Iris/src/iris_highlighter.h).
2. Add language enum entry to `Lang`.
3. Add extension mapping in `DetectLanguage()`.
4. Define keywords, types, and string/comment delimiters in the tokenizer loop.

### 6.3. Adding a New TrueColor Theme
1. Open [src/iris_theme.cpp](file:///e:/Github/Iris/src/iris_theme.cpp).
2. In `IrisThemeManager::Initialize()`, instantiate a `ThemeColors` structure:
   ```cpp
   ThemeColors my_theme;
   my_theme.name = "MYTHEME";
   my_theme.text = IrisColor::FromHex("#abb2bf");
   my_theme.background = IrisColor::FromHex("#282c34");
   my_theme.keyword = IrisColor::FromHex("#c678dd");
   // ... populate remaining token colors
   RegisterCustomTheme(my_theme);
   ```

---

## 7. Security Architecture & Defect Prevention

Iris enforces rigorous defensive programming guidelines to eliminate common vulnerability classes:

1. **Command Injection Prevention**:
   - Subprocess commands (such as `git show HEAD:...` in `IrisGit::LoadHeadLines`) strictly validate and sanitize repository paths and filenames against shell metacharacters (`"`, `` ` ``, `$`, `;`, `|`, `&`, `>`, `<`, `\r`, `\n`).
   - On Windows, CLI pipes use `CreateProcessA` with restricted handle inheritance (`PROC_THREAD_ATTRIBUTE_HANDLE_LIST`) instead of `cmd.exe` shell expansion.
2. **Process Lifecycle & Zombie Prevention**:
   - Subprocesses spawned via `fork()` (POSIX pipes and LSP servers) are paired with deterministic `waitpid()` calls upon write errors or process termination to prevent zombie process leaks.
3. **Deadlock-Free Subprocess Shutdown**:
   - Background I/O threads (e.g. `IrisLspClient::ReaderLoop`) terminate or signal the child process (`TerminateProcess` on Win32, `SIGTERM` on POSIX) *before* invoking `std::thread::join()`, guaranteeing that reader threads blocked on pipe reads cleanly unblock and never deadlock editor exit.
4. **Denial of Service (DoS) & Memory Exhaustion Bounds**:
   - **JSON Parser**: Enforces a maximum recursion depth limit (`kMaxDepth = 128`) to prevent stack exhaustion attacks.
   - **LSP Framing**: Caps message payload sizes to 50MB and validates against integer overflow wrap-around (`content_len > SIZE_MAX - header_len`).
   - **Workspace Grep**: Automatically skips files exceeding 25MB to prevent memory exhaustion and UI thread locking.
   - **Large File Streaming**: Restricts individual line buffering to 10MB to avoid out-of-memory crashes on files lacking newlines.
   - **Persistent Undo Cache**: Caps deserialization counts (`count <= 100`, `num_lines <= 500,000`, `len <= 10MB`) wrapped in `try/catch` boundaries.
5. **Memory Safety & Null Pointer Defense**:
   - All line accesses within `IrisEditor` route through `GetLine()`, preventing null pointer dereferences on virtual/paged large file buffers.
   - Lua scripting engine balances and restores the Lua stack (`lua_settop`) on every evaluation to eliminate memory and stack leaks.

---

## 8. Continuous Integration

Automated CI is configured via `.github/workflows/ci.yml`:
* Matrix builds run on:
  - **Linux (`ubuntu-latest`)**: GCC and Clang builds with `make` and `cmake`, followed by `ctest`.
  - **Windows (`windows-latest`)**: Clang compilation via `build.ps1` and `cmake` build with `ctest`.
* PRs and branch commits must compile with zero errors and pass all tests before merging.
