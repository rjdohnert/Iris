<img width="698" height="372" alt="940978722_17998593288105969_170022418473146039_n" src="https://github.com/user-attachments/assets/6401e294-df27-4adc-bc49-cada5228544d" />

# Iris

Interactive Revision and Input System

Iris is a fast, keyboard-friendly console text editor for Windows and Linux.
It combines classic DEC/VMS editing conventions with modern terminal features:

- LK201-style **GOLD** key commands
- DCL-style commands and abbreviations
- Syntax highlighting and multiple buffers
- Vertical and horizontal split panes
- Git status, workspace search, and unified diffs
- Language Server Protocol (LSP) integration
- Lua 5.4 scripting and custom themes
- Large-file paging and 64-bit file offsets
- Crash journaling and atomic, recoverable saves

## Contents

- [Supported systems](#supported-systems)
- [Quick start](#quick-start)
- [Installing Iris](#installing-iris)
- [Building from source](#building-from-source)
- [Running Iris](#running-iris)
- [Basic commands](#basic-commands)
- [Documentation](#documentation)
- [Testing](#testing)
- [Contributing](#contributing)
- [License](#license)

## Supported Systems

Iris is supported on the following x64 operating systems.

### Windows

| System                | Editions                                  |
|-----------------------|-------------------------------------------|
| Windows 10            | Desktop                                   |
| Windows 11            | Desktop                                   |
| Windows Server 2019   | Desktop experience and Server Core        |
| Windows Server 2022   | Desktop experience and Server Core        |
| Windows Server 2025   | Desktop experience and Server Core        |

Iris can run in Command Prompt, PowerShell, Windows Terminal, or another
ANSI-capable Windows console.

### Linux

| Distribution              | Supported release |
|---------------------------|-------------------|
| AzureLinux                | 4                 |
| PC/OpenLinux              | 4                 |
| Red Hat Enterprise Linux  | 10                |
| Oracle Linux              | 10                |
| Fedora                    | 45                |

The Linux build is a native POSIX console application. Use a terminal that
supports standard ANSI cursor and color sequences.

## Quick Start

### Prebuilt Windows release

1. Download `iris-7.6.1-windows-x64.zip` from the repository's.
2. Extract the archive.
3. Open Command Prompt or PowerShell.
4. Change to the extracted directory and run Iris:

   ```powershell
   cd .\bin
   iris.exe
   ```

To open a file:

```powershell
iris.exe C:\path\to\file.txt
```

To build and install it locally instead, follow [Building from source](#building-from-source).

## Installing Iris

### Windows installation

The Windows installer scripts are available in the [`installer/`](installer/) directory.

From PowerShell:

```powershell
Set-ExecutionPolicy -Scope Process Bypass
.\installer\install.ps1
```

To uninstall:

```powershell
.\installer\uninstall.ps1
```

Use PowerShell help for installation scope and additional options:

```powershell
Get-Help .\installer\install.ps1 -Detailed
```

### Linux installation

Build Iris on the target system, then copy the executable into a directory
in your `PATH`:

```bash
make
sudo install -m 0755 bin/iris /usr/local/bin/iris
```

An RPM package specification is provided in
[`Linux/iris.spec`](Linux/iris.spec) for RPM-based distributions.

### RPM package

Iris also provides an RPM package specification for Azure Linux 4 and other
RPM-based distributions.

To build the package, install the RPM build tools and development packages,
then create a source archive and build it with `rpmbuild`:

```bash
mkdir -p ~/rpmbuild/{BUILD,BUILDROOT,RPMS,SOURCES,SPECS,SRPMS}

git archive --format=tar.gz \
  --prefix=iris-7.6.1/ \
  HEAD > ~/rpmbuild/SOURCES/iris-7.6.1.tar.gz

cp Linux/iris.spec ~/rpmbuild/SPECS/iris.spec
rpmbuild -ba ~/rpmbuild/SPECS/iris.spec
```

Install the resulting package for your system architecture:

```bash
sudo rpm -Uvh ~/rpmbuild/RPMS/*/iris-7.6.1-*.rpm
```

Remove Iris with:

```bash
sudo rpm -e iris
```

## Building from Source

### Requirements

- C++17 compiler
- C compiler
- Make or CMake

Clang or GCC is recommended on Linux. Clang is recommended for the Windows
build scripts.

### Windows build

PowerShell:

```powershell
.\src\build.ps1
```

Command Prompt:

```cmd
.\src\build.bat
```

The executable is written to `bin\iris.exe`.

### Linux build

Using Make:

```bash
make
```

Using the build script:

```bash
bash src/build.sh
```

Using CMake:

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build
```

The executable is written to `bin/iris`.

To use a specific compiler:

```bash
make CC=gcc CXX=g++
```

## Running Iris

Open a file:

```bash
iris file.txt
```

Open multiple files:

```bash
iris src/main.cpp src/main.h
```

Open a file without allowing writes:

```bash
iris --read-only config.txt
```

Request command-line help:

```bash
iris --help
```

Common output and automation options include:

```bash
iris --json file.txt
iris --csv file.txt
iris --table file.txt
iris --pipe "python process_result.py" file.txt
```

## Basic Commands

Press `Ctrl+Z` or `Esc` to open the command prompt.

| Command                            | Purpose                       |
|------------------------------------|-------------------------------|
| `OPEN file.txt` or `GET file.txt`  | Open a file                   |
| `SAVE` or `WRITE`                  | Save the current buffer       |
| `SHOW BUFFERS`                     | List open buffers             |
| `BUFFER name`                      | Switch to a buffer            |
| `FIND text`                        | Search in the current buffer  |
| `REPLACE old new`                  | Replace matching text         |
| `GREP text`                        | Search the workspace          |
| `DIFF`                             | Show changes against Git HEAD |
| `SPLIT VERTICAL`                   | Split the editor vertically   |
| `SPLIT HORIZONTAL`                 | Split the editor horizontally |
| `LSP START command`                | Start a language server       |
| `LSP FORMAT`                       | Format the current buffer     |
| `RECOVER`                          | Recover from a crash journal  |
| `EXIT`                             | Save and exit                 |
| `QUIT /FORCE`                      | Exit without saving           |

Iris accepts unambiguous command abbreviations. For example, `EXI` means
`EXIT` and `WR` means `WRITE`.

### GOLD key

Press `F1`, then press another key:

| Sequence        | Action                   |
|-----------------|--------------------------|
| `F1`, then `W`  | Save                     |
| `F1`, then `T`  | Move to the top          |
| `F1`, then `B`  | Move to the bottom       |
| `F1`, then `F`  | Repeat the last search   |
| `F1`, then `U`  | Undo                     |
| `F1`, then `Y`  | Redo                     |
| `F1`, then `H`  | Open help                |

## Documentation

- [User Guide](user_guide.md): commands, editing, navigation, themes, Lua,
  and configuration
- [Developer and Architecture Guide](developer_and_architecture_guide.md):
  architecture and contribution details
- [Example Lua configuration](example_init.lua): starter bindings and themes
- [Windows installer documentation](installer/readme.md): Windows installation
  details

## Testing

Using Make:

```bash
make test
```

Using CMake and CTest:

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug
cmake --build build
ctest --test-dir build --output-on-failure
```

CI builds and tests Iris with GCC and Clang on Linux and Clang/MSVC tooling
on Windows.

## Contributing

1. Fork the repository and create a topic branch.
2. Build and test the project on the platform you change.
3. Keep changes focused and add or update tests for behavior changes.
4. Open a pull request with:
   - a clear description of the change
   - reproduction or usage steps
   - test commands and results
   - platform and compiler details

Before opening a pull request, run the smallest relevant test suite and confirm
that no unrelated files or build artifacts are included.

## License

Iris is distributed under the [BSD 3-Clause License](LICENSE).
