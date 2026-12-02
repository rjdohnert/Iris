Name:           iris
Version:        7.6.1
Release:        2%{?dist}
Summary:        Fast, keyboard-friendly console text editor for Linux and Windows

License:        BSD-3-Clause
URL:            https://github.com/cmd-extended/iris
Source0:        %{name}-%{version}.tar.gz

BuildRequires:  gcc
BuildRequires:  gcc-c++
BuildRequires:  make

%description
IRIS is a fast, keyboard-friendly console text editor for Linux and Windows.
Inspired by classic DEC/VMS editor ergonomics (including the LK201 GOLD key
workflow and DCL-style command syntax), IRIS pairs time-tested terminal
productivity with modern features: rich syntax highlighting, multi-file
buffers, split-screen editing, continuous crash journaling, atomic saves,
and CLI pipeline integration.

%prep
%autosetup

%build
make clean
%make_build CXX="g++" CC="gcc"

%check
make test

%install
rm -rf %{buildroot}
mkdir -p %{buildroot}%{_bindir}
install -p -m 0755 bin/iris %{buildroot}%{_bindir}/iris

%files
%license LICENSE
%doc readme.md user_guide.md developer_and_architecture_guide.md example_init.lua
%{_bindir}/iris

%changelog
* Wed Nov 25 2026 Iris Contributors <support@cmd-extended.org> - 7.6.1-2
- Security fixes (JSON depth cap, LSP memory bounds, process reap/SIGKILL)
- Brand update from Iris to IRIS
- Added developer_and_architecture_guide.md and example_init.lua
- Added test suite run to %check

* Tue Nov 24 2026 Iris Contributors <support@cmd-extended.org> - 7.6.1-1
- Initial RPM packaging for Azure Linux 4.0

