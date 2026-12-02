#include "iris_console.h"

#include <atomic>
#include <cctype>
#include <cstring>
#include <iostream>

bool IrisDecodeUtf8Input(std::string& input, uint32_t& codepoint) {
    constexpr uint32_t kReplacementCharacter = 0xFFFD;
    if (input.empty()) return false;

    const unsigned char first = static_cast<unsigned char>(input[0]);
    if (first < 0x80) {
        codepoint = first;
        input.erase(0, 1);
        return true;
    }

    size_t length = 0;
    uint32_t value = 0;
    uint32_t minimum = 0;
    if (first >= 0xC2 && first <= 0xDF) {
        length = 2;
        value = first & 0x1F;
        minimum = 0x80;
    } else if (first >= 0xE0 && first <= 0xEF) {
        length = 3;
        value = first & 0x0F;
        minimum = 0x800;
    } else if (first >= 0xF0 && first <= 0xF4) {
        length = 4;
        value = first & 0x07;
        minimum = 0x10000;
    } else {
        codepoint = kReplacementCharacter;
        input.erase(0, 1);
        return true;
    }

    for (size_t i = 1; i < length; ++i) {
        if (i >= input.size()) return false;
        const unsigned char continuation = static_cast<unsigned char>(input[i]);
        if ((continuation & 0xC0) != 0x80) {
            codepoint = kReplacementCharacter;
            input.erase(0, 1);
            return true;
        }
        value = (value << 6) | (continuation & 0x3F);
    }

    if (value < minimum || (value >= 0xD800 && value <= 0xDFFF) ||
        value > 0x10FFFF) {
        codepoint = kReplacementCharacter;
        input.erase(0, 1);
        return true;
    }

    codepoint = value;
    input.erase(0, length);
    return true;
}

#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#pragma comment(lib, "user32.lib")

namespace {

std::atomic<bool> shutdown_requested{false};
std::atomic<HANDLE> shutdown_event{nullptr};

BOOL WINAPI HandleConsoleControl(DWORD control_type) {
    switch (control_type) {
    case CTRL_C_EVENT:
    case CTRL_BREAK_EVENT:
    case CTRL_CLOSE_EVENT:
    case CTRL_LOGOFF_EVENT:
    case CTRL_SHUTDOWN_EVENT:
    {
        shutdown_requested.store(true, std::memory_order_relaxed);
        const HANDLE event = shutdown_event.load(std::memory_order_relaxed);
        if (event != nullptr) {
            SetEvent(event);
        }
        return TRUE;
    }
    default:
        return FALSE;
    }
}

void SetWinError(std::string& error, const char* action, DWORD code) {
    error = action;
    error += " (Windows error ";
    error += std::to_string(code);
    error += ")";
}

} // namespace

ConsoleSession::ConsoleSession() = default;

ConsoleSession::~ConsoleSession() {
    Restore();
}

bool ConsoleSession::Initialize(std::string& error) {
    input_ = GetStdHandle(STD_INPUT_HANDLE);
    output_ = GetStdHandle(STD_OUTPUT_HANDLE);
    if (input_ == nullptr || input_ == INVALID_HANDLE_VALUE ||
        output_ == nullptr || output_ == INVALID_HANDLE_VALUE) {
        error = "IRIS requires a console for standard input and output";
        return false;
    }

    if (!GetConsoleMode(input_, &input_mode_)) {
        SetWinError(error, "Unable to read console input mode", GetLastError());
        return false;
    }
    if (!GetConsoleMode(output_, &output_mode_)) {
        SetWinError(error, "Unable to read console output mode", GetLastError());
        return false;
    }

    DWORD input_mode = input_mode_;
    input_mode &= ~ENABLE_QUICK_EDIT_MODE;
    input_mode |= ENABLE_EXTENDED_FLAGS | ENABLE_WINDOW_INPUT | ENABLE_MOUSE_INPUT;
    input_mode &= ~(ENABLE_LINE_INPUT | ENABLE_ECHO_INPUT);
    if (!SetConsoleMode(input_, input_mode)) {
        SetWinError(error, "Unable to configure console input", GetLastError());
        return false;
    }
    input_mode_changed_ = true;

    if (!SetConsoleMode(output_, output_mode_ | ENABLE_VIRTUAL_TERMINAL_PROCESSING)) {
        const DWORD code = GetLastError();
        Restore();
        SetWinError(error, "Unable to configure console output", code);
        return false;
    }
    output_mode_changed_ = true;

    shutdown_event_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (shutdown_event_ == nullptr) {
        const DWORD code = GetLastError();
        Restore();
        SetWinError(error, "Unable to create console shutdown event", code);
        return false;
    }

    shutdown_requested.store(false, std::memory_order_relaxed);
    shutdown_event.store(shutdown_event_, std::memory_order_relaxed);
    if (!SetConsoleCtrlHandler(HandleConsoleControl, TRUE)) {
        const DWORD code = GetLastError();
        shutdown_event.store(nullptr, std::memory_order_relaxed);
        Restore();
        SetWinError(error, "Unable to register console control handler", code);
        return false;
    }
    handler_registered_ = true;

    const char init_sequence[] =
        "\x1b[?1049h\x1b[2J\x1b[H\x1b[?1000h\x1b[?1006h\x1b[?25h";
    DWORD written = 0;
    screen_mode_active_ = true;
    const BOOL display_initialized = WriteFile(
        output_, init_sequence, static_cast<DWORD>(sizeof(init_sequence) - 1),
        &written, nullptr);
    if (!display_initialized || written != sizeof(init_sequence) - 1) {
        const DWORD code = GetLastError();
        Restore();
        SetWinError(error, "Unable to initialize console display", code);
        return false;
    }
    return true;
}

void ConsoleSession::Restore() noexcept {
    if (screen_mode_active_ && output_ != nullptr && output_ != INVALID_HANDLE_VALUE) {
        const char exit_sequence[] =
            "\x1b[0m\x1b[?25h\x1b[?1006l\x1b[?1000l\x1b[2J\x1b[H\x1b[?1049l";
        DWORD written = 0;
        WriteFile(output_, exit_sequence, static_cast<DWORD>(sizeof(exit_sequence) - 1),
                  &written, nullptr);
        screen_mode_active_ = false;
    }
    if (handler_registered_) {
        SetConsoleCtrlHandler(HandleConsoleControl, FALSE);
        handler_registered_ = false;
    }
    if (shutdown_event.load(std::memory_order_relaxed) == shutdown_event_) {
        shutdown_event.store(nullptr, std::memory_order_relaxed);
    }
    if (input_mode_changed_ && input_ != nullptr && input_ != INVALID_HANDLE_VALUE) {
        SetConsoleMode(input_, input_mode_);
        input_mode_changed_ = false;
    }
    if (output_mode_changed_ && output_ != nullptr && output_ != INVALID_HANDLE_VALUE) {
        SetConsoleMode(output_, output_mode_);
        output_mode_changed_ = false;
    }
    if (shutdown_event_ != nullptr) {
        CloseHandle(shutdown_event_);
        shutdown_event_ = nullptr;
    }
}

ConsoleWaitResult ConsoleSession::WaitForInput(int timeout_ms, std::string& error) const noexcept {
    if (input_ == nullptr || input_ == INVALID_HANDLE_VALUE || shutdown_event_ == nullptr) {
        error = "Invalid console handle";
        return ConsoleWaitResult::Error;
    }

    HANDLE handles[] = {input_, shutdown_event_};
    const DWORD result = WaitForMultipleObjects(2, handles, FALSE, static_cast<DWORD>(timeout_ms));
    if (result == WAIT_OBJECT_0) {
        return ConsoleWaitResult::InputReady;
    }
    if (result == WAIT_OBJECT_0 + 1) {
        return ConsoleWaitResult::ShutdownRequested;
    }
    if (result == WAIT_TIMEOUT) {
        return ConsoleWaitResult::Timeout;
    }
    const DWORD code = result == WAIT_FAILED ? GetLastError() : ERROR_GEN_FAILURE;
    SetWinError(error, "Console wait failed", code);
    return ConsoleWaitResult::Error;
}

bool ConsoleSession::ReadEvent(IrisInputEvent& event) {
    event = IrisInputEvent{};
    if (input_ == nullptr || input_ == INVALID_HANDLE_VALUE) return false;

    INPUT_RECORD ir{};
    DWORD read = 0;
    if (!ReadConsoleInputW(input_, &ir, 1, &read) || read == 0) {
        return false;
    }

    if (ir.EventType == KEY_EVENT && ir.Event.KeyEvent.bKeyDown) {
        event.type = IrisInputEvent::Type::Key;
        const KEY_EVENT_RECORD& ker = ir.Event.KeyEvent;
        const WORD vk = ker.wVirtualKeyCode;
        const DWORD ctrl = ker.dwControlKeyState;

        event.key.ctrl = (ctrl & (LEFT_CTRL_PRESSED | RIGHT_CTRL_PRESSED)) != 0;
        event.key.shift = (ctrl & SHIFT_PRESSED) != 0;
        event.key.alt = (ctrl & (LEFT_ALT_PRESSED | RIGHT_ALT_PRESSED)) != 0;

        switch (vk) {
            case VK_UP: event.key.key = Key::Up; break;
            case VK_DOWN: event.key.key = Key::Down; break;
            case VK_LEFT: event.key.key = Key::Left; break;
            case VK_RIGHT: event.key.key = Key::Right; break;
            case VK_HOME: event.key.key = Key::Home; break;
            case VK_END: event.key.key = Key::End; break;
            case VK_PRIOR: event.key.key = Key::PageUp; break;
            case VK_NEXT: event.key.key = Key::PageDown; break;
            case VK_BACK: event.key.key = Key::Backspace; break;
            case VK_DELETE: event.key.key = Key::Delete; break;
            case VK_RETURN: event.key.key = Key::Return; break;
            case VK_TAB: event.key.key = Key::Tab; break;
            case VK_ESCAPE: event.key.key = Key::Escape; break;
            case VK_F1: event.key.key = Key::F1; break;
            case VK_F2: event.key.key = Key::F2; break;
            case VK_F3: event.key.key = Key::F3; break;
            case VK_F4: event.key.key = Key::F4; break;
            case VK_F5: event.key.key = Key::F5; break;
            case VK_F6: event.key.key = Key::F6; break;
            case VK_F7: event.key.key = Key::F7; break;
            case VK_F8: event.key.key = Key::F8; break;
            case VK_F9: event.key.key = Key::F9; break;
            case VK_F10: event.key.key = Key::F10; break;
            case VK_F11: event.key.key = Key::F11; break;
            case VK_F12: event.key.key = Key::F12; break;
            default: {
                wchar_t wc = ker.uChar.UnicodeChar;
                if (event.key.ctrl && wc >= 1 && wc <= 26) {
                    event.key.key = Key::Character;
                    event.key.codepoint = static_cast<uint32_t>('A' + (wc - 1));
                } else if (wc != 0) {
                    event.key.key = Key::Character;
                    event.key.codepoint = static_cast<uint32_t>(wc);
                } else if (vk >= 'A' && vk <= 'Z') {
                    event.key.key = Key::Character;
                    event.key.codepoint = static_cast<uint32_t>(vk);
                } else if (vk >= '0' && vk <= '9') {
                    event.key.key = Key::Character;
                    event.key.codepoint = static_cast<uint32_t>(vk);
                }
                break;
            }
        }
        return true;
    }

    if (ir.EventType == MOUSE_EVENT) {
        event.type = IrisInputEvent::Type::Mouse;
        const MOUSE_EVENT_RECORD& mer = ir.Event.MouseEvent;
        event.mouse.x = mer.dwMousePosition.X;
        event.mouse.y = mer.dwMousePosition.Y;
        event.mouse.left_button = (mer.dwButtonState & FROM_LEFT_1ST_BUTTON_PRESSED) != 0;

        if (mer.dwEventFlags & MOUSE_WHEELED) {
            const short delta = static_cast<short>(HIWORD(mer.dwButtonState));
            event.mouse.action = delta > 0 ? IrisMouseEvent::Action::WheelUp : IrisMouseEvent::Action::WheelDown;
        } else if (mer.dwEventFlags & MOUSE_MOVED) {
            event.mouse.action = IrisMouseEvent::Action::Move;
        } else if (mer.dwButtonState & FROM_LEFT_1ST_BUTTON_PRESSED) {
            event.mouse.action = IrisMouseEvent::Action::Press;
        } else {
            event.mouse.action = IrisMouseEvent::Action::Release;
        }
        return true;
    }

    return false;
}

bool ConsoleSession::GetWindowSize(int& width, int& height) const noexcept {
    if (output_ == nullptr || output_ == INVALID_HANDLE_VALUE) {
        width = 80;
        height = 25;
        return false;
    }
    CONSOLE_SCREEN_BUFFER_INFO csbi{};
    if (!GetConsoleScreenBufferInfo(output_, &csbi)) {
        width = 80;
        height = 25;
        return false;
    }
    width = csbi.srWindow.Right - csbi.srWindow.Left + 1;
    height = csbi.srWindow.Bottom - csbi.srWindow.Top + 1;
    if (width <= 0) width = csbi.dwSize.X;
    if (height <= 0) height = csbi.dwSize.Y;
    if (width <= 0) width = 80;
    if (height <= 0) height = 25;
    return true;
}

bool ConsoleSession::ShutdownRequested() const noexcept {
    return shutdown_requested.load(std::memory_order_relaxed);
}

void ConsoleSession::RequestShutdown() noexcept {
    shutdown_requested.store(true, std::memory_order_relaxed);
    const HANDLE event = shutdown_event.load(std::memory_order_relaxed);
    if (event != nullptr) {
        SetEvent(event);
    }
}

bool ConsoleSession::WriteClipboard(const std::string& text) const {
    if (text.size() > 0x7FFFFFFF) return false;
    if (!OpenClipboard(nullptr)) return false;
    if (!EmptyClipboard()) {
        CloseClipboard();
        return false;
    }
    const int chars = text.empty() ? 0 :
        MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(),
            static_cast<int>(text.size()), nullptr, 0);
    if (!text.empty() && chars == 0) {
        CloseClipboard();
        return false;
    }
    HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, static_cast<SIZE_T>(chars + 1) * sizeof(wchar_t));
    if (memory == nullptr) {
        CloseClipboard();
        return false;
    }
    wchar_t* wide_text = static_cast<wchar_t*>(GlobalLock(memory));
    if (wide_text == nullptr) {
        GlobalFree(memory);
        CloseClipboard();
        return false;
    }
    const bool converted = text.empty() ||
        MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(),
            static_cast<int>(text.size()), wide_text, chars) == chars;
    if (converted) wide_text[chars] = L'\0';
    GlobalUnlock(memory);
    if (!converted || SetClipboardData(CF_UNICODETEXT, memory) == nullptr) {
        GlobalFree(memory);
        CloseClipboard();
        return false;
    }
    CloseClipboard();
    return true;
}

bool ConsoleSession::ReadClipboard(std::string& text) const {
    if (!OpenClipboard(nullptr)) return false;
    HANDLE data = GetClipboardData(CF_UNICODETEXT);
    if (data == nullptr) {
        CloseClipboard();
        return false;
    }
    const wchar_t* wide_text = static_cast<const wchar_t*>(GlobalLock(data));
    if (wide_text == nullptr) {
        CloseClipboard();
        return false;
    }
    const int bytes = WideCharToMultiByte(CP_UTF8, 0, wide_text, -1, nullptr, 0, nullptr, nullptr);
    if (bytes > 1) {
        text.assign(static_cast<size_t>(bytes), '\0');
        WideCharToMultiByte(CP_UTF8, 0, wide_text, -1, text.data(), bytes, nullptr, nullptr);
        text.pop_back();
    } else {
        text.clear();
    }
    GlobalUnlock(data);
    CloseClipboard();
    return true;
}

#else // !defined(_WIN32) -> Linux / POSIX Implementation

#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <unistd.h>

namespace {

std::atomic<bool> shutdown_requested{false};
static int g_shutdown_pipe[2] = {-1, -1};

bool WriteAll(int fd, const char* data, size_t size) {
    while (size > 0) {
        const ssize_t written = write(fd, data, size);
        if (written > 0) {
            data += written;
            size -= static_cast<size_t>(written);
            continue;
        }
        if (written < 0 && errno == EINTR) continue;
        return false;
    }
    return true;
}

void PosixSignalHandler(int sig) {
    (void)sig;
    shutdown_requested.store(true, std::memory_order_relaxed);
    if (g_shutdown_pipe[1] != -1) {
        char b = 1;
        const ssize_t write_result = write(g_shutdown_pipe[1], &b, 1);
        (void)write_result;
    }
}

std::string Base64Encode(const std::string& in) {
    static const char kTable[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    int val = 0, valb = -6;
    for (unsigned char c : in) {
        val = (val << 8) + c;
        valb += 8;
        while (valb >= 0) {
            out.push_back(kTable[(val >> valb) & 0x3F]);
            valb -= 6;
        }
    }
    if (valb > -6) out.push_back(kTable[((val << 8) >> (valb + 8)) & 0x3F]);
    while (out.size() % 4) out.push_back('=');
    return out;
}

} // namespace

ConsoleSession::ConsoleSession() = default;

ConsoleSession::~ConsoleSession() {
    Restore();
}

bool ConsoleSession::Initialize(std::string& error) {
    tty_in_ = STDIN_FILENO;
    tty_out_ = STDOUT_FILENO;

    if (!isatty(tty_in_) || !isatty(tty_out_)) {
        error = "IRIS requires a terminal (TTY) for standard input and output";
        return false;
    }

    auto* orig = new termios();
    if (tcgetattr(tty_in_, orig) != 0) {
        delete orig;
        error = "Unable to read terminal attributes: " + std::string(strerror(errno));
        return false;
    }
    orig_termios_ = orig;

    termios raw = *orig;
    raw.c_iflag &= ~(BRKINT | ICRNL | INPCK | ISTRIP | IXON);
    raw.c_oflag |= (OPOST | ONLCR);
    raw.c_cflag |= (CS8);
    raw.c_lflag &= ~(ECHO | ICANON | IEXTEN | ISIG);
    raw.c_cc[VMIN] = 0;
    raw.c_cc[VTIME] = 1;

    if (tcsetattr(tty_in_, TCSAFLUSH, &raw) != 0) {
        Restore();
        error = "Unable to set raw terminal mode: " + std::string(strerror(errno));
        return false;
    }
    raw_mode_ = true;

    if (pipe(g_shutdown_pipe) != 0) {
        Restore();
        error = "Unable to create control signal pipe: " + std::string(strerror(errno));
        return false;
    }
    fcntl(g_shutdown_pipe[0], F_SETFL, O_NONBLOCK);
    fcntl(g_shutdown_pipe[1], F_SETFL, O_NONBLOCK);

    shutdown_requested.store(false, std::memory_order_relaxed);

    struct sigaction sa{};
    sa.sa_handler = PosixSignalHandler;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = SA_RESTART;
    if (sigaction(SIGINT, &sa, &previous_sigint_action_) != 0) {
        error = "Unable to install SIGINT handler: " + std::string(strerror(errno));
        Restore();
        return false;
    }
    sigint_action_changed_ = true;
    if (sigaction(SIGTERM, &sa, &previous_sigterm_action_) != 0) {
        error = "Unable to install SIGTERM handler: " + std::string(strerror(errno));
        Restore();
        return false;
    }
    sigterm_action_changed_ = true;
    if (sigaction(SIGHUP, &sa, &previous_sighup_action_) != 0) {
        error = "Unable to install SIGHUP handler: " + std::string(strerror(errno));
        Restore();
        return false;
    }
    sighup_action_changed_ = true;

    struct sigaction ignore_sigpipe{};
    ignore_sigpipe.sa_handler = SIG_IGN;
    sigemptyset(&ignore_sigpipe.sa_mask);
    if (sigaction(SIGPIPE, &ignore_sigpipe, &previous_sigpipe_action_) != 0) {
        error = "Unable to ignore SIGPIPE: " + std::string(strerror(errno));
        Restore();
        return false;
    }
    sigpipe_action_changed_ = true;

    // Enter alternate screen buffer, enable SGR 1006 mouse tracking, ensure cursor visible
    const char init_sequence[] =
        "\x1b[?1049h\x1b[2J\x1b[H\x1b[?1000h\x1b[?1006h\x1b[?25h";
    screen_mode_active_ = true;
    if (!WriteAll(tty_out_, init_sequence, sizeof(init_sequence) - 1)) {
        Restore();
        error = "Unable to initialize terminal display: " + std::string(strerror(errno));
        return false;
    }

    return true;
}

void ConsoleSession::Restore() noexcept {
    if (sigpipe_action_changed_) {
        sigaction(SIGPIPE, &previous_sigpipe_action_, nullptr);
        sigpipe_action_changed_ = false;
    }
    if (sighup_action_changed_) {
        sigaction(SIGHUP, &previous_sighup_action_, nullptr);
        sighup_action_changed_ = false;
    }
    if (sigterm_action_changed_) {
        sigaction(SIGTERM, &previous_sigterm_action_, nullptr);
        sigterm_action_changed_ = false;
    }
    if (sigint_action_changed_) {
        sigaction(SIGINT, &previous_sigint_action_, nullptr);
        sigint_action_changed_ = false;
    }
    if (screen_mode_active_ && tty_out_ != -1) {
        const char exit_sequence[] =
            "\x1b[0m\x1b[?25h\x1b[?1006l\x1b[?1000l\x1b[2J\x1b[H\x1b[?1049l";
        (void)WriteAll(tty_out_, exit_sequence, sizeof(exit_sequence) - 1);
        screen_mode_active_ = false;
    }
    if (raw_mode_ && orig_termios_ != nullptr) {
        auto* orig = reinterpret_cast<termios*>(orig_termios_);
        tcsetattr(tty_in_, TCSAFLUSH, orig);
        delete orig;
        orig_termios_ = nullptr;
        raw_mode_ = false;
    }
    if (g_shutdown_pipe[0] != -1) {
        close(g_shutdown_pipe[0]);
        g_shutdown_pipe[0] = -1;
    }
    if (g_shutdown_pipe[1] != -1) {
        close(g_shutdown_pipe[1]);
        g_shutdown_pipe[1] = -1;
    }
}

ConsoleWaitResult ConsoleSession::WaitForInput(int timeout_ms, std::string& error) const noexcept {
    if (shutdown_requested.load(std::memory_order_relaxed)) {
        return ConsoleWaitResult::ShutdownRequested;
    }
    if (!input_buffer_.empty()) {
        return ConsoleWaitResult::InputReady;
    }

    pollfd fds[2]{};
    fds[0].fd = tty_in_;
    fds[0].events = POLLIN;
    fds[1].fd = g_shutdown_pipe[0];
    fds[1].events = POLLIN;

    int ret = poll(fds, 2, timeout_ms);
    if (ret > 0) {
        if (fds[1].revents & POLLIN || shutdown_requested.load(std::memory_order_relaxed)) {
            return ConsoleWaitResult::ShutdownRequested;
        }
        if (fds[0].revents & POLLIN) {
            return ConsoleWaitResult::InputReady;
        }
    } else if (ret == 0) {
        return ConsoleWaitResult::Timeout;
    } else {
        if (errno == EINTR) {
            if (shutdown_requested.load(std::memory_order_relaxed)) {
                return ConsoleWaitResult::ShutdownRequested;
            }
            return ConsoleWaitResult::Timeout;
        }
        error = "poll failed: " + std::string(strerror(errno));
        return ConsoleWaitResult::Error;
    }
    return ConsoleWaitResult::Timeout;
}

bool ConsoleSession::ReadEvent(IrisInputEvent& event) {
    event = IrisInputEvent{};

    char buf[256];
    ssize_t n = read(tty_in_, buf, sizeof(buf));
    if (n > 0) {
        input_buffer_.append(buf, static_cast<size_t>(n));
    }

    if (input_buffer_.empty()) return false;

    // Check for escape sequences
    if (input_buffer_[0] == '\x1b') {
        if (input_buffer_.size() == 1) {
            // Standalone Escape
            input_buffer_.clear();
            event.type = IrisInputEvent::Type::Key;
            event.key.key = Key::Escape;
            return true;
        }

        // Mouse SGR sequence: \x1b[<b;x;yM or m
        if (input_buffer_.size() >= 3 && input_buffer_[1] == '[' && input_buffer_[2] == '<') {
            size_t end_idx = input_buffer_.find_first_of("Mm", 3);
            if (end_idx != std::string::npos) {
                int btn = 0, px = 0, py = 0;
                char term = input_buffer_[end_idx];
                if (sscanf(input_buffer_.c_str() + 3, "%d;%d;%d", &btn, &px, &py) == 3) {
                    event.type = IrisInputEvent::Type::Mouse;
                    event.mouse.x = px - 1; // 1-based to 0-based
                    event.mouse.y = py - 1;
                    if (btn == 64) {
                        event.mouse.action = IrisMouseEvent::Action::WheelUp;
                    } else if (btn == 65) {
                        event.mouse.action = IrisMouseEvent::Action::WheelDown;
                    } else if (btn == 32) {
                        event.mouse.action = IrisMouseEvent::Action::Move;
                        event.mouse.left_button = true;
                    } else if (term == 'm' || btn == 3) {
                        event.mouse.action = IrisMouseEvent::Action::Release;
                        event.mouse.left_button = false;
                    } else {
                        event.mouse.action = IrisMouseEvent::Action::Press;
                        event.mouse.left_button = true;
                    }
                    input_buffer_.erase(0, end_idx + 1);
                    return true;
                }
            }
        }

        // Standard VT / CSI sequences: \x1b[... or \x1bO...
        if (input_buffer_[1] == 'O' && input_buffer_.size() >= 3) {
            char code = input_buffer_[2];
            input_buffer_.erase(0, 3);
            event.type = IrisInputEvent::Type::Key;
            switch (code) {
                case 'P': event.key.key = Key::F1; return true;
                case 'Q': event.key.key = Key::F2; return true;
                case 'R': event.key.key = Key::F3; return true;
                case 'S': event.key.key = Key::F4; return true;
            }
        }

        if (input_buffer_[1] == '[') {
            // Find end of CSI sequence (letter or ~)
            size_t i = 2;
            while (i < input_buffer_.size() && (std::isdigit(input_buffer_[i]) || input_buffer_[i] == ';')) {
                ++i;
            }
            if (i < input_buffer_.size()) {
                std::string seq = input_buffer_.substr(2, i - 1); // inside args and final char
                char final_ch = input_buffer_[i];
                input_buffer_.erase(0, i + 1);

                event.type = IrisInputEvent::Type::Key;
                if (final_ch == 'A') {
                    event.key.key = Key::Up;
                    if (seq.find(";5") != std::string::npos) event.key.ctrl = true;
                    if (seq.find(";2") != std::string::npos) event.key.shift = true;
                    return true;
                }
                if (final_ch == 'B') {
                    event.key.key = Key::Down;
                    if (seq.find(";5") != std::string::npos) event.key.ctrl = true;
                    if (seq.find(";2") != std::string::npos) event.key.shift = true;
                    return true;
                }
                if (final_ch == 'C') {
                    event.key.key = Key::Right;
                    if (seq.find(";5") != std::string::npos) event.key.ctrl = true;
                    if (seq.find(";2") != std::string::npos) event.key.shift = true;
                    return true;
                }
                if (final_ch == 'D') {
                    event.key.key = Key::Left;
                    if (seq.find(";5") != std::string::npos) event.key.ctrl = true;
                    if (seq.find(";2") != std::string::npos) event.key.shift = true;
                    return true;
                }
                if (final_ch == 'H') { event.key.key = Key::Home; return true; }
                if (final_ch == 'F') { event.key.key = Key::End; return true; }
                if (final_ch == 'Z') { event.key.key = Key::Tab; event.key.shift = true; return true; }
                if (final_ch == '~') {
                    int num = 0;
                    int mod = 0;
                    if (sscanf(seq.c_str(), "%d;%d", &num, &mod) >= 1) {
                        if (mod == 5) event.key.ctrl = true;
                        if (mod == 2) event.key.shift = true;
                        switch (num) {
                            case 1: event.key.key = Key::Home; return true;
                            case 4: event.key.key = Key::End; return true;
                            case 3: event.key.key = Key::Delete; return true;
                            case 5: event.key.key = Key::PageUp; return true;
                            case 6: event.key.key = Key::PageDown; return true;
                            case 11: event.key.key = Key::F1; return true;
                            case 12: event.key.key = Key::F2; return true;
                            case 13: event.key.key = Key::F3; return true;
                            case 14: event.key.key = Key::F4; return true;
                            case 15: event.key.key = Key::F5; return true;
                            case 17: event.key.key = Key::F6; return true;
                            case 18: event.key.key = Key::F7; return true;
                            case 19: event.key.key = Key::F8; return true;
                            case 20: event.key.key = Key::F9; return true;
                            case 21: event.key.key = Key::F10; return true;
                            case 23: event.key.key = Key::F11; return true;
                            case 24: event.key.key = Key::F12; return true;
                        }
                    }
                }
            }
        }
    }

    const unsigned char ch = static_cast<unsigned char>(input_buffer_[0]);
    if (ch >= 0x80) {
        uint32_t codepoint = 0;
        if (!IrisDecodeUtf8Input(input_buffer_, codepoint)) return false;
        event.type = IrisInputEvent::Type::Key;
        event.key.key = Key::Character;
        event.key.codepoint = codepoint;
        return true;
    }
    input_buffer_.erase(0, 1);

    event.type = IrisInputEvent::Type::Key;
    if (ch == 0x1B) {
        event.key.key = Key::Escape;
        return true;
    }
    if (ch == '\r' || ch == '\n') {
        event.key.key = Key::Return;
        return true;
    }
    if (ch == '\t') {
        event.key.key = Key::Tab;
        return true;
    }
    if (ch == 0x7F || ch == 0x08) {
        event.key.key = Key::Backspace;
        return true;
    }

    // Control characters (Ctrl+A .. Ctrl+Z)
    if (ch >= 1 && ch <= 26) {
        event.key.key = Key::Character;
        event.key.codepoint = 'A' + (ch - 1);
        event.key.ctrl = true;
        return true;
    }

    event.key.key = Key::Character;
    event.key.codepoint = ch;
    return true;
}

bool ConsoleSession::GetWindowSize(int& width, int& height) const noexcept {
    winsize ws{};
    if (ioctl(tty_out_, TIOCGWINSZ, &ws) == 0 && ws.ws_col > 0 && ws.ws_row > 0) {
        width = ws.ws_col;
        height = ws.ws_row;
        return true;
    }
    width = 80;
    height = 25;
    return false;
}

bool ConsoleSession::ShutdownRequested() const noexcept {
    return shutdown_requested.load(std::memory_order_relaxed);
}

void ConsoleSession::RequestShutdown() noexcept {
    shutdown_requested.store(true, std::memory_order_relaxed);
    if (g_shutdown_pipe[1] != -1) {
        char b = 1;
        const ssize_t write_result = write(g_shutdown_pipe[1], &b, 1);
        (void)write_result;
    }
}

bool ConsoleSession::WriteClipboard(const std::string& text) const {
    clipboard_cache_ = text;
    // Emit OSC 52 sequence to set terminal clipboard
    std::string b64 = Base64Encode(text);
    std::string osc = "\x1b]52;c;" + b64 + "\x07";
    const ssize_t write_result = write(tty_out_, osc.data(), osc.size());
    (void)write_result;

    // Try xclip/wl-copy fallback if available
    FILE* pipe = popen("wl-copy 2>/dev/null || xclip -selection clipboard 2>/dev/null", "w");
    if (pipe != nullptr) {
        (void)fwrite(text.data(), 1, text.size(), pipe);
        pclose(pipe);
    }
    return true;
}

bool ConsoleSession::ReadClipboard(std::string& text) const {
    FILE* pipe = popen("wl-paste 2>/dev/null || xclip -selection clipboard -o 2>/dev/null", "r");
    if (pipe != nullptr) {
        char buffer[512];
        std::string result;
        while (fgets(buffer, sizeof(buffer), pipe) != nullptr) {
            result += buffer;
        }
        pclose(pipe);
        if (!result.empty()) {
            text = result;
            return true;
        }
    }
    text = clipboard_cache_;
    return !text.empty();
}

#endif // _WIN32
