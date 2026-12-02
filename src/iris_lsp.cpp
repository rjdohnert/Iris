#define _CRT_SECURE_NO_WARNINGS
#include "iris_lsp.h"

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cctype>
#include <chrono>
#include <cmath>
#include <climits>
#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <map>
#include <memory>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#else
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

// =============================================================================
// Minimalist, robust JSON Parser & Serializer for LSP JSON-RPC
// =============================================================================
namespace json {

enum class Type { Null, Boolean, Number, String, Array, Object };

struct Value {
    Type type = Type::Null;
    bool bool_val = false;
    double num_val = 0.0;
    std::string str_val;
    std::vector<Value> arr_val;
    std::vector<std::pair<std::string, Value>> obj_val;

    Value() = default;
    Value(bool b) : type(Type::Boolean), bool_val(b) {}
    Value(int n) : type(Type::Number), num_val(n) {}
    Value(double n) : type(Type::Number), num_val(n) {}
    Value(const char* s) : type(Type::String), str_val(s ? s : "") {}
    Value(std::string s) : type(Type::String), str_val(std::move(s)) {}

    bool is_null() const { return type == Type::Null; }
    bool is_bool() const { return type == Type::Boolean; }
    bool is_num() const { return type == Type::Number; }
    bool is_str() const { return type == Type::String; }
    bool is_arr() const { return type == Type::Array; }
    bool is_obj() const { return type == Type::Object; }

    const Value& operator[](const std::string& key) const {
        static const Value kNull;
        if (!is_obj()) return kNull;
        for (const auto& kv : obj_val) {
            if (kv.first == key) return kv.second;
        }
        return kNull;
    }

    const Value& operator[](size_t idx) const {
        static const Value kNull;
        if (!is_arr() || idx >= arr_val.size()) return kNull;
        return arr_val[idx];
    }

    bool has(const std::string& key) const {
        if (!is_obj()) return false;
        for (const auto& kv : obj_val) {
            if (kv.first == key) return true;
        }
        return false;
    }

    std::string to_string() const {
        switch (type) {
            case Type::Null: return "null";
            case Type::Boolean: return bool_val ? "true" : "false";
            case Type::Number: {
                if (!std::isfinite(num_val)) return "null";
                constexpr double kInt64Min = -9223372036854775808.0;
                constexpr double kInt64MaxExclusive = 9223372036854775808.0;
                if (num_val >= kInt64Min && num_val < kInt64MaxExclusive &&
                    num_val == std::trunc(num_val)) {
                    return std::to_string(static_cast<int64_t>(num_val));
                }
                return std::to_string(num_val);
            }
            case Type::String: {
                std::string out = "\"";
                for (char c : str_val) {
                    if (c == '"') out += "\\\"";
                    else if (c == '\\') out += "\\\\";
                    else if (c == '\b') out += "\\b";
                    else if (c == '\f') out += "\\f";
                    else if (c == '\n') out += "\\n";
                    else if (c == '\r') out += "\\r";
                    else if (c == '\t') out += "\\t";
                    else out += c;
                }
                out += "\"";
                return out;
            }
            case Type::Array: {
                std::string out = "[";
                for (size_t i = 0; i < arr_val.size(); ++i) {
                    if (i > 0) out += ",";
                    out += arr_val[i].to_string();
                }
                out += "]";
                return out;
            }
            case Type::Object: {
                std::string out = "{";
                for (size_t i = 0; i < obj_val.size(); ++i) {
                    if (i > 0) out += ",";
                    out += "\"" + obj_val[i].first + "\":" + obj_val[i].second.to_string();
                }
                out += "}";
                return out;
            }
        }
        return "null";
    }
};

class Parser {
public:
    explicit Parser(const std::string& src) : src_(src), pos_(0), depth_(0) {}

    bool Parse(Value& out_val) {
        depth_ = 0;
        SkipWhitespace();
        if (pos_ >= src_.size()) return false;
        return ParseValue(out_val);
    }

private:
    void SkipWhitespace() {
        while (pos_ < src_.size() && (src_[pos_] == ' ' || src_[pos_] == '\t' || src_[pos_] == '\r' || src_[pos_] == '\n')) {
            pos_++;
        }
    }

    bool ParseValue(Value& v) {
        if (++depth_ > kMaxDepth) return false;
        SkipWhitespace();
        if (pos_ >= src_.size()) return false;
        char c = src_[pos_];
        bool ok = false;
        if (c == 'n') ok = ParseNull(v);
        else if (c == 't' || c == 'f') ok = ParseBool(v);
        else if (c == '"') ok = ParseString(v);
        else if (c == '[') ok = ParseArray(v);
        else if (c == '{') ok = ParseObject(v);
        else if (c == '-' || std::isdigit(static_cast<unsigned char>(c))) ok = ParseNumber(v);
        --depth_;
        return ok;
    }

    bool ParseNull(Value& v) {
        if (src_.substr(pos_, 4) == "null") {
            v.type = Type::Null;
            pos_ += 4;
            return true;
        }
        return false;
    }

    bool ParseBool(Value& v) {
        if (src_.substr(pos_, 4) == "true") {
            v = Value(true);
            pos_ += 4;
            return true;
        }
        if (src_.substr(pos_, 5) == "false") {
            v = Value(false);
            pos_ += 5;
            return true;
        }
        return false;
    }

    bool ParseNumber(Value& v) {
        size_t start = pos_;
        if (src_[pos_] == '-') pos_++;
        while (pos_ < src_.size() && (std::isdigit(static_cast<unsigned char>(src_[pos_])) || src_[pos_] == '.' || src_[pos_] == 'e' || src_[pos_] == 'E' || src_[pos_] == '+' || src_[pos_] == '-')) {
            pos_++;
        }
        try {
            double d = std::stod(src_.substr(start, pos_ - start));
            v = Value(d);
            return true;
        } catch (...) {
            return false;
        }
    }

    bool ParseString(Value& v) {
        if (src_[pos_] != '"') return false;
        pos_++;
        std::string s;
        while (pos_ < src_.size()) {
            char c = src_[pos_++];
            if (c == '"') {
                v = Value(std::move(s));
                return true;
            }
            if (c == '\\' && pos_ < src_.size()) {
                char esc = src_[pos_++];
                if (esc == '"') s += '"';
                else if (esc == '\\') s += '\\';
                else if (esc == '/') s += '/';
                else if (esc == 'b') s += '\b';
                else if (esc == 'f') s += '\f';
                else if (esc == 'n') s += '\n';
                else if (esc == 'r') s += '\r';
                else if (esc == 't') s += '\t';
                else if (esc == 'u' && pos_ + 4 <= src_.size()) {
                    pos_ += 4; // skip basic unicode escape
                    s += '?';
                } else s += esc;
            } else {
                s += c;
            }
        }
        return false;
    }

    bool ParseArray(Value& v) {
        if (src_[pos_] != '[') return false;
        pos_++;
        v.type = Type::Array;
        v.arr_val.clear();
        SkipWhitespace();
        if (pos_ < src_.size() && src_[pos_] == ']') {
            pos_++;
            return true;
        }
        while (pos_ < src_.size()) {
            Value elem;
            if (!ParseValue(elem)) return false;
            v.arr_val.push_back(std::move(elem));
            SkipWhitespace();
            if (pos_ < src_.size() && src_[pos_] == ',') {
                pos_++;
                SkipWhitespace();
            } else if (pos_ < src_.size() && src_[pos_] == ']') {
                pos_++;
                return true;
            } else {
                break;
            }
        }
        return false;
    }

    bool ParseObject(Value& v) {
        if (src_[pos_] != '{') return false;
        pos_++;
        v.type = Type::Object;
        v.obj_val.clear();
        SkipWhitespace();
        if (pos_ < src_.size() && src_[pos_] == '}') {
            pos_++;
            return true;
        }
        while (pos_ < src_.size()) {
            SkipWhitespace();
            Value key;
            if (!ParseString(key)) return false;
            SkipWhitespace();
            if (pos_ >= src_.size() || src_[pos_] != ':') return false;
            pos_++;
            SkipWhitespace();
            Value val;
            if (!ParseValue(val)) return false;
            v.obj_val.push_back({std::move(key.str_val), std::move(val)});
            SkipWhitespace();
            if (pos_ < src_.size() && src_[pos_] == ',') {
                pos_++;
                SkipWhitespace();
            } else if (pos_ < src_.size() && src_[pos_] == '}') {
                pos_++;
                return true;
            } else {
                break;
            }
        }
        return false;
    }

    const std::string& src_;
    size_t pos_ = 0;
    int depth_ = 0;
    static constexpr int kMaxDepth = 128;
};

static bool Parse(const std::string& src, Value& out_val) {
    Parser p(src);
    return p.Parse(out_val);
}

} // namespace json

// =============================================================================
// URI Utilities
// =============================================================================
namespace {

std::string PathToUri(const std::string& path) {
    std::error_code ec;
    std::string abs = std::filesystem::absolute(path, ec).string();
    for (char& c : abs) {
        if (c == '\\') c = '/';
    }
#ifdef _WIN32
    if (!abs.empty() && abs[0] != '/') {
        return "file:///" + abs;
    }
#endif
    return "file://" + abs;
}

std::string UriToPath(const std::string& uri) {
    std::string s = uri;
    if (s.rfind("file:///", 0) == 0) {
#ifdef _WIN32
        s = s.substr(8);
#else
        s = s.substr(7);
#endif
    } else if (s.rfind("file://", 0) == 0) {
        s = s.substr(7);
    }
    // URL decode %20
    std::string out;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '%' && i + 2 < s.size()) {
            std::string hex = s.substr(i + 1, 2);
            char ch = static_cast<char>(std::strtol(hex.c_str(), nullptr, 16));
            out += ch;
            i += 2;
        } else {
            out += s[i];
        }
    }
    return std::filesystem::path(out).lexically_normal().string();
}

} // namespace

namespace {

bool JsonNonnegativeInt(const json::Value& value, int& result) {
    if (!value.is_num() || !std::isfinite(value.num_val) ||
        value.num_val < 0 || value.num_val > static_cast<double>(INT_MAX) ||
        value.num_val != std::trunc(value.num_val)) {
        return false;
    }
    result = static_cast<int>(value.num_val);
    return true;
}

} // namespace

bool LspCharacterToByteOffset(
    const std::string& line, int character, LspPositionEncoding encoding,
    std::size_t& byte_offset) {
    if (character < 0) return false;

    std::size_t offset = 0;
    int units = 0;
    while (offset < line.size()) {
        const unsigned char first = static_cast<unsigned char>(line[offset]);
        std::size_t length = 0;
        uint32_t codepoint = 0;
        if (first < 0x80) {
            length = 1;
            codepoint = first;
        } else if (first >= 0xC2 && first <= 0xDF) {
            length = 2;
            codepoint = first & 0x1F;
        } else if (first >= 0xE0 && first <= 0xEF) {
            length = 3;
            codepoint = first & 0x0F;
        } else if (first >= 0xF0 && first <= 0xF4) {
            length = 4;
            codepoint = first & 0x07;
        } else {
            return false;
        }
        if (offset + length > line.size()) return false;

        for (std::size_t i = 1; i < length; ++i) {
            const unsigned char next = static_cast<unsigned char>(line[offset + i]);
            if ((next & 0xC0) != 0x80) return false;
            codepoint = (codepoint << 6) | (next & 0x3F);
        }
        if ((length == 3 && codepoint < 0x800) ||
            (length == 4 && codepoint < 0x10000) ||
            (codepoint >= 0xD800 && codepoint <= 0xDFFF) ||
            codepoint > 0x10FFFF) {
            return false;
        }

        const int width = encoding == LspPositionEncoding::Utf8
            ? static_cast<int>(length)
            : encoding == LspPositionEncoding::Utf16
                ? (codepoint > 0xFFFF ? 2 : 1)
                : 1;
        if (units == character) {
            byte_offset = offset;
            return true;
        }
        if (units > character || width > character - units) return false;
        units += width;
        offset += length;
    }

    if (units != character) return false;
    byte_offset = offset;
    return true;
}

// =============================================================================
// IrisLspClient::Impl
// =============================================================================
struct IrisLspClient::Impl {
    std::string server_cmd;
    std::string workspace_dir;
    LspPositionEncoding position_encoding = LspPositionEncoding::Utf16;
    std::atomic<bool> running{false};
    std::atomic<int> next_req_id{1};

    // Diagnostic storage: normalized file path -> diagnostics
    mutable std::mutex diag_mutex;
    std::unordered_map<std::string, std::vector<LspDiagnostic>> diagnostics;

    // Pending callbacks for requests
    std::mutex cb_mutex;
    std::unordered_map<int, std::function<void(const json::Value&)>> pending_callbacks;
    std::vector<std::function<void()>> main_thread_queue;

#ifdef _WIN32
    HANDLE h_stdin_write = nullptr;
    HANDLE h_stdout_read = nullptr;
    PROCESS_INFORMATION proc_info{};
#else
    int pipe_stdin[2]{-1, -1};
    int pipe_stdout[2]{-1, -1};
    pid_t child_pid = -1;
#endif

    std::thread reader_thread;

    ~Impl() {
        Stop();
    }

    bool StartProcess(std::string& error) {
#ifdef _WIN32
        SECURITY_ATTRIBUTES sa{};
        sa.nLength = sizeof(SECURITY_ATTRIBUTES);
        sa.bInheritHandle = TRUE;

        HANDLE h_stdin_read = nullptr;
        HANDLE h_stdout_write = nullptr;

        if (!CreatePipe(&h_stdin_read, &h_stdin_write, &sa, 0)) {
            error = "Failed to create stdin pipe";
            return false;
        }
        if (!SetHandleInformation(h_stdin_write, HANDLE_FLAG_INHERIT, 0)) {
            error = "Failed to set handle info on stdin";
            return false;
        }
        if (!CreatePipe(&h_stdout_read, &h_stdout_write, &sa, 0)) {
            error = "Failed to create stdout pipe";
            return false;
        }
        if (!SetHandleInformation(h_stdout_read, HANDLE_FLAG_INHERIT, 0)) {
            error = "Failed to set handle info on stdout";
            return false;
        }

        STARTUPINFOA si{};
        si.cb = sizeof(STARTUPINFOA);
        si.hStdInput = h_stdin_read;
        si.hStdOutput = h_stdout_write;
        si.hStdError = GetStdHandle(STD_ERROR_HANDLE);
        si.dwFlags |= STARTF_USESTDHANDLES;

        std::vector<char> cmd_buf(server_cmd.begin(), server_cmd.end());
        cmd_buf.push_back('\0');

        BOOL ok = CreateProcessA(
            nullptr, cmd_buf.data(), nullptr, nullptr, TRUE,
            CREATE_NO_WINDOW, nullptr, workspace_dir.empty() ? nullptr : workspace_dir.c_str(),
            &si, &proc_info
        );

        CloseHandle(h_stdin_read);
        CloseHandle(h_stdout_write);

        if (!ok) {
            error = "CreateProcess failed for \"" + server_cmd + "\" (Windows error " + std::to_string(GetLastError()) + ")";
            CloseHandle(h_stdin_write);
            CloseHandle(h_stdout_read);
            h_stdin_write = nullptr;
            h_stdout_read = nullptr;
            return false;
        }
#else
        if (pipe(pipe_stdin) < 0 || pipe(pipe_stdout) < 0) {
            error = "Failed to create POSIX pipes";
            return false;
        }

        child_pid = fork();
        if (child_pid < 0) {
            error = "Failed to fork child process";
            return false;
        }

        if (child_pid == 0) {
            // Child
            if (setpgid(0, 0) != 0) _exit(127);
            close(pipe_stdin[1]);
            close(pipe_stdout[0]);
            dup2(pipe_stdin[0], STDIN_FILENO);
            dup2(pipe_stdout[1], STDOUT_FILENO);
            close(pipe_stdin[0]);
            close(pipe_stdout[1]);

            if (!workspace_dir.empty()) {
                if (chdir(workspace_dir.c_str()) != 0) _exit(127);
            }

            execl("/bin/sh", "sh", "-c", server_cmd.c_str(), static_cast<char*>(nullptr));
            _exit(127);
        }

        // Parent
        (void)setpgid(child_pid, child_pid);
        close(pipe_stdin[0]);
        close(pipe_stdout[1]);
#endif
        return true;
    }

    void Stop() {
        if (!running.exchange(false)) return;

#ifdef _WIN32
        if (h_stdin_write) {
            CloseHandle(h_stdin_write);
            h_stdin_write = nullptr;
        }
        if (proc_info.hProcess) {
            TerminateProcess(proc_info.hProcess, 0);
            WaitForSingleObject(proc_info.hProcess, 1000);
            CloseHandle(proc_info.hProcess);
            CloseHandle(proc_info.hThread);
            proc_info = {};
        }
        if (reader_thread.joinable()) {
            reader_thread.join();
        }
        if (h_stdout_read) {
            CloseHandle(h_stdout_read);
            h_stdout_read = nullptr;
        }
#else
        if (pipe_stdin[1] != -1) {
            close(pipe_stdin[1]);
            pipe_stdin[1] = -1;
        }
        if (child_pid > 0) {
            const pid_t pid = child_pid;
            (void)kill(-pid, SIGTERM);
            (void)kill(pid, SIGTERM);

            int status = 0;
            const auto deadline = std::chrono::steady_clock::now() +
                std::chrono::milliseconds(250);
            while (child_pid == pid &&
                   std::chrono::steady_clock::now() < deadline) {
                const pid_t waited = waitpid(pid, &status, WNOHANG);
                if (waited == pid || (waited < 0 && errno == ECHILD)) {
                    child_pid = -1;
                    break;
                }
                if (waited < 0 && errno != EINTR) break;
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }

            (void)kill(-pid, SIGKILL);
            if (child_pid == pid) {
                while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
                child_pid = -1;
            }
        }
        if (reader_thread.joinable()) {
            reader_thread.join();
        }
        if (pipe_stdout[0] != -1) {
            close(pipe_stdout[0]);
            pipe_stdout[0] = -1;
        }
#endif
        {
            std::lock_guard<std::mutex> lock(diag_mutex);
            diagnostics.clear();
        }
        {
            std::lock_guard<std::mutex> lock(cb_mutex);
            pending_callbacks.clear();
            main_thread_queue.clear();
        }
    }

    bool SendRaw(const std::string& json_str) {
        if (!running) return false;
        std::string payload = "Content-Length: " + std::to_string(json_str.size()) + "\r\n\r\n" + json_str;
#ifdef _WIN32
        if (!h_stdin_write) return false;
        DWORD written = 0;
        return WriteFile(h_stdin_write, payload.data(), static_cast<DWORD>(payload.size()), &written, nullptr) && written == payload.size();
#else
        if (pipe_stdin[1] == -1) return false;
        ssize_t written = write(pipe_stdin[1], payload.data(), payload.size());
        return written == static_cast<ssize_t>(payload.size());
#endif
    }

    int SendRequest(const std::string& method, const json::Value& params, std::function<void(const json::Value&)> cb) {
        int id = next_req_id++;
        json::Value req;
        req.type = json::Type::Object;
        req.obj_val.push_back({"jsonrpc", json::Value("2.0")});
        req.obj_val.push_back({"id", json::Value(id)});
        req.obj_val.push_back({"method", json::Value(method)});
        req.obj_val.push_back({"params", params});

        if (cb) {
            std::lock_guard<std::mutex> lock(cb_mutex);
            pending_callbacks[id] = std::move(cb);
        }

        SendRaw(req.to_string());
        return id;
    }

    void SendNotification(const std::string& method, const json::Value& params) {
        json::Value notif;
        notif.type = json::Type::Object;
        notif.obj_val.push_back({"jsonrpc", json::Value("2.0")});
        notif.obj_val.push_back({"method", json::Value(method)});
        notif.obj_val.push_back({"params", params});
        SendRaw(notif.to_string());
    }

    void ReaderLoop() {
        std::string buffer;
        char chunk[4096];

        while (running) {
#ifdef _WIN32
            DWORD read_bytes = 0;
            if (!ReadFile(h_stdout_read, chunk, sizeof(chunk), &read_bytes, nullptr) || read_bytes == 0) {
                break;
            }
#else
            pollfd stdout_fd{};
            stdout_fd.fd = pipe_stdout[0];
            stdout_fd.events = POLLIN;
            const int poll_result = poll(&stdout_fd, 1, 100);
            if (poll_result == 0) continue;
            if (poll_result < 0) {
                if (errno == EINTR) continue;
                break;
            }
            ssize_t read_bytes = read(pipe_stdout[0], chunk, sizeof(chunk));
            if (read_bytes < 0 && errno == EINTR) continue;
            if (read_bytes <= 0) {
                break;
            }
#endif
            buffer.append(chunk, read_bytes);

            // Process full framed messages
            while (true) {
                size_t header_end = buffer.find("\r\n\r\n");
                if (header_end == std::string::npos) break;

                std::string headers = buffer.substr(0, header_end);
                size_t cl_pos = headers.find("Content-Length:");
                if (cl_pos == std::string::npos) {
                    buffer.erase(0, header_end + 4);
                    continue;
                }

                size_t len_start = cl_pos + 15;
                while (len_start < headers.size() && (headers[len_start] == ' ' || headers[len_start] == '\t')) len_start++;
                size_t len_end = headers.find("\r\n", len_start);
                if (len_end == std::string::npos) len_end = headers.size();

                size_t content_len = 0;
                try {
                    content_len = static_cast<size_t>(std::stoul(headers.substr(len_start, len_end - len_start)));
                } catch (...) {
                    buffer.erase(0, header_end + 4);
                    continue;
                }

                // Guard against integer overflow wrap-around and memory exhaustion DoS
                if (content_len > 50 * 1024 * 1024 || content_len > SIZE_MAX - (header_end + 4)) {
                    buffer.erase(0, header_end + 4);
                    continue;
                }

                if (buffer.size() < header_end + 4 + content_len) {
                    // Incomplete payload, wait for more data
                    break;
                }

                std::string body = buffer.substr(header_end + 4, content_len);
                buffer.erase(0, header_end + 4 + content_len);

                HandleMessage(body);
            }
        }
    }

    void HandleMessage(const std::string& body) {
        json::Value val;
        if (!json::Parse(body, val)) return;

        // 1. Response to our request
        if (val.has("id") && val["id"].is_num()) {
            int id = static_cast<int>(val["id"].num_val);
            std::function<void(const json::Value&)> cb;
            {
                std::lock_guard<std::mutex> lock(cb_mutex);
                auto it = pending_callbacks.find(id);
                if (it != pending_callbacks.end()) {
                    cb = std::move(it->second);
                    pending_callbacks.erase(it);
                }
            }
            if (cb) {
                std::lock_guard<std::mutex> lock(cb_mutex);
                main_thread_queue.push_back([cb = std::move(cb), val]() {
                    cb(val);
                });
            }
            return;
        }

        // 2. Diagnostics notification (textDocument/publishDiagnostics)
        if (val.has("method") && val["method"].str_val == "textDocument/publishDiagnostics") {
            const auto& params = val["params"];
            std::string uri = params["uri"].str_val;
            std::string norm_path = UriToPath(uri);

            std::vector<LspDiagnostic> diags;
            const auto& diag_arr = params["diagnostics"];
            if (diag_arr.is_arr()) {
                for (size_t i = 0; i < diag_arr.arr_val.size(); ++i) {
                    const auto& d = diag_arr[i];
                    LspDiagnostic item;
                    item.line = static_cast<int>(d["range"]["start"]["line"].num_val) + 1;
                    item.col = static_cast<int>(d["range"]["start"]["character"].num_val) + 1;
                    item.end_line = static_cast<int>(d["range"]["end"]["line"].num_val) + 1;
                    item.end_col = static_cast<int>(d["range"]["end"]["character"].num_val) + 1;
                    item.message = d["message"].str_val;
                    item.source = d["source"].str_val;
                    int sev = static_cast<int>(d["severity"].num_val);
                    if (sev >= 1 && sev <= 4) item.severity = static_cast<LspDiagnosticSeverity>(sev);
                    diags.push_back(std::move(item));
                }
            }

            {
                std::lock_guard<std::mutex> lock(diag_mutex);
                diagnostics[norm_path] = std::move(diags);
            }
        }
    }
};

// =============================================================================
// IrisLspClient Public Interface
// =============================================================================
IrisLspClient::IrisLspClient() : impl_(std::make_unique<Impl>()) {}
IrisLspClient::~IrisLspClient() = default;

bool IrisLspClient::Start(const std::string& server_cmd, const std::string& workspace_dir, std::string& error) {
    Stop();
    impl_->server_cmd = server_cmd;
    impl_->workspace_dir = workspace_dir;

    if (!impl_->StartProcess(error)) {
        return false;
    }
    impl_->running = true;
    impl_->reader_thread = std::thread(&Impl::ReaderLoop, impl_.get());

    // Send LSP 'initialize' request
    json::Value init_params;
    init_params.type = json::Type::Object;
    init_params.obj_val.push_back({"processId", json::Value(static_cast<int>(
#ifdef _WIN32
        GetCurrentProcessId()
#else
        getpid()
#endif
    ))});
    init_params.obj_val.push_back({"rootUri", json::Value(PathToUri(workspace_dir.empty() ? "." : workspace_dir))});

    json::Value caps;
    caps.type = json::Type::Object;
    init_params.obj_val.push_back({"capabilities", caps});

    impl_->position_encoding = LspPositionEncoding::Utf16;
    impl_->SendRequest("initialize", init_params, [this](const json::Value& response) {
        const json::Value& encoding =
            response["result"]["capabilities"]["positionEncoding"];
        if (encoding.is_str()) {
            if (encoding.str_val == "utf-8") {
                impl_->position_encoding = LspPositionEncoding::Utf8;
            } else if (encoding.str_val == "utf-32") {
                impl_->position_encoding = LspPositionEncoding::Utf32;
            } else if (encoding.str_val == "utf-16") {
                impl_->position_encoding = LspPositionEncoding::Utf16;
            }
        }
        // Send 'initialized' notification once server responds
        json::Value p;
        p.type = json::Type::Object;
        impl_->SendNotification("initialized", p);
    });

    return true;
}

void IrisLspClient::Stop() {
    if (impl_) impl_->Stop();
}

bool IrisLspClient::IsRunning() const {
    return impl_ && impl_->running;
}

std::string IrisLspClient::GetServerCommand() const {
    return impl_ ? impl_->server_cmd : "";
}

LspPositionEncoding IrisLspClient::GetPositionEncoding() const {
    return impl_ ? impl_->position_encoding : LspPositionEncoding::Utf16;
}
void IrisLspClient::NotifyDidOpen(const std::string& file_path, const std::string& language, const std::string& content) {
    if (!IsRunning()) return;
    json::Value params;
    params.type = json::Type::Object;

    json::Value doc;
    doc.type = json::Type::Object;
    doc.obj_val.push_back({"uri", json::Value(PathToUri(file_path))});
    doc.obj_val.push_back({"languageId", json::Value(language)});
    doc.obj_val.push_back({"version", json::Value(1)});
    doc.obj_val.push_back({"text", json::Value(content)});

    params.obj_val.push_back({"textDocument", doc});
    impl_->SendNotification("textDocument/didOpen", params);
}

void IrisLspClient::NotifyDidChange(const std::string& file_path, const std::string& content) {
    if (!IsRunning()) return;
    json::Value params;
    params.type = json::Type::Object;

    json::Value doc;
    doc.type = json::Type::Object;
    doc.obj_val.push_back({"uri", json::Value(PathToUri(file_path))});
    doc.obj_val.push_back({"version", json::Value(2)});

    json::Value change;
    change.type = json::Type::Object;
    change.obj_val.push_back({"text", json::Value(content)});

    json::Value changes;
    changes.type = json::Type::Array;
    changes.arr_val.push_back(change);

    params.obj_val.push_back({"textDocument", doc});
    params.obj_val.push_back({"contentChanges", changes});
    impl_->SendNotification("textDocument/didChange", params);
}

void IrisLspClient::NotifyDidClose(const std::string& file_path) {
    if (!IsRunning()) return;
    json::Value params;
    params.type = json::Type::Object;
    json::Value doc;
    doc.type = json::Type::Object;
    doc.obj_val.push_back({"uri", json::Value(PathToUri(file_path))});
    params.obj_val.push_back({"textDocument", doc});
    impl_->SendNotification("textDocument/didClose", params);
}

bool IrisLspClient::RequestHover(const std::string& file_path, int line_1based, int col_1based,
                                 std::function<void(const std::string&)> callback) {
    if (!IsRunning()) return false;
    json::Value params;
    params.type = json::Type::Object;

    json::Value doc;
    doc.type = json::Type::Object;
    doc.obj_val.push_back({"uri", json::Value(PathToUri(file_path))});
    params.obj_val.push_back({"textDocument", doc});

    json::Value pos;
    pos.type = json::Type::Object;
    pos.obj_val.push_back({"line", json::Value(line_1based - 1)});
    pos.obj_val.push_back({"character", json::Value(col_1based - 1)});
    params.obj_val.push_back({"position", pos});

    impl_->SendRequest("textDocument/hover", params, [cb = std::move(callback)](const json::Value& res) {
        if (!cb) return;
        std::string hover_text;
        const auto& result = res["result"];
        if (result.has("contents")) {
            const auto& contents = result["contents"];
            if (contents.is_str()) {
                hover_text = contents.str_val;
            } else if (contents.is_obj() && contents.has("value")) {
                hover_text = contents["value"].str_val;
            } else if (contents.is_arr()) {
                for (size_t i = 0; i < contents.arr_val.size(); ++i) {
                    if (i > 0) hover_text += "\n";
                    if (contents[i].is_str()) hover_text += contents[i].str_val;
                    else if (contents[i].is_obj() && contents[i].has("value")) hover_text += contents[i]["value"].str_val;
                }
            }
        }
        cb(hover_text);
    });
    return true;
}

bool IrisLspClient::RequestDefinition(const std::string& file_path, int line_1based, int col_1based,
                                      std::function<void(const std::vector<LspLocation>&)> callback) {
    if (!IsRunning()) return false;
    json::Value params;
    params.type = json::Type::Object;

    json::Value doc;
    doc.type = json::Type::Object;
    doc.obj_val.push_back({"uri", json::Value(PathToUri(file_path))});
    params.obj_val.push_back({"textDocument", doc});

    json::Value pos;
    pos.type = json::Type::Object;
    pos.obj_val.push_back({"line", json::Value(line_1based - 1)});
    pos.obj_val.push_back({"character", json::Value(col_1based - 1)});
    params.obj_val.push_back({"position", pos});

    impl_->SendRequest("textDocument/definition", params, [cb = std::move(callback)](const json::Value& res) {
        if (!cb) return;
        std::vector<LspLocation> locs;
        const auto& result = res["result"];
        auto parse_loc = [&locs](const json::Value& item) {
            if (!item.has("uri")) return;
            LspLocation loc;
            loc.uri = item["uri"].str_val;
            loc.file_path = UriToPath(loc.uri);
            loc.line = static_cast<int>(item["range"]["start"]["line"].num_val) + 1;
            loc.col = static_cast<int>(item["range"]["start"]["character"].num_val) + 1;
            locs.push_back(std::move(loc));
        };

        if (result.is_obj()) {
            parse_loc(result);
        } else if (result.is_arr()) {
            for (size_t i = 0; i < result.arr_val.size(); ++i) {
                parse_loc(result[i]);
            }
        }
        cb(locs);
    });
    return true;
}

bool IrisLspClient::RequestCompletion(const std::string& file_path, int line_1based, int col_1based,
                                      std::function<void(const std::vector<LspCompletionItem>&)> callback) {
    if (!IsRunning()) return false;
    json::Value params;
    params.type = json::Type::Object;

    json::Value doc;
    doc.type = json::Type::Object;
    doc.obj_val.push_back({"uri", json::Value(PathToUri(file_path))});
    params.obj_val.push_back({"textDocument", doc});

    json::Value pos;
    pos.type = json::Type::Object;
    pos.obj_val.push_back({"line", json::Value(line_1based - 1)});
    pos.obj_val.push_back({"character", json::Value(col_1based - 1)});
    params.obj_val.push_back({"position", pos});

    impl_->SendRequest("textDocument/completion", params, [cb = std::move(callback)](const json::Value& res) {
        if (!cb) return;
        std::vector<LspCompletionItem> items;
        const auto& result = res["result"];
        const json::Value* arr = nullptr;
        if (result.is_arr()) {
            arr = &result;
        } else if (result.is_obj() && result.has("items") && result["items"].is_arr()) {
            arr = &result["items"];
        }

        if (arr) {
            for (size_t i = 0; i < arr->arr_val.size() && items.size() < 50; ++i) {
                const auto& it = (*arr)[i];
                LspCompletionItem item;
                item.label = it["label"].str_val;
                item.detail = it["detail"].str_val;
                if (it["documentation"].is_str()) item.documentation = it["documentation"].str_val;
                else if (it["documentation"].is_obj()) item.documentation = it["documentation"]["value"].str_val;
                item.kind = static_cast<int>(it["kind"].num_val);
                items.push_back(std::move(item));
            }
        }
        cb(items);
    });
    return true;
}

bool IrisLspClient::RequestFormatting(const std::string& file_path, int tab_size, bool insert_spaces,
                                      std::function<void(const std::vector<LspTextEdit>&)> callback) {
    if (!IsRunning()) return false;
    json::Value params;
    params.type = json::Type::Object;

    json::Value doc;
    doc.type = json::Type::Object;
    doc.obj_val.push_back({"uri", json::Value(PathToUri(file_path))});
    params.obj_val.push_back({"textDocument", doc});

    json::Value options;
    options.type = json::Type::Object;
    options.obj_val.push_back({"tabSize", json::Value(tab_size)});
    options.obj_val.push_back({"insertSpaces", json::Value(insert_spaces)});
    params.obj_val.push_back({"options", options});

    impl_->SendRequest("textDocument/formatting", params, [cb = std::move(callback)](const json::Value& res) {
        if (!cb) return;
        std::vector<LspTextEdit> edits;
        const auto& result = res["result"];
        if (result.is_arr()) {
            for (size_t i = 0; i < result.arr_val.size(); ++i) {
                const auto& item = result[i];
                LspTextEdit edit;
                int start_line = 0, start_col = 0, end_line = 0, end_col = 0;
                edit.valid =
                    item.has("range") && item.has("newText") &&
                    item["newText"].is_str() &&
                    JsonNonnegativeInt(item["range"]["start"]["line"], start_line) &&
                    JsonNonnegativeInt(item["range"]["start"]["character"], start_col) &&
                    JsonNonnegativeInt(item["range"]["end"]["line"], end_line) &&
                    JsonNonnegativeInt(item["range"]["end"]["character"], end_col) &&
                    start_line < INT_MAX && start_col < INT_MAX &&
                    end_line < INT_MAX && end_col < INT_MAX;
                if (edit.valid) {
                    edit.start_line = start_line + 1;
                    edit.start_col = start_col + 1;
                    edit.end_line = end_line + 1;
                    edit.end_col = end_col + 1;
                    edit.new_text = item["newText"].str_val;
                }
                edits.push_back(std::move(edit));
            }
        }
        cb(edits);
    });
    return true;
}

std::vector<LspDiagnostic> IrisLspClient::GetDiagnostics(const std::string& file_path) const {
    if (!impl_) return {};
    std::string norm = std::filesystem::path(file_path).lexically_normal().string();
    std::lock_guard<std::mutex> lock(impl_->diag_mutex);
    auto it = impl_->diagnostics.find(norm);
    if (it != impl_->diagnostics.end()) return it->second;
    return {};
}

bool IrisLspClient::GetNextDiagnostic(const std::string& file_path, int current_line, LspDiagnostic& out_diag) const {
    auto diags = GetDiagnostics(file_path);
    if (diags.empty()) return false;

    std::sort(diags.begin(), diags.end(), [](const LspDiagnostic& a, const LspDiagnostic& b) {
        return a.line < b.line;
    });

    for (const auto& d : diags) {
        if (d.line > current_line) {
            out_diag = d;
            return true;
        }
    }
    // Wrap around
    out_diag = diags.front();
    return true;
}

void IrisLspClient::Update() {
    if (!impl_) return;
    std::vector<std::function<void()>> to_run;
    {
        std::lock_guard<std::mutex> lock(impl_->cb_mutex);
        if (!impl_->main_thread_queue.empty()) {
            to_run = std::move(impl_->main_thread_queue);
            impl_->main_thread_queue.clear();
        }
    }
    for (auto& fn : to_run) {
        if (fn) fn();
    }
}
