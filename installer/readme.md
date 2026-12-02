# Iris

**Iris** is a fast, keyboard-friendly console text editor for Windows and Linux. Inspired by classic DEC/VMS editor ergonomics (including the LK201 **GOLD** key workflow and DCL-style command syntax), Iris pairs time-tested terminal productivity with modern features: rich syntax highlighting, multi-file buffers, split-screen editing, continuous crash journaling, atomic saves, and CLI pipeline integration.

---

## Highlights

- **Fast & Lightweight**: Native C++17 console application running on Windows and Linux (POSIX) with zero external dependencies beyond standard OS libraries.
- **Classic GOLD Key Workflow**: Emulates the LK201 `GOLD` (`F1`) key for fast two-stroke command execution without reaching for complicated modifier chords.
- **Command Prompt & DCL Abbreviations**: Built-in command line (`Ctrl+Z` or `ESC`) supporting prefix abbreviations (e.g., `EXI` for `EXIT`, `WR` for `WRITE`), tab completion, and command history.
- **Git Integration & Status Gutter (Tier 1)**: Live Git branch display in status bar (`[git:main]`), colored gutter change markers (`+` Added, `~` Modified, `_` Deleted), and instant unified diff generation (`DIFF`, `GOLD-Q`).
- **Workspace Project Grep (Tier 1)**: Interactive project search (`GREP <query>`, `Ctrl+Shift+F`, `GOLD-S`) scanning text files with instant result overlay and jump-to-location.
- **Visual LSP Diagnostics & Formatting (Tier 1)**: Live inline diagnostic indicators (`●` Error, `▲` Warning) in line gutters, and automated code formatting (`LSP FORMAT`).
- **Vertical & Horizontal Split Panes (Tier 2)**: Side-by-side vertical splitting (`SPLIT VERTICAL`, `GOLD-3`) with border separator (`│`) or horizontal splitting (`SPLIT HORIZONTAL`, `GOLD-7`), with independent buffer viewing and pane toggling (`OTHER`).
- **Bracket Pair Matching & Auto-Closing (Tier 2)**: Dynamic highlight for matching `()`, `[]`, `{}` pairs with customizable bracket color (`SET BRACKET_MATCH ON|OFF`), and automatic pair closing (`SET AUTO_CLOSE ON|OFF`).
- **24-bit TrueColor Themes (Tier 2)**: Full RGB 24-bit ANSI color schemes including `OneDark`, `Monokai`, `Dracula`, `Nord`, `Solarized`, `Gruvbox`, classic VMS themes, and user-defined Lua theme registration (`iris.set_theme(table)`).
- **Multi-Cursor Editing (Tier 3)**: Select next word occurrences with `Ctrl+D` or `GOLD-M`, simultaneously editing multiple code locations across lines.
- **Persistent Undo Across Sessions (Tier 3)**: Automatic serialization of undo history snapshots to companion cache files (`.undo`), allowing undo and redo past previous editor sessions.
- **Hex / Binary Inspection Mode (Tier 3)**: Built-in binary viewer (`HEX [file]`) displaying 16-byte hex dump columns with byte offsets and printable ASCII panel.
- **64-bit Chunked Large File Architecture (Tier 4)**: Instantaneous loading and navigation of 100MB+ files using windowed 64-bit offset indexing and copy-on-write virtual paging.
- **Continuous Crash Journaling**: Background journaling automatically writes recovery snapshots to `%LOCALAPPDATA%\CrossShell\iris\recovery` (Windows) or `$XDG_DATA_HOME/CrossShell/iris/recovery` (Linux) as you type, allowing seamless restoration via `RECOVER`.
- **Safe Atomic Saves**: Files are written through unique temporary files (`.iris.tmp.`) and flushed before replacing the target, automatically creating `.bak` backups and preserving original BOM and CRLF/LF line endings.
- **Column / Rectangular Selection**: Switch between standard stream selection and column block mode (`SET RECTANGLE ON`).
- **Embedded Lua 5.4 Scripting Engine**: Built-in cross-platform Lua 5.4 runtime for custom editor commands, dynamic macros, `init.lua` startup scripts, themes, and GOLD key bindings.
- **Keystroke Macros**: Record and replay editing macros with `LEARN` and `EXECUTE`.
- **Structured CLI & Piping**: Output execution summaries in JSON, CSV, or table format, or pipe status data to external commands with bounded timeouts.

---

## Supported Systems

Iris is officially supported and verified on:

- **Windows**:
  - Windows 10 / 11
  - Windows Server 2022 / 2025
- **Linux**:
  - Red Hat Enterprise Linux 10
  - Fedora 45
  - Oracle Linux 10
  - Azure Linux 4.0
  - PC/OpenLinux 4

---

## Quick Start

### Installation & Building

#### On Windows
Iris compiles with Clang on Windows (`x86_64-pc-windows-msvc` target).

- Using PowerShell:
  ```powershell
  .\src\build.ps1
  ```
- Using Command Prompt:
  ```cmd
  .\src\build.bat
  ```

#### On Linux / WSL
Iris compiles with `clang++` or `g++` on any modern Linux distribution:

- Using `make`:
  ```bash
  make
  ```
- Or using the build script:
  ```bash
  bash src/build.sh
  ```
- Or using CMake:
  ```bash
  cmake -B build && cmake --build build
  ```

The compiled binary will be placed in `bin\iris.exe` (Windows) or `bin/iris` (Linux). Add `bin` to your `PATH` or invoke it directly:
```bash
./bin/iris --help
```

---

## Basic Usage

### Launching Iris

```cmd
# Open a single file
iris notes.txt

# Open multiple files into separate buffers
iris src\iris.cpp src\iris_editor.cpp

# Open in read-only mode (prevents accidental modifications)
iris --read-only config.json

# Produce structured JSON output when the editor closes
iris --json notes.txt

# Pipe structured summary to an external utility upon exit
iris --pipe "python parse_result.py" notes.txt
```

### Essential Controls

| Key / Sequence | Action |
| --- | --- |
| `Ctrl+Z` or `ESC` | Open the **Command:** prompt |
| `Ctrl+W` | Quick save active buffer |
| `F1` (**GOLD**) | Arm the GOLD key modifier for the next keystroke |
| `F1` then `W` | Save / write buffer via GOLD |
| `F1` then `T` / `B` | Jump to **TOP** / **BOTTOM** of buffer |
| `F1` then `F` (or `F3`) | Repeat last search (**FINDNEXT**) |
| `Ctrl+PageUp` / `Ctrl+PageDown` | Switch between open file buffers |
| `Shift` + Arrow Keys | Select text range |
| `Ctrl+K` | Cut selection or current line to clipboard |
| `Ctrl+U` | Paste clipboard at cursor |
| `F1` then `H` | Open the interactive HELP manual |

### Common Commands

From the `Command:` prompt (`Ctrl+Z` or `ESC`):

- `OPEN filename` / `GET filename`: Open another file into a new buffer.
- `SAVE [filename]` / `WRITE [filename]`: Save the current buffer (or Save As new name).
- `DIFF`: Generate a unified diff of current changes against Git `HEAD` in `[DIFF]`.
- `GREP <query>`: Live search for text occurrences across all workspace files (`Ctrl+Shift+F`).
- `SPLIT [VERT|HORIZ]`: Split the display vertically (`GOLD-3`) or horizontally (`GOLD-7`).
- `OTHER`: Switch active editing pane in split mode (`GOLD-O`).
- `LSP FORMAT`: Format current buffer code using attached Language Server.
- `THEME <name>`: Switch color theme (`OneDark`, `Monokai`, `Dracula`, `Nord`, `Solarized`, `Gruvbox`, `Default`, etc.).
- `THEMES`: List all available 24-bit TrueColor and classic terminal themes.
- `HEX [filename]`: Toggle or open file in 16-column binary hex inspection mode.
- `SHOW BUFFERS` / `BUFFERS`: List open buffers.
- `BUFFER name`: Switch to an open buffer.
- `FIND text`: Search text in the active buffer.
- `REPLACE old new` / `REPLACE ALL old new`: Substitute text.
- `LUA code`: Execute inline Lua code directly in the editor environment.
- `DO script.lua`: Run an external Lua script file.
- `RECOVER`: Restore buffer from its crash journal.
- `EXIT`: Review and save modified buffers, then exit.
- `QUIT /FORCE`: Discard changes and quit immediately.

---

## Documentation

For a comprehensive guide covering all features, command syntaxes, preferences, keyboard shortcuts, and macro scripting, see:

- [user_guide.md](file:///E:/Github/Iris/user_guide.md)
- [developer_and_architecture_guide.md](file:///E:/Github/Iris/developer_and_architecture_guide.md)
- [example_init.lua](file:///E:/Github/Iris/example_init.lua)

---

## License

Iris is distributed under the BSD 3-Clause License. See [src/iris.cpp](file:///E:/Github/Iris/src/iris.cpp) for full license terms.
