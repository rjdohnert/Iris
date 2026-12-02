#pragma once

#include "iris_types.h"

#ifndef _WIN32
#include <signal.h>
#endif

#include <string>

bool IrisDecodeUtf8Input(std::string& input, uint32_t& codepoint);

enum class ConsoleWaitResult {
    InputReady,
    ShutdownRequested,
    Timeout,
    Error
};

class ConsoleSession {
public:
    ConsoleSession();
    ~ConsoleSession();

    ConsoleSession(const ConsoleSession&) = delete;
    ConsoleSession& operator=(const ConsoleSession&) = delete;

    bool Initialize(std::string& error);
    void Restore() noexcept;
    ConsoleWaitResult WaitForInput(int timeout_ms, std::string& error) const noexcept;
    bool ReadEvent(IrisInputEvent& event);
    bool GetWindowSize(int& width, int& height) const noexcept;
    bool ShutdownRequested() const noexcept;
    static void RequestShutdown() noexcept;

    bool WriteClipboard(const std::string& text) const;
    bool ReadClipboard(std::string& text) const;

private:
    bool screen_mode_active_ = false;

#ifdef _WIN32
    void* input_ = (void*)-1;
    void* output_ = (void*)-1;
    void* shutdown_event_ = nullptr;
    unsigned long input_mode_ = 0;
    unsigned long output_mode_ = 0;
    bool input_mode_changed_ = false;
    bool output_mode_changed_ = false;
    bool handler_registered_ = false;
#else
    int tty_in_ = -1;
    int tty_out_ = -1;
    void* orig_termios_ = nullptr;
    bool raw_mode_ = false;
    mutable std::string input_buffer_;
    mutable std::string clipboard_cache_;
    struct sigaction previous_sigint_action_{};
    struct sigaction previous_sigterm_action_{};
    struct sigaction previous_sighup_action_{};
    struct sigaction previous_sigpipe_action_{};
    bool sigint_action_changed_ = false;
    bool sigterm_action_changed_ = false;
    bool sighup_action_changed_ = false;
    bool sigpipe_action_changed_ = false;
#endif
};
