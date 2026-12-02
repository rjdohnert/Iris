# Iris User Guide

Welcome to the **Iris** User Guide. Iris is a fast, ergonomic console text editor for Windows and Linux featuring classic LK201 GOLD-key bindings, modern syntax highlighting, multi-buffer management, and background crash recovery.

For architectural internals and developer documentation, see [developer_and_architecture_guide.md](file:///E:/Github/Iris/developer_and_architecture_guide.md).

---

## Table of Contents

1. [Introduction & Command-Line Invocation](#1-introduction--command-line-invocation)
2. [Editor Interface & Layout](#2-editor-interface--layout)
3. [The Command Prompt](#3-the-command-prompt)
4. [The GOLD Key (F1)](#4-the-gold-key-f1)
5. [Navigation & Cursor Movement](#5-navigation--cursor-movement)
6. [Editing Text & Modes](#6-editing-text--modes)
7. [Selection, Clipboard & Column Mode](#7-selection-clipboard--column-mode)
8. [Search & Replace](#8-search--replace)
9. [Working with Multiple Buffers](#9-working-with-multiple-buffers)
10. [Two-Window Split View](#10-two-window-split-view)
11. [Keystroke Macros (LEARN & EXECUTE)](#11-keystroke-macros-learn--execute)
12. [Bookmarks (Marks)](#12-bookmarks-marks)
13. [Syntax Highlighting & Languages](#13-syntax-highlighting--languages)
14. [Color Themes](#14-color-themes)
15. [File I/O, Atomic Saves & Backups](#15-file-io-atomic-saves--backups)
16. [Crash Recovery & Journaling](#16-crash-recovery--journaling)
17. [Configuration & Persistence](#17-configuration--persistence)
18. [Comprehensive Command Reference](#18-comprehensive-command-reference)

---

## 1. Introduction & Command-Line Invocation

Iris is started from the command prompt, PowerShell, or Windows Terminal.

### Command-Line Syntax

```text
iris [--read-only] [--json|--csv|--table] [--pipe COMMAND] [--] [FILE...]
iris --help
```

### Options

| Flag | Description |
| --- | --- |
| `--read-only`, `/READ_ONLY`, `/NOWRITE`, `-R` | Opens all files in read-only mode, disabling accidental in-memory modifications and writes. |
| `--json`, `/JSON` | Outputs an execution summary formatted as JSON when Iris closes. Example: `{"status":"completed","files":2}`. |
| `--csv`, `/CSV` | Outputs a two-line CSV summary (`status,files`). |
| `--table`, `/TABLE` | Outputs a tab-delimited summary table (`STATUS\tFILES`). |
| `--pipe COMMAND`, `/PIPE COMMAND` | Executes `COMMAND` and streams the structured summary directly to its standard input on exit (bounded by a 120-second timeout). |
| `--` | Ends command-line option processing. Any subsequent arguments are treated as literal file paths (useful for file names starting with a hyphen). |
| `--help`, `/HELP`, `/?`, `-H` | Displays command-line usage information and exits. |

### Invocation Examples

```cmd
# Open a single file for editing
iris report.txt

# Open several source files in separate buffers
iris src\iris.cpp src\iris_editor.cpp src\iris_types.h

# Open in read-only inspection mode
iris --read-only C:\Windows\System32\drivers\etc\hosts

# Open a file whose name begins with a dash
iris -- -special-filename.txt

# Integrate with automated scripts: pipe exit summary into a parser
iris --json --pipe "python parse_session.py" notes.txt
```

---

## 2. Editor Interface & Layout

When Iris launches, your console displays:

1. **Header / Buffer Bar (Top)**:
   - Displays the current buffer name, active modification state (`*` for unsaved changes), read-only flag (`[RO]`), current line and column numbers, search direction (`[Fwd]` / `[Rev]`), and edit mode (`[Ins]` / `[Ovr]`).
2. **Text Viewport**:
   - Displays the buffer contents with syntax highlighting and line numbers (if enabled).
3. **Window Divider (in Split Mode)**:
   - Separates the top and bottom editing viewports when split screen is active.
4. **Status / Message Line (Bottom)**:
   - Displays notifications, diagnostic messages (e.g. `%IRIS-I-JOURNAL`), or the active `Command:` prompt.

---

## 3. The Command Prompt

Press **`Ctrl+Z`** or **`ESC`** at any time to open the **Command:** prompt at the bottom of the screen.

### Features

- **DCL-Style Abbreviations**: Any unambiguous command prefix is accepted. For example:
  - `EXI` $\rightarrow$ `EXIT`
  - `WR` $\rightarrow$ `WRITE`
  - `REPL` $\rightarrow$ `REPLACE`
  - `SH BUF` $\rightarrow$ `SHOW BUFFERS`
- **History Navigation**: Use the **Up Arrow** and **Down Arrow** keys to cycle through previously executed commands.
- **Tab Completion**: Press **Tab** to auto-complete command keywords and file system paths.
- **Dismissing**: Press `ESC` or `Ctrl+C` while on an empty command line to return directly to editing.

---

## 4. The GOLD Key (F1)

Iris emulates the **GOLD** (`PF1`) key made famous by the LK201 keyboard on DEC terminals.

### How it Works

1. Press **`F1`** once to arm the GOLD key. The status bar indicates `GOLD`.
2. Press the desired command key. The action executes immediately, and GOLD automatically disarms.
3. If you press **`F1`** by mistake, press **`F1`** again to cancel.

### GOLD Key Reference Table

| GOLD Sequence | Action | Description |
| --- | --- | --- |
| `F1` then `T` | **TOP** | Jump cursor to the very beginning of the buffer. |
| `F1` then `B` | **BOTTOM** | Jump cursor to the very end of the buffer. |
| `F1` then `F` | **FINDNEXT** | Repeat the most recent search in the current direction. |
| `F1` then `L` | **GOTO LINE** | Open the Command prompt pre-filled with `GOTO `. |
| `F1` then `U` | **UNDO** | Undo the most recent edit. |
| `F1` then `Y` | **REDO** | Redo the most recently undone edit. |
| `F1` then `W` | **WRITE** | Save the active buffer to disk. |
| `F1` then `R` | **REMOVE** | Cut selection (or current line if nothing selected) to clipboard. |
| `F1` then `P` | **PASTE** | Paste clipboard contents at cursor position. |
| `F1` then `D` | **DELETE CHAR** | Delete one character in current direction (Forward = Del, Reverse = Backspace). |
| `F1` then `J` | **FILL** | Reformat/rewrap the paragraph under the cursor between margins. |
| `F1` then `K` | **LEARN** | Start recording a keystroke macro (or stop if recording). |
| `F1` then `E` | **EXECUTE** | Replay the recorded keystroke macro. |
| `F1` then `2` | **SPLIT** | Toggle two-window split screen. |
| `F1` then `9` | **OTHER UP** | Scroll the inactive split window upward. |
| `F1` then `0` | **OTHER DOWN**| Scroll the inactive split window downward. |
| `F1` then `.` | **SELECT** | Drop a selection anchor at the cursor. |
| `F1` then `A` | **INSERT/OVER**| Toggle between Insert and Overstrike modes. |
| `F1` then `C` | **DIRECTION** | Toggle search direction between Forward and Reverse. |
| `F1` then `H` | **HELP** | Display the interactive built-in manual. |

---

## 5. Navigation & Cursor Movement

| Key | Description |
| --- | --- |
| `Up` / `Down` / `Left` / `Right` | Move cursor by single cell. |
| `Ctrl+Left` / `Ctrl+Right` | Jump cursor backward / forward by word. |
| `Ctrl+Up` / `Ctrl+Down` | Jump cursor backward / forward by paragraph. |
| `Home` / `End` | Jump to beginning / end of the current line. |
| `Page Up` / `Page Down` | Scroll viewport up / down by screen page. |
| Command: `TOP` | Move cursor to line 1, column 1. |
| Command: `BOTTOM` | Move cursor to end of the file. |
| Command: `GOTO LINE <n>` | Jump directly to line number `<n>`. |
| Mouse Left Click | Click anywhere in the text to position the cursor. |
| Mouse Wheel Up / Down | Scroll the text viewport smoothly. |

---

## 6. Editing Text & Modes

### Insert vs. Overstrike Mode

- In **Insert** mode (default), typed characters are inserted at the cursor position.
- In **Overstrike** mode, typed characters overwrite characters under the cursor.
- Toggle with `Ctrl+A`, `F1 then A`, or via commands:
  ```text
  SET INSERT
  SET OVERSTRIKE
  ```

### Indentation and Margins

- **Tab**: Inserts indentation up to the next tab stop (default 4 columns, customizable via `SET TAB WIDTH <1-16>`).
- **Indenting Selected Blocks**:
  - `Ctrl+Tab`: Indent highlighted lines by one tab width.
  - `Ctrl+Shift+Tab`: Outdent highlighted lines by one tab width.
- **Auto Indent**: Automatically copies the indentation of the previous line when pressing Enter. Toggle with:
  ```text
  SET AUTO INDENT ON
  SET AUTO INDENT OFF
  ```
- **Margins & Paragraph Fill**:
  Set the margins and rewrap text:
  ```text
  SET LEFT MARGIN 1
  SET RIGHT MARGIN 80
  FILL
  ```
  `FILL` (or `F1 then J`) wraps the current paragraph neatly within the defined margins.

---

## 7. Selection, Clipboard & Column Mode

### Selecting Text

- **Using the Keyboard**: Hold `Shift` while using arrow keys, `Home`, `End`, `Page Up`, or `Page Down`.
- **Using the GOLD Anchor**: Press `F1 then .` or execute `SELECT` at the command prompt to mark the start anchor, then navigate to the end point.
- **Using the Mouse**: Left-click and drag across the text.

### Cut, Copy, and Paste

Iris integrates directly with the system clipboard (Win32 clipboard on Windows; OSC 52 terminal sequences and `wl-copy`/`xclip` on Linux):

- **Copy**: Command `COPY`. Copies selection (or the current line if no selection is active) to the Windows clipboard.
- **Cut**: `Ctrl+K`, `F1 then R`, or command `CUT` / `REMOVE`.
- **Paste**: `Ctrl+U`, `F1 then P`, or command `PASTE` / `INSERT HERE`.

### Column / Rectangular Selection

To select columnar blocks of text (vertical rectangles) instead of streaming lines:

```text
SET RECTANGLE ON
```

Move the cursor or drag with the mouse to select a rectangular box of characters. To return to normal stream selection:

```text
SET RECTANGLE OFF
```

---

## 8. Search & Replace

### Searching

To initiate a search:

```text
FIND search_term
```

- If `search_term` contains spaces, enclose it in quotes: `FIND "hello world"`.
- Press **`F3`**, `F1 then F`, or execute `FINDNEXT` / `NEXT` to jump to the next occurrence.
- Search respects the current direction:
  - `SET FORWARD`: Searches downward from the cursor.
  - `SET REVERSE`: Searches upward from the cursor.
  - Toggle direction with `F1 then C`.

### Case & Word Matching

```text
SET CASE ON      # Case-sensitive search
SET CASE OFF     # Case-insensitive search (default)

SET WORD ON      # Match whole words only
SET WORD OFF     # Match partial substrings (default)
```

### Replacing Text

- Replace next match from cursor:
  ```text
  REPLACE old_text new_text
  ```
- Replace all occurrences throughout the current buffer:
  ```text
  REPLACE ALL old_text new_text
  ```
- Quotes are supported for terms with whitespace:
  ```text
  REPLACE "foo bar" "baz qux"
  REPLACE ALL "TODO" ""
  ```
- `SUBSTITUTE` is accepted as an alias for `REPLACE`.

---

## 9. Working with Multiple Buffers

Iris supports having multiple files open concurrently in memory.

### Buffer Management Commands

| Command | Shortcut | Description |
| --- | --- | --- |
| `OPEN <path>` / `GET <path>` | — | Loads `<path>` into a new buffer (or switches to it if already open). |
| `SHOW BUFFERS` / `BUFFERS` | — | Lists all currently open buffers with their line counts and modification states. |
| `BUFFER <name>` | — | Switches active focus to buffer named `<name>`. |
| — | `Ctrl+PageUp` | Switch to the previous open buffer. |
| — | `Ctrl+PageDown` | Switch to the next open buffer. |
| `CLOSE` | — | Closes the active buffer. If modifications exist, prompts for confirmation. |
| `CLOSE /FORCE` | — | Closes the buffer immediately, discarding unsaved edits. |
| `RELOAD` / `REVERT` | — | Reloads the active buffer from disk. Warns if buffer has unsaved changes. |
| `RELOAD /FORCE` | — | Discards unsaved edits and reloads the file from disk. |

---

## 10. Two-Window Split View

Iris can divide the screen horizontally into two viewports, allowing you to view and compare two different parts of the same buffer simultaneously.

- **Toggle Split View**:
  Execute `SPLIT` or `SET SPLIT ON` / `SET SPLIT OFF`, or press `F1 then 2`.
- **Scroll Inactive Viewport**:
  - `F1 then 9`: Scroll the other window up without moving your current cursor.
  - `F1 then 0`: Scroll the other window down.

---

## 11. Keystroke Macros (LEARN & EXECUTE)

Repetitive editing sequences can be recorded and replayed effortlessly:

1. **Start Recording**: Press `F1 then K` or enter `LEARN` at the Command prompt. The message line displays `Learning...`.
2. **Perform Edits**: Type the keystrokes you want recorded (navigation, insertions, deletions, replacements).
3. **Stop Recording**: Press `F1 then K` or enter `LEARN` again.
4. **Replay Macro**: Press `F1 then E` or enter `EXECUTE` to replay the macro sequence at the current cursor position.

---

## 12. Bookmarks (Marks)

Marks let you tag lines and return to them instantly.

- **Set Mark**: `MARK mark_name`
- **Jump to Mark**: `GOTO MARK mark_name`
- **List Marks**: `SHOW MARKS`

Marks are stored per-buffer and adjust dynamically as lines are inserted or deleted above them.

---

## 13. Syntax Highlighting & Languages

Iris features syntax highlighting with keyword, string, comment, directive, type, and numeric tokenization.

### Supported Languages

- **C / C++**: `c`, `cpp`, `cxx`, `cc`
- **Python**: `py`, `python`
- **JavaScript**: `js`, `javascript`
- **Java**: `java`
- **PowerShell**: `ps1`, `powershell`
- **Batch**: `bat`, `cmd`
- **Shell**: `sh`, `bash`, `zsh`, `fish`
- **Swift**: `swift`
- **Kotlin**: `kt`, `kotlin`
- **Fortran**: `f`, `f90`, `fortran`
- **COBOL**: `cob`, `cbl`, `cobol`
- **Pascal**: `pas`, `pascal`
- **BASIC**: `bas`, `basic`
- **Plain Text**: `plain`, `text`, `none`

### Controls

- Iris automatically detects language based on file extension.
- Override language for active buffer:
  ```text
  SET LANGUAGE python
  SET LANGUAGE cpp
  SET LANGUAGE plain
  ```
- Toggle syntax colors globally:
  ```text
  SET HIGHLIGHT ON
  SET HIGHLIGHT OFF
  ```
- Toggle line numbers:
  ```text
  SET LINE NUMBERS ON
  SET LINE NUMBERS OFF
  ```

---

## 14. Color Themes

Iris provides several themes for the status bar and window dividers:

```text
THEME <name>
```

Available themes:
- `default`: Native terminal reverse video.
- `black`: Clean high-contrast dark theme.
- `orange`: Amber console styling.
- `green`: Classic phosphor terminal green.
- `red`: Crimson highlight theme.
- `blue`: Cool cobalt theme.
- `pink`: Magenta accent theme.

---

## 15. File I/O, Atomic Saves & Backups

Iris protects against data corruption during disk operations:

1. **Atomic File Writes**:
   When saving (`Ctrl+W`, `F1 then W`, or `SAVE`), Iris writes to a unique temporary sibling file (e.g., `.filename.iris.tmp.UUID`) and flushes disk buffers before replacing the target file.
2. **Automatic `.bak` Backup**:
   An existing target file is safely preserved as `filename.bak` prior to overwriting.
3. **Format Preservation**:
   Iris detects and preserves UTF-8 Byte Order Marks (BOM), trailing newlines, and line break conventions (CRLF on Windows, LF on Unix).
4. **Save As**:
   ```text
   SAVE backup\notes-v2.txt
   WRITE report-final.md
   ```
   Specifying a path with `SAVE` or `WRITE` creates the new file and updates the buffer's active file name.

---

## 16. Crash Recovery & Journaling

Iris features background crash resilience:

- **Continuous Journaling**: While editing, Iris writes serialized snapshots of modified buffers to:
  - On Windows: `%LOCALAPPDATA%\CrossShell\iris\recovery\<hash>.jnl`
  - On Linux: `$XDG_DATA_HOME/CrossShell/iris/recovery/<hash>.jnl` (or `~/.local/share/CrossShell/iris/recovery/<hash>.jnl`)
- **Journal Detection**: If Iris or your system terminates unexpectedly, the next time you open the file Iris detects the journal and displays:
  ```text
  %IRIS-I-JOURNAL, Journal file found for myfile.txt; type RECOVER to restore
  ```
- **Restoring**: Execute `RECOVER` at the `Command:` prompt. The buffer contents are replaced with the journaled state.
- **Clean Exit**: When you exit cleanly and save your changes, journal files are automatically removed.

---

## 17. Configuration & Persistence

User preferences are automatically preserved in:

- **Windows**: `%LOCALAPPDATA%\CrossShell\iris.ini`
- **Linux**: `$XDG_DATA_HOME/CrossShell/iris.ini` (or `~/.local/share/CrossShell/iris.ini`)

### Stored Settings

- `tab_width`: Active tab stop column interval.
- `case_sensitive`: Default search case behavior.
- `whole_word`: Default search word-boundary behavior.
- `line_numbers`: Display of line numbers (`1` or `0`).
- `highlight`: Syntax coloring state (`1` or `0`).
- `wrap`: Visual line wrapping mode (`1` or `0`).
- `theme`: Preferred status bar theme name.

Settings are saved automatically upon exit and loaded on startup.

---

## 18. Lua 5.4 Scripting Engine

Iris embeds the official Lua 5.4 runtime directly into the executable on both Windows and Linux, enabling programmable automation, custom commands, and custom GOLD key bindings without needing any external DLLs or packages.

### Commands

- `LUA <code_str>`: Execute inline Lua code directly in Iris.
  ```text
  Command: LUA iris.set_message("Hello from Lua!")
  Command: LUA iris.insert_text("Generated Header\n================")
  ```
- `DO <script.lua>` or `LUAFILE <script.lua>`: Execute an external Lua script file.
  ```text
  Command: DO format_table.lua
  ```

### Startup Initialization (`init.lua`)

Iris automatically searches for and loads an `init.lua` script on launch from the following standard locations:

- **Current Workspace**: `./init.lua`
- **Windows User Configuration**:
  - `%LOCALAPPDATA%\CrossShell\init.lua`
  - `%LOCALAPPDATA%\Iris\init.lua`
  - `%USERPROFILE%\.iris\init.lua`
- **Linux User Configuration**:
  - `$XDG_CONFIG_HOME/iris/init.lua` (or `~/.config/iris/init.lua`)
  - `~/.iris/init.lua`

### Iris Lua API Reference

The global `iris` table provides complete access to the editor state and buffers:

| Function | Description |
| --- | --- |
| `iris.execute(cmd)` | Executes an Iris editor command string (e.g. `iris.execute("FIND text")`). |
| `iris.set_message(msg)` | Sets the editor status/message line. |
| `iris.get_line_count()` | Returns the total number of lines in the active buffer. |
| `iris.get_line(n)` | Returns the text of line `n` (1-based index). |
| `iris.set_line(n, text)` | Replaces the text of line `n`. |
| `iris.insert_line(n, text)` | Inserts a new line at position `n`. |
| `iris.delete_line(n)` | Deletes line `n`. |
| `iris.insert_text(text)` | Inserts text at the current cursor position (handles multi-line). |
| `iris.get_cursor()` | Returns current cursor position as two numbers: `line, col` (1-based). |
| `iris.set_cursor(line, col)` | Moves cursor to line and column (1-based). |
| `iris.get_buffer_name()` | Returns active buffer name (e.g. `MAIN`). |
| `iris.get_filename()` | Returns active file path. |
| `iris.get_selection()` | Returns `text, s_line, s_col, e_line, e_col` (or `nil` if no selection). |
| `iris.register_command(name, fn)` | Registers a custom command callable from the Command prompt. |
| `iris.bind_gold(key, fn_or_cmd)` | Binds a key after `GOLD` (`F1`) to a Lua function or command string. |
| `iris.print(...)` | Prints formatted text to the Iris status/message bar. |

### Example: Defining Custom Commands & GOLD Keys in `init.lua`

```lua
-- Register a custom command 'GREET'
iris.register_command("GREET", function(args)
    local name = (args ~= "") and args or "Developer"
    iris.insert_text("-- Greeting:\nprint('Hello, " .. name .. "!')\n")
    iris.set_message("Inserted greeting for " .. name)
end)

-- Register a custom command 'WRAPBOX' to surround selection with a comment box
iris.register_command("WRAPBOX", function()
    local text = iris.get_selection()
    if text then
        local box = "/* " .. text .. " */"
        iris.insert_text(box)
    else
        iris.set_message("No text selected")
    end
end)

-- Bind GOLD then 'G' to a custom Lua function
iris.bind_gold("G", function()
    local l, c = iris.get_cursor()
    iris.set_message(string.format("Line: %d, Column: %d, Total lines: %d", l, c, iris.get_line_count()))
end)

-- Bind GOLD then 'X' to an editor command
iris.bind_gold("X", "SPLIT")
```

---

## 19. Interactive Fuzzy File & Buffer Picker

Iris features an interactive, high-speed fuzzy finder powered by smart substring matching, consecutive character weighting, and word-boundary scoring.

### Shortcuts & Triggers

| Key / Command | Action |
| --- | --- |
| `Ctrl+P` (or `F1 then O`) | Opens fuzzy file picker across current workspace. |
| `Ctrl+B` | Opens fuzzy buffer picker across currently open buffers. |
| `FIND FILE` / `FUZZY` | Command prompt trigger for file finder. |
| `FIND BUFFER` / `FUZZY BUFFERS` | Command prompt trigger for buffer switcher. |

### Fuzzy Picker Controls

- **Filter**: Type any characters to filter files or buffers in real time.
- **Navigate**: Press `Up` / `Down` arrows to navigate through matching candidates.
- **Open / Select**: Press `Enter` to open the highlighted file or switch to the buffer.
- **Cancel**: Press `Escape`, `Ctrl+Z`, or `Ctrl+C` to close the picker.

---

## 20. Language Server Protocol (LSP) Client

Iris includes a built-in JSON-RPC Language Server Protocol (LSP) client capable of communicating over standard I/O pipes with modern language servers such as `clangd`, `pylsp`, `rust-analyzer`, `gopls`, or `typescript-language-server`.

### Commands

| Command | Description |
| --- | --- |
| `LSP START <cmd>` | Starts a language server process (e.g. `LSP START clangd` or `LSP START pylsp`). |
| `LSP STOP` | Stops the running language server. |
| `LSP STATUS` | Displays whether the language server is running and its command line. |
| `LSP HOVER` (or `F1 then H`) | Requests hover documentation for the symbol under the cursor. |
| `LSP GOTO` (or `F1 then G`) | Jumps directly to symbol definition, opening target file if needed. |
| `LSP NEXT` (or `F1 then N`) | Cycles to the next diagnostic error or warning in the active file. |

### Status Bar Diagnostic Indicators

When an LSP server is active, Iris continuously receives diagnostic notifications from the server and displays error/warning counts in the status line:
```text
Buffer: MAIN (src/iris.cpp;1) [C/C++] | Write | Insert | Forward | Ln 42/120, Col 1 | LSP [E:0 W:2]
```

### Lua LSP API

The embedded Lua engine provides programmatic control over the LSP client:
- `iris.lsp_start("clangd")`: Starts the language server.
- `iris.lsp_stop()`: Stops the language server.
- `iris.lsp_is_running()`: Returns `true` if active.
- `iris.lsp_hover()`: Queries hover info.
- `iris.lsp_goto()`: Jumps to definition.
- `iris.lsp_next_diagnostic()`: Navigates to next diagnostic.

---

## 21. Comprehensive Command Reference

Commands can be entered at the `Command:` prompt (`Ctrl+Z` or `ESC`). All commands support DCL-style prefix abbreviations.

| Command | Arguments | Aliases | Description |
| --- | --- | --- | --- |
| `HELP` | — | — | Displays the interactive full-screen help manual. |
| `FUZZY` | `[BUFFERS]` | `FIND FILE` | Opens interactive fuzzy file or buffer picker (`Ctrl+P` / `Ctrl+B`). |
| `LSP` | `START\|STOP\|STATUS\|HOVER\|GOTO\|NEXT\|FORMAT` | — | Controls built-in Language Server Protocol client. |
| `DIFF` | — | — | Generates unified diff of current buffer changes against git HEAD in `[DIFF]`. |
| `GREP` | `<query>` | — | Live project search scanning workspace files (`Ctrl+Shift+F` / `GOLD-S`). |
| `HEX` | `[path]` | — | Toggles or opens file in 16-column binary hex inspection mode. |
| `THEMES` | — | — | Lists all available 24-bit TrueColor and classic terminal themes. |
| `OTHER` | — | `OTHER_WINDOW` | Switches active pane in split-screen mode (`GOLD-O`). |
| `LUA` | `<code_str>` | — | Executes inline Lua code string. |
| `DO` | `<script.lua>` | `LUAFILE` | Executes an external Lua script file. |
| `OPEN` | `<path>` | `GET`, `INCLUDE` | Opens `<path>` in a new or existing buffer. |
| `SAVE` | `[path]` | `WRITE` | Saves active buffer, optionally to a new path. |
| `SHOW BUFFERS` | — | `BUFFERS` | Lists all open buffers with modify states and line counts. |
| `BUFFER` | `<name>` | — | Switches to open buffer named `<name>`. |
| `CLOSE` | `[/FORCE]` | — | Closes current buffer. `/FORCE` discards unsaved edits. |
| `RELOAD` | `[/FORCE]` | `REVERT` | Reloads active file from disk. `/FORCE` discards unsaved edits. |
| `TOP` | — | — | Moves cursor to top of current buffer. |
| `BOTTOM` | — | — | Moves cursor to bottom of current buffer. |
| `GOTO LINE` | `<n>` | `LINE <n>` | Jumps directly to line `<n>`. |
| `MARK` | `<name>` | — | Sets a named bookmark at the current line. |
| `GOTO MARK` | `<name>` | — | Jumps to previously defined bookmark `<name>`. |
| `SHOW MARKS` | — | — | Displays all bookmarks defined in active buffer. |
| `FIND` | `<string>` | — | Searches for `<string>` in active direction. |
| `FINDNEXT` | — | `NEXT` | Repeats last search in active direction. |
| `REPLACE` | `<old> <new>` | `SUBSTITUTE` | Replaces next occurrence of `<old>` with `<new>`. |
| `REPLACE ALL` | `<old> <new>` | `SUBSTITUTE ALL` | Replaces every occurrence of `<old>` with `<new>` in buffer. |
| `SELECT` | — | — | Sets text selection anchor at cursor position. |
| `COPY` | — | — | Copies selection or active line to Windows clipboard. |
| `CUT` | — | `REMOVE` | Cuts selection or active line to Windows clipboard. |
| `PASTE` | — | `INSERT HERE` | Pastes Windows clipboard text at cursor. |
| `UNDO` | — | — | Undoes the last edit. |
| `REDO` | — | — | Redoes the last undone edit. |
| `FILL` | — | — | Reformats and rewraps paragraph at cursor to margins. |
| `SPLIT` | `[VERT\|HORIZ]` | — | Toggles split screen (vertical or horizontal). |
| `LEARN` | — | — | Starts or stops recording a keystroke macro. |
| `EXECUTE` | — | — | Replays the recorded keystroke macro. |
| `RECOVER` | — | — | Restores buffer content from its crash recovery journal. |
| `THEME` | `<name>` | — | Sets color theme (`OneDark`, `Monokai`, `Dracula`, `Nord`, `Solarized`, `Gruvbox`, etc.). |
| `SET AUTO CLOSE` | `ON \| OFF` | — | Enables or disables automatic bracket pair closing. |
| `SET BRACKET MATCH` | `ON \| OFF` | — | Enables or disables matching bracket pair highlighting. |
| `SET PERSISTENT UNDO` | `ON \| OFF` | — | Enables or disables session persistent undo caching. |
| `SET INSERT` | — | — | Sets editing mode to Insert. |
| `SET OVERSTRIKE` | — | — | Sets editing mode to Overstrike (overwrite). |
| `SET FORWARD` | — | — | Sets search direction downward (forward). |
| `SET REVERSE` | — | — | Sets search direction upward (backward). |
| `SET CASE` | `ON \| OFF` | — | Enables or disables case-sensitive search. |
| `SET WORD` | `ON \| OFF` | — | Enables or disables whole-word matching. |
| `SET LINE NUMBERS` | `ON \| OFF` | — | Shows or hides line numbers in viewport. |
| `SET HIGHLIGHT` | `ON \| OFF` | — | Enables or disables syntax highlighting. |
| `SET WRAP` | `ON \| OFF` | — | Enables or disables visual line wrapping. |
| `SET RECTANGLE` | `ON \| OFF` | — | Toggles column/rectangular selection mode. |
| `SET TAB WIDTH` | `<1-16>` | — | Sets tab-stop width (default: 4). |
| `SET LEFT MARGIN` | `<n>` | — | Sets left margin column for indent and FILL. |
| `SET RIGHT MARGIN`| `<n>` | — | Sets right margin column for FILL wrapping. |
| `SET AUTO INDENT` | `ON \| OFF` | — | Enables or disables automatic indentation. |
| `SET LANGUAGE` | `<name>` | — | Sets syntax highlighting language rules. |
| `SET SPLIT` | `ON \| OFF` | — | Enables or disables split window view. |
| `EXIT` | — | `EX` | Prompts to save modified buffers (Y/N) and exits. |
| `QUIT` | `[/FORCE]` | `Q` | Exits immediately. Fails if unsaved edits exist unless `/FORCE` is given. |

---

## 22. Advanced Power Features (Tiers 1–4)

### Git Integration & Diff Viewer (Tier 1)
- **Live Branch Indicator**: Automatically detects `.git` repositories and displays `[git:branch]` in the status bar without invoking external processes.
- **Git Gutter Markers**: In the line number margin, lines modified since `HEAD` are marked with `~` (amber), added lines with `+` (green), and deletions with `_` (red).
- **Quick Unified Diff (`DIFF`, `GOLD-Q`)**: Generates unified diff format against git `HEAD` and opens it in read-only buffer `[DIFF]`.

### Workspace Project Grep (Tier 1)
- **Fast Content Search (`GREP <query>`, `Ctrl+Shift+F`, `GOLD-S`)**: Recursively scans text files in the project workspace, ignoring build artifacts and VCS folders.
- **Interactive Match Picker**: Displays file path, line number, and content preview with live interactive selection and Enter to jump directly to match.

### Visual LSP Inline Diagnostics & Formatting (Tier 1)
- **Inline Gutter Indicators**: Renders `●` in red for errors and `▲` in yellow for warnings directly in the margin.
- **Automated Formatting (`LSP FORMAT`)**: Dispatches `textDocument/formatting` to active language server, atomically applying returned text edits with full undo support.

### Vertical Split Panes (Tier 2)
- **Side-by-Side Viewing (`SPLIT VERTICAL`, `GOLD-3`)**: Subdivides screen horizontally into two side-by-side editing viewports divided by a vertical border (`│`).
- **Pane Navigation (`OTHER`, `GOLD-O`)**: Toggle active cursor and editing between primary and secondary split panes.

### Bracket Pair Matching & Auto-Closing (Tier 2)
- **Dynamic Matching**: Automatically highlights matching bracket pairs `()`, `[]`, `{}` when cursor is positioned on either bracket.
- **Auto-Closing (`SET AUTO_CLOSE ON`)**: Automatically inserts closing pair when typing `(`, `[`, `{`, `"`, `'`, and steps forward over existing closing character when typed.

### 24-bit TrueColor Themes (Tier 2)
- **TrueColor Rendering**: Supports 24-bit RGB ANSI terminal sequences (`\x1b[38;2;R;G;Bm`).
- **Predefined Themes**: `OneDark`, `Monokai`, `Dracula`, `Nord`, `Solarized`, `Gruvbox`, `Default`, and classic VMS colors.
- **Lua Theme API**: Define custom themes from Lua scripts via `iris.set_theme({ keyword = "#c678dd", ... })`.

### Multi-Cursor Editing (Tier 3)
- **Occurrence Selection (`Ctrl+D`, `GOLD-M`)**: Selects the word at cursor, or searches and adds the next occurrence as a secondary cursor.
- **Simultaneous Typing & Editing**: Characters typed, backspaces, and deletions are dispatched across all active cursors in parallel. Press `ESC` or arrow keys to collapse to single cursor.

### Persistent Undo Across Sessions (Tier 3)
- **Session Continuity**: Buffer undo histories are serialized to companion `.undo` cache files upon save and restored on next open, allowing undoing past previous editor sessions.

### Binary / Hex Inspection Mode (Tier 3)
- **Hex View (`HEX [path]`)**: Formats binary bytes in 16-column hex dump rows with byte offset prefix and ASCII sidebar panel.

### 64-bit Chunked Large File Architecture (Tier 4)
- **Virtual Page Streaming**: Files exceeding 25MB are opened using windowed 64-bit line offset scanning and LRU line chunking, loading and scrolling 100MB+ files smoothly with negligible memory overhead.
