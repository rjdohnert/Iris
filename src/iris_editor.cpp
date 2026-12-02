#define _CRT_SECURE_NO_WARNINGS
#include "iris_console.h"
#include "iris_editor.h"
#include "iris_file_io.h"
#include "iris_fuzzy.h"
#include "iris_highlighter.h"
#include "iris_lsp.h"
#include "iris_script.h"
#include "iris_types.h"
#include "iris_git.h"
#include "iris_grep.h"
#include "iris_largefile.h"
#include "iris_theme.h"

#include <chrono>

#include <algorithm>
#include <atomic>
#include <charconv>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <exception>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>
#include <condition_variable>


// Shared immutable line storage: undo/redo snapshots become O(1) shared_ptr vector
// copies instead of duplicating every line's character data on every keystroke.
using LinePtr = std::shared_ptr<const std::string>;
using BufferType = std::vector<LinePtr>;

static std::string EscapeTerminalControls(std::string_view text) {
    std::string escaped;
    escaped.reserve(text.size());

    for (size_t i = 0; i < text.size();) {
        const unsigned char first = static_cast<unsigned char>(text[i]);
        if (first < 0x20 || first == 0x7F) {
            escaped.push_back('?');
            ++i;
            continue;
        }
        if (first < 0x80) {
            escaped.push_back(static_cast<char>(first));
            ++i;
            continue;
        }

        size_t length = 0;
        uint32_t codepoint = 0;
        if (first >= 0xC2 && first <= 0xDF) {
            length = 2;
            codepoint = first & 0x1F;
        } else if (first >= 0xE0 && first <= 0xEF) {
            length = 3;
            codepoint = first & 0x0F;
        } else if (first >= 0xF0 && first <= 0xF4) {
            length = 4;
            codepoint = first & 0x07;
        } else {
            escaped.push_back('?');
            ++i;
            continue;
        }

        if (i + length > text.size()) {
            escaped.push_back('?');
            ++i;
            continue;
        }

        bool valid = true;
        for (size_t j = 1; j < length; ++j) {
            const unsigned char continuation = static_cast<unsigned char>(text[i + j]);
            if ((continuation & 0xC0) != 0x80) {
                valid = false;
                break;
            }
            codepoint = (codepoint << 6) | (continuation & 0x3F);
        }
        if (valid && ((length == 2 && codepoint < 0x80) ||
                      (length == 3 && (codepoint < 0x800 ||
                                       (codepoint >= 0xD800 && codepoint <= 0xDFFF))) ||
                      (length == 4 && (codepoint < 0x10000 || codepoint > 0x10FFFF)))) {
            valid = false;
        }
        if (!valid) {
            escaped.push_back('?');
            ++i;
            continue;
        }

        if (codepoint >= 0x80 && codepoint <= 0x9F) {
            escaped.push_back('?');
        } else {
            escaped.append(text.data() + i, length);
        }
        i += length;
    }

    return escaped;
}

class IrisEditor : public IIrisEditorAPI {
private:
    struct EditSnapshot {
        BufferType buffer;
        int cursor_x = 0;
        int cursor_y = 0;
        bool modified = false;
    };

    struct BufferState {
        BufferType buffer;
        std::string filename;
        std::string buffer_name;
        Lang current_lang = Lang::Plain;
        std::vector<std::vector<SyntaxTokenType>> highlight_tokens;
        std::vector<HighlightState> highlight_end_states;
        std::vector<bool> highlight_valid;
        unsigned long long buffer_version = 0;
        int cursor_x = 0;
        int cursor_y = 0;
        int scroll_x = 0;
        int scroll_y = 0;
        bool modified = false;
        bool insert_mode = true;
        bool forward_dir = true;
        bool read_only = false;
        bool use_crlf = true;
        bool utf8_bom = false;
        bool final_newline = true;
        std::vector<EditSnapshot> undo_history;
        std::vector<EditSnapshot> redo_history;
        uint64_t last_undo_snapshot_tick = 0;
        std::unordered_map<std::string, int> bookmarks;
        std::filesystem::file_time_type disk_write_time{};
        bool disk_write_time_valid = false;
        bool external_change_pending = false;
        int save_version = 1; // ODS-5 style generation counter, incremented on each successful save
        unsigned long long journaled_version = 0; // buffer_version last flushed to the recovery journal

        // Multi-cursor support (Tier 3)
        struct ExtraCursor {
            int x = 0;
            int y = 0;
            int sel_x = 0;
            int sel_y = 0;
        };
        std::vector<ExtraCursor> extra_cursors;

        // Git gutter support (Tier 1)
        std::vector<GitGutterMark> git_gutter_marks;
        std::vector<std::string> git_head_lines;
        unsigned long long git_gutter_computed_version = 0;
        bool git_gutter_valid = false;

        // Hex / binary inspection mode (Tier 3)
        bool hex_mode = false;

        // Large file streaming (Tier 4)
        bool is_large_file = false;
        std::shared_ptr<IrisLargeFileReader> large_file_reader;
        std::vector<bool> large_line_truncated;
    };
    std::deque<BufferState> buffers;
    size_t active_buffer_index = 0;
    BufferState* active_buf = nullptr;

    // Copy-on-write line access: reading a line never allocates beyond the returned copy,
    // and writing a line only replaces that one shared_ptr slot (unrelated undo/redo
    // snapshots and other lines keep sharing their existing string storage).
    static std::string GetLine(const BufferState& b, int y) {
        if (b.is_large_file && b.large_file_reader) {
            if (y >= 0 && y < (int)b.buffer.size()) {
                if (b.buffer[y]) return *b.buffer[y];
                bool truncated = false;
                std::string line = b.large_file_reader->GetLine(static_cast<size_t>(y), &truncated);
                if (static_cast<size_t>(y) < b.large_line_truncated.size()) {
                    const_cast<BufferState&>(b).large_line_truncated[static_cast<size_t>(y)] = truncated;
                }
                const_cast<BufferState&>(b).buffer[y] = std::make_shared<const std::string>(std::move(line));
                return *b.buffer[y];
            }
            return std::string();
        }
        return (y >= 0 && y < (int)b.buffer.size() && b.buffer[y]) ? *b.buffer[y] : std::string();
    }
    static void SetLine(BufferState& b, int y, std::string value) {
        if (y >= 0 && y < (int)b.buffer.size()) b.buffer[y] = std::make_shared<const std::string>(std::move(value));
    }
    static void PushLine(BufferType& buf, std::string value) {
        buf.push_back(std::make_shared<const std::string>(std::move(value)));
    }
    static BufferType::iterator InsertLineAt(BufferType& buf, BufferType::iterator pos, std::string value) {
        return buf.insert(pos, std::make_shared<const std::string>(std::move(value)));
    }

    static std::string GetBufferNameFromPath(const std::string& path) {
        size_t last_slash = path.find_last_of("\\/");
        std::string name = (last_slash == std::string::npos) ? path : path.substr(last_slash + 1);
        for (char& c : name) c = (char)std::toupper((unsigned char)c);
        return name;
    }

    // Builds a collision-resistant recovery/journal file stem from the buffer name and its
    // absolute path, so two different files that share a base name (e.g. notes.txt in two
    // different folders) never overwrite each other's crash-recovery data.
    static std::string UniqueRecoveryStem(const BufferState& buffer) {
        std::error_code error;
        const std::filesystem::path absolute = std::filesystem::absolute(buffer.filename, error);
        std::string key = error ? buffer.filename : absolute.string();
        std::transform(key.begin(), key.end(), key.begin(), [](unsigned char c) {
            return static_cast<char>(c >= 'a' && c <= 'z' ? c - ('a' - 'A') : c);
        });
        uint64_t hash = UINT64_C(14695981039346656037);
        for (const unsigned char c : key) {
            hash ^= c;
            hash *= UINT64_C(1099511628211);
        }
        char hashHex[17];
        std::snprintf(hashHex, sizeof(hashHex), "%016llx", static_cast<unsigned long long>(hash));
        std::string safeName;
        safeName.reserve(buffer.buffer_name.size());
        for (char c : buffer.buffer_name) {
            const bool invalid = c == '\\' || c == '/' || c == ':' || c == '*' || c == '?' || c == '"' || c == '<' || c == '>' || c == '|';
            safeName.push_back(invalid ? '_' : c);
        }
        return safeName + "." + hashHex;
    }

    static bool LoadBufferFromFile(BufferState& target, const std::string& path, bool& is_new, std::string& error) {
        if (IrisLargeFileReader::IsLargeFile(path, 25 * 1024 * 1024)) {
            target.large_file_reader = std::make_shared<IrisLargeFileReader>();
            if (target.large_file_reader->Open(path, error)) {
                target.is_large_file = true;
                target.buffer.resize(target.large_file_reader->GetLineCount(), nullptr);
                target.large_line_truncated.assign(target.buffer.size(), false);
                target.read_only = true;
                target.use_crlf = true;
                target.utf8_bom = false;
                target.final_newline = true;
                is_new = false;
                return true;
            }
        }

        std::string contents;
        const FileReadResult result = ReadFileBytes(std::filesystem::path(path), contents, error);
        if (result == FileReadResult::Error) return false;

        BufferType loaded;
        bool use_crlf = true;
        bool utf8_bom = false;
        bool final_newline = true;
        is_new = result == FileReadResult::Missing;
        if (is_new) {
            PushLine(loaded, "");
        } else {
            final_newline = !contents.empty() && contents.back() == '\n';
            utf8_bom = contents.size() >= 3 &&
            static_cast<unsigned char>(contents[0]) == 0xEF &&
            static_cast<unsigned char>(contents[1]) == 0xBB &&
            static_cast<unsigned char>(contents[2]) == 0xBF;
            const size_t start = utf8_bom ? 3 : 0;
            use_crlf = contents.find("\r\n", start) != std::string::npos;
            std::string line;
            for (size_t index = start; index < contents.size(); ++index) {
                if (contents[index] == '\n') {
                    if (!line.empty() && line.back() == '\r') line.pop_back();
                    PushLine(loaded, std::move(line));
                    line.clear();
                } else {
                    line.push_back(contents[index]);
                }
            }
            if (!line.empty() || contents.empty() || contents.back() != '\n') PushLine(loaded, std::move(line));
            if (loaded.empty()) PushLine(loaded, "");
        }

        target.buffer = std::move(loaded);
        target.use_crlf = use_crlf;
        target.utf8_bom = utf8_bom;
        target.final_newline = final_newline;
        std::error_code time_error;
        target.disk_write_time = is_new ? std::filesystem::file_time_type{} :
            std::filesystem::last_write_time(path, time_error);
        target.disk_write_time_valid = !is_new && !time_error;
        target.external_change_pending = false;
        return true;
    }

    static bool IsFileReadOnly(const std::filesystem::path& path) {
        std::error_code ec;
        auto st = std::filesystem::status(path, ec);
        if (ec) return false;
        return (st.permissions() & std::filesystem::perms::owner_write) == std::filesystem::perms::none;
    }

    static std::filesystem::path UserDataDirectory() {
        const char* localappdata = std::getenv("LOCALAPPDATA");
        if (localappdata != nullptr && localappdata[0] != '\0') {
            return std::filesystem::path(localappdata);
        }
        const char* xdg_data = std::getenv("XDG_DATA_HOME");
        if (xdg_data != nullptr && xdg_data[0] != '\0') {
            return std::filesystem::path(xdg_data);
        }
        const char* userprofile = std::getenv("USERPROFILE");
        if (userprofile != nullptr && userprofile[0] != '\0') {
            return std::filesystem::path(userprofile) / "AppData" / "Local";
        }
        const char* home = std::getenv("HOME");
        if (home != nullptr && home[0] != '\0') {
            return std::filesystem::path(home) / ".local" / "share";
        }
        return {};
    }

    void LoadPreferences() {
        const std::filesystem::path user_data = UserDataDirectory();
        if (user_data.empty()) {
            preferences_path.clear();
            std::cerr << "iris: unable to locate per-user preferences directory\n";
            return;
        }
        preferences_path = user_data / "CrossShell" / "iris.ini";
        std::string contents;
        std::string read_error;
        const FileReadResult result = ReadFileBytes(preferences_path, contents, read_error);
        if (result == FileReadResult::Error) {
            std::cerr << "iris: unable to load preferences: " << read_error << '\n';
            return;
        }
        std::istringstream file(std::move(contents));
        std::string line;
        while (std::getline(file, line)) {
            const size_t equals = line.find('=');
            if (equals == std::string::npos) continue;
            const std::string key = line.substr(0, equals), value = line.substr(equals + 1);
            if (key == "tab_width") {
                int parsed = 0;
                const auto parse_result = std::from_chars(value.data(), value.data() + value.size(), parsed);
                if (parse_result.ec == std::errc{} && parse_result.ptr == value.data() + value.size() &&
                    parsed >= 1 && parsed <= 16) {
                    tab_width = parsed;
                } else {
                    std::cerr << "iris: ignoring invalid tab_width preference\n";
                }
            }
            else if (key == "line_numbers") show_line_numbers = value == "1";
            else if (key == "highlight") syntax_highlighting = value != "0";
            else if (key == "wrap") word_wrap = value == "1";
            else if (key == "case") search_case_sensitive = value != "0";
            else if (key == "word") search_whole_word = value == "1";
            else if (key == "theme") {
                if (IrisThemeManager::SetTheme(value)) {
                    // Modern 24-bit TrueColor or custom registered theme
                } else {
                    static const std::unordered_map<std::string, IrisTheme> themes = {
                        {"DEFAULT", IrisTheme::Default}, {"BLACK", IrisTheme::Black}, {"ORANGE", IrisTheme::Orange},
                        {"GREEN", IrisTheme::Green}, {"RED", IrisTheme::Red}, {"BLUE", IrisTheme::Blue}, {"PINK", IrisTheme::Pink}
                    };
                    auto found = themes.find(value);
                    if (found != themes.end()) {
                        current_theme = found->second;
                        IrisThemeManager::SetTheme(value);
                    }
                }
            }
        }
    }

    void SavePreferences() const {
        if (preferences_path.empty()) return;
        try {
            std::error_code error;
            std::filesystem::create_directories(preferences_path.parent_path(), error);
            if (error) {
                std::cerr << "iris: unable to create preference directory: " << error.message() << '\n';
                return;
            }
            std::string contents = "tab_width=" + std::to_string(tab_width) +
                "\nline_numbers=" + std::to_string(show_line_numbers) +
                "\nhighlight=" + std::to_string(syntax_highlighting) +
                "\nwrap=" + std::to_string(word_wrap) +
                "\ncase=" + std::to_string(search_case_sensitive) +
                "\nword=" + std::to_string(search_whole_word) +
                "\ntheme=" + ThemeName(current_theme) + "\n";
            std::string write_error;
            if (!WriteFileAtomically(preferences_path, contents, false, write_error)) {
                std::cerr << "iris: unable to save preferences: " << write_error << '\n';
            }
        } catch (const std::bad_alloc&) {
            std::cerr << "iris: unable to save preferences: not enough memory\n";
        } catch (const std::filesystem::filesystem_error& error) {
            std::cerr << "iris: unable to save preferences: " << error.what() << '\n';
        }
    }

    void CheckExternalChanges() {
        if (active_buf->filename.empty() || active_buf->filename == "NONAME.TXT") return;
        std::error_code error;
        const auto current = std::filesystem::last_write_time(active_buf->filename, error);
        if (!error && active_buf->disk_write_time_valid && current != active_buf->disk_write_time) {
            active_buf->external_change_pending = true;
            message = "%IRIS-W-CHANGED, File changed on disk; use RELOAD to discard buffer changes";
        }
    }

    void WriteRecoveryFiles() const {
        try {
            for (const auto& buffer : buffers) {
                if (!buffer.modified) continue;
                const std::filesystem::path output = JournalPathFor(buffer);
                if (output.empty()) {
                    std::cerr << "iris: unable to locate per-user recovery directory\n";
                    return;
                }
                std::string contents;
                const char* newline = buffer.use_crlf ? "\r\n" : "\n";
                for (size_t i = 0; i < buffer.buffer.size(); ++i) {
                    contents += GetLine(buffer, static_cast<int>(i));
                    if (i + 1 < buffer.buffer.size() || buffer.final_newline) contents += newline;
                }
                std::string write_error;
                if (!WriteFileAtomically(output, contents, false, write_error)) {
                    std::cerr << "iris: unable to write recovery file: " << write_error << '\n';
                }
            }
        } catch (const std::bad_alloc&) {
            std::cerr << "iris: unable to write recovery files: not enough memory\n";
        } catch (const std::filesystem::filesystem_error& error) {
            std::cerr << "iris: unable to write recovery files: " << error.what() << '\n';
        }
    }

    void LoadActiveBufferState(size_t new_index) {
        if (buffers.empty()) {
            active_buf = nullptr;
            return;
        }
        if (new_index >= buffers.size()) new_index = buffers.size() - 1;
        active_buffer_index = new_index;
        active_buf = &buffers[active_buffer_index];
        rendered_valid = false;
        needs_render = true;
    }

    
    
    
    std::string message = "IRIS 7.6.1  Press Ctrl+Z for Command prompt, F1 for GOLD key. Type HELP for manual.";
    std::string command_input = "";
    std::string clipboard;
    std::vector<std::string> command_history;
    int command_history_index = -1;
    std::string frame_buffer;
    
    
    
    

    
    
    
    
    int help_scroll_y = 0;
    int pending_help_scroll_lines = 0;

    // Snapshot of the last painted frame, used to redraw scrolls incrementally.
    
    bool rendered_valid = false;
    unsigned long long rendered_buffer_version = 0;
    int rendered_scroll_x = 0;
    int rendered_scroll_y = 0;
    int rendered_width = 0;
    int rendered_height = 0;
    bool rendered_selection = false;
    std::string rendered_status;
    std::string rendered_footer;

    
    
    
    bool in_command_mode = false;
    
    bool in_help_mode = false;
    bool gold_armed = false;
    bool running = true;
    bool needs_render = true;
    bool selecting = false;
    int sel_start_x = 0, sel_start_y = 0;
    std::string last_search;
    bool search_case_sensitive = true;
    bool search_whole_word = false;
    bool syntax_highlighting = true;
    bool show_line_numbers = false;
    bool word_wrap = false;
    int tab_width = 4;
    IrisTheme current_theme = IrisTheme::Default;
    bool rectangular_selection = false;
    std::filesystem::path preferences_path;
    std::string pending_recovery_path;

    // GOLD (F1/PF1) key state and the GOLD-K/GOLD-E learn-execute macro buffer.
    bool learning = false;
    bool replaying_learn = false;
    std::vector<IrisKeyEvent> learn_buffer;
    bool learn_has_content = false;

    // Two-window (split screen) support: horizontal or vertical.
    enum class SplitMode { None, Horizontal, Vertical };
    SplitMode split_mode = SplitMode::None;
    bool split_view = false;
    size_t other_buffer_index = 0;
    int other_scroll_y = 0;
    bool active_pane_is_secondary = false;

    // Git integration (Tier 1)
    std::string git_branch;

    // Bracket matching & Auto-close (Tier 2)
    bool bracket_match_enabled = true;
    bool auto_close_enabled = false;

    // Persistent undo across sessions (Tier 3)
    bool persistent_undo_enabled = true;

    // FILL / autoindent formatting state.
    int left_margin = 0;
    int right_margin = 79;
    bool auto_indent = false;

    // Per-buffer EXIT confirmation ("Save changes to <buffer>? Y/N").
    bool in_exit_confirm = false;
    std::vector<size_t> exit_confirm_pending;
    size_t exit_confirm_cursor = 0;

    struct JournalWriteRequest {
        std::string contents;
        unsigned long long version = 0;
        bool remove = false;
    };
    struct JournalWriteResult {
        unsigned long long version = 0;
        bool succeeded = false;
        std::string error;
    };

    // Background journal writer: decouples journal disk I/O from the input loop.
    std::thread journal_writer_thread;
    std::mutex journal_writer_mutex;
    std::condition_variable journal_writer_cv;
    std::atomic<bool> journal_writer_running{false};
    bool journal_writer_stop = false;
    std::map<std::filesystem::path, JournalWriteRequest> journal_writer_queue;
    std::map<std::filesystem::path, unsigned long long> journal_queued_versions;
    std::map<std::filesystem::path, JournalWriteResult> journal_writer_results;

    ConsoleSession console;
    bool console_cleaned_up = false;
    bool console_ready = false;
    bool read_only_session = false;
    std::string startup_error;
    IrisScriptEngine script_engine;
    IrisLspClient lsp_client;

    // Fuzzy Picker
    enum class FuzzyPickerKind { Files, Buffers };
    bool in_fuzzy_picker = false;
    FuzzyPickerKind fuzzy_picker_kind = FuzzyPickerKind::Files;
    std::string fuzzy_query;
    std::vector<std::string> fuzzy_candidates;
    std::vector<FuzzyMatchResult> fuzzy_matches;
    int fuzzy_selected_idx = 0;

    void StartFuzzyPicker(FuzzyPickerKind kind) {
        in_fuzzy_picker = true;
        fuzzy_picker_kind = kind;
        fuzzy_query.clear();
        fuzzy_selected_idx = 0;
        if (kind == FuzzyPickerKind::Files) {
            fuzzy_candidates = IrisFuzzyMatcher::ScanFiles(".", 5000);
        } else {
            fuzzy_candidates.clear();
            for (const auto& b : buffers) {
                fuzzy_candidates.push_back(b.buffer_name);
            }
        }
        UpdateFuzzyMatches();
        rendered_valid = false;
    }

    void UpdateFuzzyMatches() {
        fuzzy_matches = IrisFuzzyMatcher::FilterAndRank(fuzzy_query, fuzzy_candidates, 10);
        if (fuzzy_selected_idx >= static_cast<int>(fuzzy_matches.size())) {
            fuzzy_selected_idx = (std::max)(0, static_cast<int>(fuzzy_matches.size()) - 1);
        }
    }

    // Project Grep Picker (Tier 1)
    bool in_grep_picker = false;
    std::string grep_query;
    std::vector<GrepMatch> grep_matches;
    int grep_selected_idx = 0;

    void StartGrepPicker(const std::string& initial_query = "") {
        in_grep_picker = true;
        in_fuzzy_picker = false;
        grep_query = initial_query;
        grep_selected_idx = 0;
        UpdateGrepMatches();
        rendered_valid = false;
    }

    void UpdateGrepMatches() {
        if (grep_query.empty()) {
            grep_matches.clear();
        } else {
            grep_matches = IrisGrep::Search(grep_query, ".", false, 200);
        }
        if (grep_selected_idx >= static_cast<int>(grep_matches.size())) {
            grep_selected_idx = (std::max)(0, static_cast<int>(grep_matches.size()) - 1);
        }
    }

    static std::string GetFullBufferText(const BufferState& b) {
        std::string out;
        for (size_t i = 0; i < b.buffer.size(); ++i) {
            if (i > 0) out += "\n";
            out += GetLine(b, static_cast<int>(i));
        }
        return out;
    }

    static bool IsUtf8ContinuationByte(unsigned char value) {
        return (value & 0xC0) == 0x80;
    }

    static int Utf8Previous(const std::string& text, int offset) {
        if (offset <= 0) return 0;
        int previous = offset - 1;
        while (previous > 0 && IsUtf8ContinuationByte(static_cast<unsigned char>(text[previous]))) {
            --previous;
        }
        return previous;
    }

    static int Utf8Next(const std::string& text, int offset) {
        if (offset >= static_cast<int>(text.size())) return static_cast<int>(text.size());
        int next = offset + 1;
        while (next < static_cast<int>(text.size()) && IsUtf8ContinuationByte(static_cast<unsigned char>(text[next]))) {
            ++next;
        }
        return next;
    }

    static uint32_t Utf8CodePoint(const std::string& text, int offset) {
        if (offset < 0 || offset >= static_cast<int>(text.size())) return 0;
        const unsigned char first = static_cast<unsigned char>(text[offset]);
        if (first < 0x80) return first;
        const int next = Utf8Next(text, offset);
        const int len = next - offset;
        if (len < 1 || len > 4) return '?';
        uint32_t codePoint = first & ((1u << (7 - len)) - 1u);
        for (int index = offset + 1; index < next; ++index) {
            codePoint = (codePoint << 6) | (static_cast<unsigned char>(text[index]) & 0x3Fu);
        }
        return codePoint;
    }

    static int Utf8DisplayWidth(const std::string& text, int offset) {
        if (offset < 0 || offset >= static_cast<int>(text.size())) return 0;
        const uint32_t codePoint = Utf8CodePoint(text, offset);
        if ((codePoint >= 0x0300 && codePoint <= 0x036F) ||
            (codePoint >= 0x1AB0 && codePoint <= 0x1AFF) ||
            (codePoint >= 0x1DC0 && codePoint <= 0x1DFF) ||
            (codePoint >= 0x20D0 && codePoint <= 0x20FF) ||
            (codePoint >= 0xFE20 && codePoint <= 0xFE2F)) {
            return 0;
        }
        if ((codePoint >= 0x1100 && codePoint <= 0x115F) ||
            (codePoint >= 0x2E80 && codePoint <= 0xA4CF) ||
            (codePoint >= 0xAC00 && codePoint <= 0xD7A3) ||
            (codePoint >= 0xF900 && codePoint <= 0xFAFF) ||
            (codePoint >= 0xFE10 && codePoint <= 0xFE19) ||
            (codePoint >= 0xFE30 && codePoint <= 0xFE6F) ||
            (codePoint >= 0xFF00 && codePoint <= 0xFF60) ||
            (codePoint >= 0xFFE0 && codePoint <= 0xFFE6) ||
            (codePoint >= 0x1F300 && codePoint <= 0x1FAFF)) {
            return 2;
        }
        return 1;
    }

    static uint64_t CurrentTickMs() {
        return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count());
    }

    void SaveUndoSnapshot() {
        const uint64_t now = CurrentTickMs();
        if (active_buf->last_undo_snapshot_tick != 0 && now - active_buf->last_undo_snapshot_tick < 500) return;
        EditSnapshot snapshot;
        snapshot.buffer = active_buf->buffer;
        snapshot.cursor_x = active_buf->cursor_x;
        snapshot.cursor_y = active_buf->cursor_y;
        snapshot.modified = active_buf->modified;
        active_buf->undo_history.push_back(std::move(snapshot));
        if (active_buf->undo_history.size() > 100) active_buf->undo_history.erase(active_buf->undo_history.begin());
        active_buf->redo_history.clear();
        active_buf->last_undo_snapshot_tick = now;
    }

    void RestoreSnapshot(EditSnapshot&& snapshot, std::vector<EditSnapshot>& destination, const char* action) {
        EditSnapshot current;
        current.buffer = std::move(active_buf->buffer);
        current.cursor_x = active_buf->cursor_x;
        current.cursor_y = active_buf->cursor_y;
        current.modified = active_buf->modified;
        destination.push_back(std::move(current));
        active_buf->buffer = std::move(snapshot.buffer);
        active_buf->cursor_x = snapshot.cursor_x;
        active_buf->cursor_y = snapshot.cursor_y;
        active_buf->modified = snapshot.modified;
        selecting = false;
        SyncHighlightStorage();
        InvalidateHighlightFrom(0);
        message = action;
    }

    void Undo() {
        if (active_buf->undo_history.empty()) { message = "Nothing to undo"; return; }
        EditSnapshot snapshot = std::move(active_buf->undo_history.back());
        active_buf->undo_history.pop_back();
        RestoreSnapshot(std::move(snapshot), active_buf->redo_history, "Undo");
    }

    void Redo() {
        if (active_buf->redo_history.empty()) { message = "Nothing to redo"; return; }
        EditSnapshot snapshot = std::move(active_buf->redo_history.back());
        active_buf->redo_history.pop_back();
        RestoreSnapshot(std::move(snapshot), active_buf->undo_history, "Redo");
    }

    void SyncHighlightStorage() {
        const size_t lineCount = active_buf->buffer.size();
        active_buf->highlight_tokens.resize(lineCount);
        active_buf->highlight_end_states.resize(lineCount);
        active_buf->highlight_valid.resize(lineCount, false);
    }

    void InvalidateHighlightLine(int line) {
        if (line < 0 || line >= static_cast<int>(active_buf->buffer.size())) return;
        SyncHighlightStorage();
        active_buf->highlight_valid[line] = false;
        ++active_buf->buffer_version;
    }

    void InvalidateHighlightFrom(int firstLine) {
        ++active_buf->buffer_version;
        SyncHighlightStorage();
        const size_t lineCount = active_buf->buffer.size();
        for (size_t line = static_cast<size_t>((std::max)(0, firstLine)); line < lineCount; ++line) {
            active_buf->highlight_valid[line] = false;
        }
    }

    void EnsureHighlightThrough(int lastLine) {
        if (active_buf->buffer.empty() || lastLine < 0) return;

        lastLine = (std::min)(lastLine, static_cast<int>(active_buf->buffer.size()) - 1);
        SyncHighlightStorage();

        int firstInvalid = 0;
        while (firstInvalid <= lastLine && active_buf->highlight_valid[firstInvalid]) ++firstInvalid;
        if (firstInvalid > lastLine) return;

        HighlightState state{};
        if (firstInvalid > 0) state = active_buf->highlight_end_states[firstInvalid - 1];
        for (int line = firstInvalid; line <= lastLine; ++line) {
            HighlightState nextEndState{};
            active_buf->highlight_tokens[line] = Highlighter::HighlightLine(
                GetLine(*active_buf, line), active_buf->current_lang, state, &nextEndState);
            const bool stateUnchanged = active_buf->highlight_valid[line] && (nextEndState == active_buf->highlight_end_states[line]);
            active_buf->highlight_end_states[line] = nextEndState;
            active_buf->highlight_valid[line] = true;
            state = nextEndState;
            if (stateUnchanged && line + 1 <= lastLine && active_buf->highlight_valid[line + 1]) {
                break;
            }
        }
    }

    int VisualColumn(int lineIndex, int byteOffset) const {
        if (lineIndex < 0 || lineIndex >= static_cast<int>(active_buf->buffer.size())) return 0;
        const std::string line = GetLine(*active_buf, lineIndex);
        const int limit = (std::min)(byteOffset, static_cast<int>(line.size()));
        int column = 0;
        for (int offset = 0; offset < limit;) {
            if (line[offset] == '\t') {
                column += tab_width - (column % tab_width);
                ++offset;
            } else {
                column += Utf8DisplayWidth(line, offset);
                offset = Utf8Next(line, offset);
            }
        }
        return column;
    }

    int VisualToByteIndex(const std::string& line, int visual_col) const {
        int char_idx = 0;
        int visual_x = 0;
        int len = (int)line.size();
        while (char_idx < len && visual_x < visual_col) {
            if (line[char_idx] == '\t') {
                int tabWidth = tab_width - (visual_x % tab_width);
                if (visual_x + tabWidth > visual_col) break;
                visual_x += tabWidth;
                char_idx++;
            } else {
                int width = Utf8DisplayWidth(line, char_idx);
                if (visual_x + width > visual_col) break; // Don't overshoot
                visual_x += width;
                char_idx = Utf8Next(line, char_idx);
            }
        }
        return char_idx;
    }

    std::string ToUpper(std::string s) {
        for (char& c : s) c = (char)std::toupper((unsigned char)c);
        return s;
    }

    std::string Trim(const std::string& s) {
        size_t start = s.find_first_not_of(" \t\r\n");
        if (start == std::string::npos) return "";
        size_t end = s.find_last_not_of(" \t\r\n");
        return s.substr(start, end - start + 1);
    }

    bool ParsePathArgument(const std::string& input, std::string& path) {
        const std::string value = Trim(input);
        if (value.empty()) return false;
        if (value.front() != '"') {
            path = value;
            return true;
        }
        if (value.size() < 2 || value.back() != '"') return false;
        path.clear();
        for (size_t i = 1; i + 1 < value.size(); ++i) {
            if (value[i] == '"') {
                if (i + 1 >= value.size() - 1 || value[i + 1] != '"') return false;
                ++i;
            }
            path.push_back(value[i]);
        }
        return !path.empty();
    }

public:
    IrisEditor(const std::vector<std::string>& files, bool ro = false) {
        read_only_session = ro;
        if (!console.Initialize(startup_error)) {
            message = startup_error;
            return;
        }
        console_ready = true;
        LoadPreferences();

        if (!files.empty()) {
            for (const auto& file : files) {
                BufferState b;
                b.filename = file;
                b.buffer_name = GetBufferNameFromPath(file);
                b.read_only = ro;

                bool is_new = false;
                std::string load_error;
                if (!LoadBufferFromFile(b, file, is_new, load_error)) {
                    startup_error = "unable to load \"" + file + "\": " + load_error;
                    return;
                }
                b.current_lang = Highlighter::DetectLanguage(file);

                if (IsFileReadOnly(file)) { b.read_only = true; }

                b.highlight_tokens.resize(b.buffer.size());
                b.highlight_end_states.resize(b.buffer.size(), HighlightState{});
                b.highlight_valid.resize(b.buffer.size(), false);

                buffers.push_back(std::move(b));
            }
        }

        if (buffers.empty()) {
            BufferState b;
            PushLine(b.buffer, "");
            b.filename = "NONAME.TXT";
            b.buffer_name = "MAIN";
            b.read_only = ro;
            b.highlight_tokens.resize(1);
            b.highlight_end_states.resize(1, HighlightState{});
            b.highlight_valid.resize(1, false);
            buffers.push_back(std::move(b));
        }

        LoadActiveBufferState(0);
        InvalidateHighlightFrom(0);
        git_branch = IrisGit::GetBranch(".");
        if (active_buf) {
            LoadPersistentUndo(*active_buf);
            UpdateGitGutter(*active_buf);
        }
        message = "IRIS 7.6.1  Press Ctrl+PageUp/PageDown to switch buffers. Press Ctrl+Z for commands.";

        for (const auto& buffer : buffers) {
            std::error_code error;
            const std::filesystem::path journal_path = JournalPathFor(buffer);
            if (!journal_path.empty() && std::filesystem::exists(journal_path, error) && !error) {
                message = "%IRIS-I-JOURNAL, Journal file found for " + buffer.buffer_name + "; type RECOVER to restore";
                break;
            }
        }

        StartJournalWriterThread();

        std::string script_err;
        if (script_engine.Initialize(this, script_err)) {
            script_engine.AutoLoadInitScripts();
        }
    }

    ~IrisEditor() {
        StopJournalWriterThread();
        if (console.ShutdownRequested()) WriteRecoveryFiles();
        SavePreferences();
        CleanupConsole();
        console.Restore();
    }

    // Journal writes are handed off to a background thread so a slow disk/network
    // share never stalls the interactive input loop; only the already-serialized
    // content string crosses threads, never the live buffer itself.
    void StartJournalWriterThread() {
        if (journal_writer_running.exchange(true)) return;
        journal_writer_thread = std::thread([this]() {
            while (true) {
                std::unique_lock<std::mutex> lock(journal_writer_mutex);
                journal_writer_cv.wait(lock, [this]() { return !journal_writer_queue.empty() || journal_writer_stop; });
                if (journal_writer_queue.empty()) {
                    if (journal_writer_stop) return;
                    continue;
                }
                auto it = journal_writer_queue.begin();
                std::filesystem::path path = it->first;
                JournalWriteRequest request = std::move(it->second);
                journal_writer_queue.erase(it);
                lock.unlock();

                std::string write_error;
                bool succeeded = false;
                try {
                    if (request.remove) {
                        std::error_code remove_error;
                        std::filesystem::remove(path, remove_error);
                        succeeded = !remove_error;
                        if (remove_error) write_error = "unable to remove stale journal: " + remove_error.message();
                    } else {
                        succeeded = WriteFileAtomically(path, request.contents, false, write_error);
                    }
                } catch (const std::bad_alloc&) {
                    write_error = "not enough memory to write journal";
                } catch (const std::filesystem::filesystem_error& error) {
                    write_error = error.what();
                }

                lock.lock();
                journal_writer_results[path] = {request.version, succeeded, std::move(write_error)};
                auto queued = journal_queued_versions.find(path);
                if (queued != journal_queued_versions.end() && queued->second == request.version) {
                    journal_queued_versions.erase(queued);
                }
            }
        });
    }

    void StopJournalWriterThread() {
        if (!journal_writer_running.exchange(false)) return;
        {
            std::lock_guard<std::mutex> lock(journal_writer_mutex);
            journal_writer_stop = true;
        }
        journal_writer_cv.notify_all();
        if (journal_writer_thread.joinable()) journal_writer_thread.join();
    }

    void LoadFile(const std::string& path) {
        bool is_new = false;
        std::string error;
        if (!LoadBufferFromFile(*active_buf, path, is_new, error)) {
            message = "%IRIS-E-READ, " + error;
            return;
        }
        message = is_new ? "[New File: " + path + "]" :
            std::to_string(active_buf->buffer.size()) + " lines read from file " + path;
        active_buf->current_lang = Highlighter::DetectLanguage(path);
        InvalidateHighlightFrom(0);
        active_buf->modified = false;
        active_buf->cursor_x = active_buf->cursor_y = 0;

        active_buf->read_only = read_only_session || IsFileReadOnly(path);
        LoadPersistentUndo(*active_buf);
        UpdateGitGutter(*active_buf);
    }

    void QueueJournalRemoval(const std::filesystem::path& path) {
        if (path.empty()) return;
        {
            std::lock_guard<std::mutex> lock(journal_writer_mutex);
            journal_writer_results.erase(path);
            journal_writer_queue[path] = {
                {}, active_buf->buffer_version, true
            };
            journal_queued_versions[path] = active_buf->buffer_version;
        }
        journal_writer_cv.notify_all();
    }

    bool SaveFile(const std::string& path) {
        std::error_code same_path_error;
        const bool same_path = path == active_buf->filename ||
            (!active_buf->filename.empty() && std::filesystem::equivalent(
                std::filesystem::path(path), std::filesystem::path(active_buf->filename), same_path_error));
        if (read_only_session || (active_buf->read_only && same_path)) {
            std::cout << "\a";
            std::cout.flush();
            message = "%IRIS-E-READONLY, Buffer is read-only; modifications not allowed";
            return false;
        }
        std::string contents;
        try {
            const size_t newline_size = active_buf->use_crlf ? 2 : 1;
            size_t total_size = active_buf->utf8_bom ? 3 : 0;
            for (size_t i = 0; i < active_buf->buffer.size(); ++i) {
                const bool write_newline = i + 1 < active_buf->buffer.size() || active_buf->final_newline;
                const auto& line = active_buf->buffer[i];
                if (line->size() > contents.max_size() - total_size ||
                    (write_newline && newline_size > contents.max_size() - total_size - line->size())) {
                    message = "%IRIS-E-WRITE, buffer is too large to save";
                    return false;
                }
                total_size += line->size() + (write_newline ? newline_size : 0);
            }
            contents.reserve(total_size);
            if (active_buf->utf8_bom) contents.append("\xEF\xBB\xBF", 3);
            const char* newline = active_buf->use_crlf ? "\r\n" : "\n";
            for (size_t i = 0; i < active_buf->buffer.size(); ++i) {
                const auto& line = active_buf->buffer[i];
                contents.append(*line);
                if (i + 1 < active_buf->buffer.size() || active_buf->final_newline) {
                    contents.append(newline);
                }
            }
        } catch (const std::bad_alloc&) {
            message = "%IRIS-E-WRITE, not enough memory to prepare file";
            return false;
        }

        std::string error;
        if (!WriteFileAtomically(std::filesystem::path(path), contents, true, error)) {
            message = "%IRIS-E-WRITE, " + error;
            return false;
        }

        const std::filesystem::path old_journal = JournalPathFor(*active_buf);
        active_buf->modified = false;
        ++active_buf->save_version;
        std::error_code time_error;
        active_buf->disk_write_time = std::filesystem::last_write_time(path, time_error);
        active_buf->disk_write_time_valid = !time_error;
        active_buf->external_change_pending = false;
        active_buf->filename = path;
        active_buf->buffer_name = GetBufferNameFromPath(path);
        active_buf->current_lang = Highlighter::DetectLanguage(path);
        active_buf->read_only = read_only_session || IsFileReadOnly(path);
        const std::filesystem::path new_journal = JournalPathFor(*active_buf);
        QueueJournalRemoval(old_journal);
        if (new_journal != old_journal) QueueJournalRemoval(new_journal);
        SavePersistentUndo(*active_buf);
        UpdateGitGutter(*active_buf);
        message = std::to_string(active_buf->buffer.size()) + " lines written to " + path;
        return true;
    }

    void GetWindowSize(int& width, int& height) {
        console.GetWindowSize(width, height);
    }

    const std::vector<std::string>& HelpLines() const {
        static const std::vector<std::string> lines = {
            "================================================================================",
            "                                   IRIS HELP                                    ",
            "================================================================================",
            "",
            " GETTING STARTED:",
            "   IRIS is a keyboard-friendly console text editor.",
            "   Edit normally in the main screen. Press Ctrl+Z or ESC to open the",
            "   Command: prompt, type a command, and press Enter. Type HELP anytime",
            "   at the Command: prompt to return to this manual.",
            "",
            " THE GOLD KEY:",
            "   F1 emulates the LK201 keyboard's GOLD (PF1) key from real VMS terminals.",
            "   Press F1 once to arm GOLD, then press a command key; GOLD applies to",
            "   only the next keystroke. Press F1 again to cancel without acting.",
            "",
            "   GOLD sequences:",
            "     GOLD then T                   TOP - jump to start of buffer",
            "     GOLD then B                   BOTTOM - jump to end of buffer",
            "     GOLD then F                   FINDNEXT - repeat the last search",
            "     GOLD then L                   Open Command: prompt pre-filled with GOTO",
            "     GOLD then U                   UNDO the last edit",
            "     GOLD then Y                   REDO the last undone edit",
            "     GOLD then W                   WRITE/SAVE the active buffer",
            "     GOLD then R                   Cut (REMOVE) selection or current line",
            "     GOLD then P                   PASTE clipboard at the cursor",
            "     GOLD then D                   Remove one character in the current direction",
            "     GOLD then J                   FILL - reformat the paragraph at the cursor",
            "     GOLD then K                   Start/stop recording a LEARN sequence",
            "     GOLD then E                   EXECUTE the recorded LEARN sequence",
            "     GOLD then 2                   Toggle the split (two-window) view",
            "     GOLD then 9 / GOLD then 0     Scroll the other window up / down",
            "     GOLD then .                   SELECT - drop a selection anchor",
            "     GOLD then A                   Toggle Insert / Overstrike mode",
            "     GOLD then C                   Toggle Forward / Reverse search direction",
            "     GOLD then H                   Show this HELP screen",
            "",
            " LEARN AND EXECUTE (KEYSTROKE MACROS):",
            "   LEARN records every editing keystroke until you stop it; EXECUTE replays",
            "   the recorded sequence, so repetitive edits only need to be typed once.",
            "",
            "   Commands:",
            "     LEARN                         Start recording; run again to stop",
            "     EXECUTE                       Replay the most recently recorded sequence",
            "",
            " FILL, MARGINS, AND AUTO INDENT:",
            "   FILL rewraps the paragraph under the cursor between the left and right",
            "   margins. Auto indent copies the previous line's leading whitespace onto",
            "   each new line, and the left margin also pads new lines to that column.",
            "",
            "   Commands:",
            "     FILL                           Reformat the current paragraph",
            "     SET LEFT MARGIN <n>            Set the left margin column",
            "     SET RIGHT MARGIN <n>           Set the right margin (fill width)",
            "     SET AUTO INDENT ON|OFF         Toggle auto indent on new lines",
            "",
            " TWO WINDOWS (SPLIT VIEW):",
            "   SPLIT (or SET SPLIT ON) divides the screen so a second window shows a",
            "   different scroll position in the same buffer, matching IRIS's classic",
            "   two-window editing. Use GOLD-9/GOLD-0 to move the other window.",
            "",
            "   Commands:",
            "     SPLIT / SET SPLIT ON|OFF       Toggle the second window",
            "",
            " CRASH RECOVERY AND JOURNALING:",
            "   IRIS continuously journals the active buffer's content to a recovery file",
            "   as you type. If IRIS starts and finds a journal for an opened file, it",
            "   reports this so you can decide whether to restore it.",
            "",
            "   Commands:",
            "     RECOVER                        Replace the buffer with its journal contents",
            "",
            " COLOR THEMES:",
            "   THEME sets the status bar and window divider color. The color name is",
            "   given as a separate word after the command.",
            "",
            "   Commands:",
            "     THEME default|black|orange|green|red|blue|pink   Set the color theme",
            "",
            "   Examples:",
            "     THEME blue                    Use the blue status bar theme",
            "     THEME default                 Return to the terminal's own colors",
            "",
            " OPENING FILES:",
            "   From the command line:",
            "     iris notes.txt                Open notes.txt when IRIS starts",
            "     iris src\\main.cpp            Open a file in another directory",
            "",
            "   From inside IRIS:",
            "     1. Press Ctrl+Z or ESC to show Command:",
            "     2. Type OPEN filename or GET filename",
            "     3. Press Enter",
            "",
            "   Examples:",
            "     OPEN notes.txt                Open notes.txt",
            "     GET todo.md                   Open todo.md",
            "     INCLUDE src\\config.h         INCLUDE is accepted as an OPEN alias",
            "",
            "   If the named file is already open, IRIS switches to that buffer instead",
            "   of loading a duplicate. If the file does not exist yet, IRIS creates a",
            "   new empty buffer with that filename so you can start writing immediately.",
            "",
            " SAVING FILES:",
            "   Quick save the current file:",
            "     Ctrl+W                        Save the active buffer to its filename",
            "",
            "   Save from the Command: prompt:",
            "     SAVE                          Save using the current filename",
            "     WRITE                         Same as SAVE",
            "",
            "   Examples:",
            "     SAVE                          Write changes to the current file",
            "     WRITE                         Same result as SAVE",
            "",
            " SAVE AS / WRITING TO A NEW NAME:",
            "   Use SAVE followed by a filename to write the current buffer to a new path.",
            "   This is IRIS's Save As workflow.",
            "",
            "   Examples:",
            "     SAVE draft.txt                Save current buffer as draft.txt",
            "     SAVE backup\\notes-copy.txt    Save a copy in the backup directory",
            "     WRITE report-final.md         WRITE also accepts a filename",
            "",
            "   A successful Save As becomes the buffer's new filename for Ctrl+W.",
            "   IRIS preserves BOM and CRLF/LF style, writes through a temporary file,",
            "   and retains an existing destination as filename.bak before replacement.",
            "",
            " BUFFERS AND MULTIPLE FILES:",
            "   IRIS can keep several files open at once. Each open file is a buffer.",
            "",
            "   Keys:",
            "     Ctrl+Page Up / Ctrl+Page Down Cycle between open buffers",
            "",
            "   Commands:",
            "     SHOW BUFFERS                  List all open buffers",
            "     BUFFERS                       Same as SHOW BUFFERS",
            "     BUFFER <name>                 Switch to a buffer by name",
            "     CLOSE [/FORCE]                Close current buffer; FORCE discards edits",
            "",
            "   Examples:",
            "     OPEN readme.md                Open readme.md in another buffer",
            "     OPEN src\\iris.cpp            Open source file in another buffer",
            "     SHOW BUFFERS                  See every open buffer",
            "     BUFFER readme.md              Switch back to readme.md",
            "",
            " MOVEMENT:",
            "   Arrow Keys                      Move cursor normally",
            "   Ctrl+Left / Ctrl+Right          Move by word",
            "   Ctrl+Up / Ctrl+Down             Move by paragraph",
            "   Home / End                      Jump to start / end of line",
            "   Page Up / Page Down             Scroll by screen page",
            "   TOP                             Jump to the start of the buffer",
            "   BOTTOM                          Jump to the end of the buffer",
            "   GOTO LINE <n>                   Jump to line number <n>",
            "",
            "   Examples:",
            "     GOTO LINE 1                   Go to the first line",
            "     GOTO LINE 120                 Go to line 120",
            "     TOP                           Return to the top quickly",
            "",
            " EDITING:",
            "   Type text normally at the cursor. Insert mode adds new text; overstrike",
            "   mode replaces existing text.",
            "",
            "   Keys:",
            "     Tab                           Insert a hard tab using four-column stops",
            "     Shift+Arrow/Home/End/Page     Extend the current text selection",
            "     Ctrl+Tab / Ctrl+Shift+Tab     Indent / outdent selected lines",
            "     Backspace                     Delete character before cursor",
            "     Delete                        Delete character under cursor",
            "     Ctrl+A                        Toggle Insert / Overstrike mode",
            "     Ctrl+Y                        Redo the last undone edit",
            "     Ctrl+F                        Open a FIND command",
            "     F3                            Repeat the last search",
            "     SET TAB WIDTH <1-16>          Set displayed tab-stop width",
            "",
            "   Commands:",
            "     SET INSERT                    Switch to insert mode",
            "     SET OVERSTRIKE                Switch to replace mode",
            "",
            " SELECTION, COPY, CUT, AND PASTE:",
            "   SELECT drops an anchor at the cursor. Move the cursor to extend the",
            "   selected range, then COPY or CUT it. Shift+navigation also extends a",
            "   selection. If nothing is selected, COPY and CUT operate on the current line.",
            "",
            "   Keys:",
            "     Ctrl+K                        Cut selected text or current line",
            "     Ctrl+U                        Paste Windows clipboard text",
            "",
            "   Commands:",
            "     SELECT                        Start selecting text",
            "     COPY                          Copy selection/current line to Windows clipboard",
            "     REMOVE                        Cut selection/current line to Windows clipboard",
            "     CUT                           Same as REMOVE",
            "     INSERT HERE                   Paste clipboard at cursor",
            "     PASTE                         Same as INSERT HERE",
            "",
            "   Examples:",
            "     SELECT                        Mark the start of a block",
            "     COPY                          Copy the selected block",
            "     INSERT HERE                   Paste it at the cursor",
            "     SET RECTANGLE ON              Select columns instead of text ranges",
            "",
            " SEARCHING:",
            "   FIND searches from the cursor in the current search direction.",
            "   REPLACE changes the next match by default. REPLACE ALL changes every",
            "   match in the current buffer. Use quotes when either value contains spaces.",
            "",
            "   Commands:",
            "     FIND <string>                 Search for text",
            "     FINDNEXT / NEXT               Repeat the latest search",
            "     REPLACE <old> <new>           Replace next match from the cursor",
            "     REPLACE ALL <old> <new>       Replace every match in current buffer",
            "     SUBSTITUTE <old> <new>        Same as REPLACE",
            "     SET FORWARD                   Search forward from the cursor",
            "     SET REVERSE                   Search backward from the cursor",
            "     SET CASE ON|OFF               Enable or disable case-sensitive search",
            "     SET WORD ON|OFF               Match whole words or substrings",
            "",
            "   Examples:",
            "     FIND main                     Search for main",
            "     REPLACE main WinMain          Replace the next main with WinMain",
            "     REPLACE ALL foo bar           Replace every foo with bar",
            "     REPLACE \"old text\" \"new text\" Replace the next phrase match",
            "     REPLACE ALL temp \"\"          Delete every temp by replacing with nothing",
            "     SET REVERSE                   Make the next FIND search backward",
            "     FIND TODO                     Search backward for TODO",
            "     F3                            Repeat the most recent search",
            "",
            " BOOKMARKS AND FILE CHANGES:",
            "   MARK <name>                     Save the current line as a bookmark",
            "   GOTO MARK <name>                Jump to a bookmark",
            "   SHOW MARKS                      List current-buffer bookmarks",
            "   RELOAD [/FORCE]                 Reload a file changed outside IRIS",
            "   IRIS warns when an open file changes on disk. On Ctrl+C or console close,",
            "   modified buffers are copied to the temporary iris-recovery folder.",
            "",
            " MOUSE CONTROLS:",
            "   Left Click                      Position cursor anywhere in buffer",
            "   Left Click + Drag               Select text range",
            "   Scroll Wheel Up / Down          Scroll this help or the text viewport",
            "",
            " EXITING:",
            "   EXIT / EX                       Save modified buffers (asks Y/N per buffer) and exit",
            "   QUIT / Q                        Exit when no edits are pending",
            "   QUIT / Q /FORCE                 Discard unsaved edits and exit",
            "",
            "   EXIT asks 'Save changes to <buffer>? (Y/N)' for each modified buffer in",
            "   turn; press Ctrl+C at the prompt to cancel EXIT without leaving.",
            "",
            "   Examples:",
            "     EXIT                          Review and save changes, then leave IRIS",
            "     QUIT                          Leave without saving changes",
            "",
            " COMMON WORKFLOWS:",
            "   Open, edit, save, exit:",
            "     iris notes.txt",
            "     Type your changes",
            "     Press Ctrl+W",
            "     Press Ctrl+Z, type EXIT, press Enter",
            "",
            "   Open another file while editing:",
            "     Press Ctrl+Z",
            "     Type OPEN todo.md",
            "     Press Enter",
            "     Use Ctrl+Page Up / Ctrl+Page Down to switch buffers",
            "",
            "   Find and replace text:",
            "     Press Ctrl+Z",
            "     Type FIND draft",
            "     Press Enter",
            "     Press Ctrl+Z",
            "     Type REPLACE draft final",
            "     Press Enter",
            "",
            "   Save As:",
            "     Press Ctrl+Z",
            "     Type SAVE notes-backup.txt",
            "     Press Enter",
            "",
            " COMMAND PROMPT PRODUCTIVITY:",
            "   Up / Down                       Recall recent commands",
            "   Tab                             Complete command names and path arguments",
            "   Abbreviations                   Any unambiguous command prefix works, DCL-style",
            "                                   (e.g. EXI for EXIT, WR for WRITE, REPL for REPLACE)",
            "",
            " COMMAND SUMMARY:",
            "   HELP                            Display this help reference",
            "   OPEN <filename>                 Open file into new or existing buffer",
            "   GET <filename>                  Same as OPEN",
            "   INCLUDE <filename>              Same as OPEN",
            "   SAVE [filename]                 Save current buffer, optionally as filename",
            "   WRITE [filename]                Same as SAVE",
            "   SHOW BUFFERS / BUFFERS          List all open buffers",
            "   BUFFER <name>                   Switch to a buffer by name",
            "   CLOSE [/FORCE]                  Close current buffer",
            "   FIND <string>                   Search text",
            "   FINDNEXT / NEXT                 Repeat latest search",
            "   REPLACE <old> <new>             Replace next match from cursor",
            "   REPLACE ALL <old> <new>         Replace all matches in current buffer",
            "   SUBSTITUTE <old> <new>          Same as REPLACE",
            "   SET FORWARD / SET REVERSE       Change search direction",
            "   SET INSERT / SET OVERSTRIKE     Change edit mode",
            "   SET CASE ON|OFF                 Set search case sensitivity",
            "   SET WORD ON|OFF                 Set whole-word matching",
            "   SET LINE NUMBERS ON|OFF         Show or hide line numbers",
            "   SET HIGHLIGHT ON|OFF            Enable or disable syntax colors",
            "   SET WRAP ON|OFF                 Enable or disable wrap mode",
            "   SET LANGUAGE <name>             Set language highlighting",
            "   SET TAB WIDTH <1-16>            Set tab-stop width",
            "   SET RECTANGLE ON|OFF            Select columns or text ranges",
            "   TOP / BOTTOM                    Jump to start or end of buffer",
            "   GOTO LINE <n>                   Jump to line number <n>",
            "   MARK <name>                     Mark current line",
            "   GOTO MARK <name>                Jump to bookmark",
            "   SHOW MARKS                      List bookmarks",
            "   RELOAD [/FORCE]                 Reload current file from disk",
            "   SELECT                          Start text selection",
            "   COPY                            Copy selected text or current line",
            "   REMOVE / CUT                    Cut selected text or current line",
            "   INSERT HERE / PASTE             Paste clipboard at cursor",
            "   UNDO / REDO                     Undo or redo the latest edit",
            "   FILL                            Reformat the paragraph at the cursor",
            "   SET LEFT MARGIN <n>             Set the left margin column",
            "   SET RIGHT MARGIN <n>            Set the right margin (fill width)",
            "   SET AUTO INDENT ON|OFF          Toggle auto indent on new lines",
            "   LEARN                           Start/stop recording a keystroke macro",
            "   EXECUTE                         Replay the recorded keystroke macro",
            "   SPLIT / SET SPLIT ON|OFF        Toggle the two-window split view",
            "   RECOVER                         Restore the buffer from its journal file",
            "   THEME <color>                   Set color theme: default, black, orange,",
            "                                   green, red, blue, pink",
            "   EXIT / EX                       Save modified buffers (Y/N per buffer) and exit",
            "   QUIT / Q [/FORCE]               Exit; FORCE discards unsaved changes",
            "",
            " PREFERENCES: Tab width, search, line-number, highlight, and wrap settings",
            " are saved automatically in the user IRIS configuration file.",
            "",
            " SUPPORTED SYNTAX HIGHLIGHTING:",
            "   C, C++, Java, Python, Swift, Kotlin, Fortran, COBOL, Pascal, JavaScript,",
            "   BASIC, PowerShell, CMD/BAT, Zsh, Bash, Fish.",
            "================================================================================",
            " Use the scroll wheel to read more. Press any key or Click to return to buffer..."
        };
        return lines;
    }

    void CleanupConsole() {
        if (console_cleaned_up || !console_ready) return;
        console_cleaned_up = true;
        console.Restore();
    }

    void FormatHelpLine(int lineIndex, int width, std::string& out) const {
        const auto& lines = HelpLines();
        std::string line;

        if (lineIndex < static_cast<int>(lines.size())) {
            line = lines[lineIndex];
            out += "\x1b[96m" + line;
            if (static_cast<int>(line.size()) < width) {
                out.append(width - line.size(), ' ');
            }
        } else {
            out += "\x1b[96m";
            out.append(width, ' ');
        }
        out += "\x1b[0m";
    }

    void RenderHelp(int width, int height) {
        std::string h_screen;
        h_screen.reserve(16384);
        h_screen += "\x1b[?2026h\x1b[?25l";

        for (int r = 0; r < height; ++r) {
            h_screen += "\x1b[" + std::to_string(r + 1) + ";1H";
            FormatHelpLine(help_scroll_y + r, width, h_screen);
        }
        h_screen += "\x1b[?2026l\x1b[?25h";
        std::cout << h_screen;
        std::cout.flush();
    }

    void RenderScrolledHelp(int width, int height, int scrollLines) {
        if (scrollLines <= -height || scrollLines >= height) {
            RenderHelp(width, height);
            return;
        }

        const int exposedLines = scrollLines < 0 ? -scrollLines : scrollLines;
        std::string frame;
        frame.reserve(16384);
        frame += "\x1b[?2026h\x1b[?25l\x1b[1;" + std::to_string(height) + "r";
        if (scrollLines > 0) {
            frame += "\x1b[1;1H\x1b[" + std::to_string(exposedLines) + "S";
            for (int row = height - exposedLines; row < height; ++row) {
                frame += "\x1b[" + std::to_string(row + 1) + ";1H";
                FormatHelpLine(help_scroll_y + row, width, frame);
            }
        } else {
            frame += "\x1b[1;1H\x1b[" + std::to_string(exposedLines) + "T";
            for (int row = 0; row < exposedLines; ++row) {
                frame += "\x1b[" + std::to_string(row + 1) + ";1H";
                FormatHelpLine(help_scroll_y + row, width, frame);
            }
        }
        frame += "\x1b[r";
        frame += "\x1b[?2026l";
        std::cout << frame;
        std::cout.flush();
    }

    bool FindMatchingBracket(const BufferState& b, int start_x, int start_y, int& match_x, int& match_y) const {
        if (!bracket_match_enabled) return false;
        std::string cur_line = GetLine(b, start_y);
        if (start_x < 0 || start_x >= static_cast<int>(cur_line.size())) return false;

        char c = cur_line[start_x];
        char open_c = 0, close_c = 0;
        int dir = 0;
        if (c == '(') { open_c = '('; close_c = ')'; dir = 1; }
        else if (c == ')') { open_c = ')'; close_c = '('; dir = -1; }
        else if (c == '[') { open_c = '['; close_c = ']'; dir = 1; }
        else if (c == ']') { open_c = ']'; close_c = '['; dir = -1; }
        else if (c == '{') { open_c = '{'; close_c = '}'; dir = 1; }
        else if (c == '}') { open_c = '}'; close_c = '{'; dir = -1; }
        else return false;

        int depth = 0;
        int y = start_y;
        int max_lines_scan = 500;

        while (max_lines_scan-- > 0) {
            std::string line = GetLine(b, y);
            if (dir == 1) {
                for (int col = (y == start_y ? start_x : 0); col < static_cast<int>(line.size()); ++col) {
                    if (line[col] == open_c) depth++;
                    else if (line[col] == close_c) {
                        depth--;
                        if (depth == 0) {
                            match_x = col;
                            match_y = y;
                            return true;
                        }
                    }
                }
                y++;
                if (y >= static_cast<int>(b.buffer.size())) break;
            } else {
                for (int col = (y == start_y ? start_x : static_cast<int>(line.size()) - 1); col >= 0; --col) {
                    if (line[col] == open_c) depth++;
                    else if (line[col] == close_c) {
                        depth--;
                        if (depth == 0) {
                            match_x = col;
                            match_y = y;
                            return true;
                        }
                    }
                }
                y--;
                if (y < 0) break;
            }
        }
        return false;
    }

    void FormatBufferRow(int bufRow, int width, std::string& row, const BufferState* target_buf = nullptr) const {
        const BufferState& b = target_buf ? *target_buf : *active_buf;
        const int gutter = show_line_numbers ? 7 : 0;
        if (show_line_numbers) {
            char git_mark = ' ';
            if (bufRow >= 0 && bufRow < static_cast<int>(b.git_gutter_marks.size())) {
                switch (b.git_gutter_marks[bufRow]) {
                    case GitGutterMark::Added: git_mark = '+'; break;
                    case GitGutterMark::Modified: git_mark = '~'; break;
                    case GitGutterMark::Deleted: git_mark = '_'; break;
                    default: git_mark = ' '; break;
                }
            }
            std::string label = bufRow >= 0 && bufRow < static_cast<int>(b.buffer.size()) ? std::to_string(bufRow + 1) : "~";
            if (label.size() < 5) label.insert(0, 5 - label.size(), ' ');
            std::string git_str = (git_mark != ' ') ? (IrisThemeManager::GetGitMarkerAnsi(git_mark) + git_mark + "\x1b[0m") : " ";
            row += IrisThemeManager::GetGutterAnsi() + label + "\x1b[0m" + git_str + " ";
        }
        width -= gutter;
        if (width < 1) return;
        if (bufRow >= (int)b.buffer.size()) {
            row += "\x1b[90m~\x1b[0m";
            if (width > 1) {
                row.append(static_cast<size_t>(width - 1), ' ');
            }
            return;
        }

        const std::string line = GetLine(b, bufRow);
        if (b.is_large_file && bufRow >= 0 &&
            static_cast<size_t>(bufRow) < b.large_line_truncated.size() &&
            b.large_line_truncated[static_cast<size_t>(bufRow)]) {
            const std::string marker = "[LINE TOO LONG: display limited to 10 MiB]";
            row += marker.substr(0, static_cast<size_t>((std::max)(0, width)));
            if (marker.size() < static_cast<size_t>((std::max)(0, width))) {
                row.append(static_cast<size_t>(width) - marker.size(), ' ');
            }
            return;
        }

        // Hex mode formatting (Tier 3)
        if (b.hex_mode) {
            char hex_buf[128];
            uint64_t offset = static_cast<uint64_t>(bufRow) * 16;
            std::snprintf(hex_buf, sizeof(hex_buf), "%08llx: ", static_cast<unsigned long long>(offset));
            std::string hex_row = "\x1b[94m" + std::string(hex_buf) + "\x1b[0m";

            std::string ascii_side = " |";
            for (size_t b_idx = 0; b_idx < 16; ++b_idx) {
                if (b_idx == 8) hex_row += " ";
                if (b_idx < line.size()) {
                    char byte_hex[8];
                    std::snprintf(byte_hex, sizeof(byte_hex), "%02x ", static_cast<unsigned char>(line[b_idx]));
                    hex_row += byte_hex;
                    unsigned char uc = static_cast<unsigned char>(line[b_idx]);
                    ascii_side += (uc >= 32 && uc <= 126) ? static_cast<char>(uc) : '.';
                } else {
                    hex_row += "   ";
                    ascii_side += " ";
                }
            }
            ascii_side += "|";
            hex_row += ascii_side;
            if ((int)hex_row.size() < width) hex_row.append(width - hex_row.size(), ' ');
            row += hex_row;
            return;
        }

        const std::vector<SyntaxTokenType>& tokens = (bufRow < static_cast<int>(b.highlight_tokens.size())) ? b.highlight_tokens[bufRow] : std::vector<SyntaxTokenType>();

        // Bracket matching
        int match_x = -1, match_y = -1;
        if (bracket_match_enabled && &b == active_buf) {
            FindMatchingBracket(b, b.cursor_x, b.cursor_y, match_x, match_y);
        }

        SyntaxTokenType lastToken = SyntaxTokenType::Default;
        row += IrisThemeManager::GetCurrentTheme().text.ToFgAnsi();

        bool in_selection = false;
        int visual_col = 0;
        int char_idx = 0;
        const int line_len = static_cast<int>(line.size());

        // Skip characters that precede scroll_x visual column
        int split_spaces = 0;
        while (char_idx < line_len && visual_col < b.scroll_x) {
            if (line[char_idx] == '\t') {
                const int tabWidth = tab_width - (visual_col % tab_width);
                if (visual_col + tabWidth > b.scroll_x) {
                    split_spaces = (visual_col + tabWidth) - b.scroll_x;
                    char_idx++;
                    break;
                }
                visual_col += tabWidth;
                char_idx++;
            } else {
                const int charWidth = Utf8DisplayWidth(line, char_idx);
                if (visual_col + charWidth > b.scroll_x) {
                    split_spaces = (visual_col + charWidth) - b.scroll_x;
                    char_idx = Utf8Next(line, char_idx);
                    break;
                }
                visual_col += charWidth;
                char_idx = Utf8Next(line, char_idx);
            }
        }

        int screen_col = 0;
        if (split_spaces > 0) {
            const int fill = (std::min)(split_spaces, width);
            row.append(static_cast<size_t>(fill), ' ');
            screen_col += fill;
        }

        for (; screen_col < width;) {
            if (char_idx < line_len) {
                // Check selection or multi-cursor
                bool is_multi_cursor = false;
                for (const auto& mc : b.extra_cursors) {
                    if (mc.y == bufRow && mc.x == char_idx) {
                        is_multi_cursor = true;
                        break;
                    }
                }

                bool is_bracket_match = (bufRow == match_y && char_idx == match_x) ||
                                       (&b == active_buf && bufRow == b.cursor_y && char_idx == b.cursor_x && match_x != -1);

                const bool selected = IsSelectionCharacter(bufRow, char_idx);
                if (selected != in_selection) {
                    row += selected ? "\x1b[7m" : "\x1b[27m";
                    in_selection = selected;
                }

                if (is_bracket_match) {
                    row += IrisThemeManager::GetBracketMatchAnsi();
                } else if (is_multi_cursor) {
                    row += "\x1b[7m";
                } else {
                    SyntaxTokenType t = syntax_highlighting && char_idx < static_cast<int>(tokens.size()) ? tokens[char_idx] : SyntaxTokenType::Default;
                    if (t != lastToken && !in_selection) {
                        row += IrisThemeManager::GetTokenAnsi(t);
                        lastToken = t;
                    }
                }

                if (line[char_idx] == '\t') {
                    const int tabWidth = tab_width - ((b.scroll_x + screen_col) % tab_width);
                    const int fill = (std::min)(tabWidth, width - screen_col);
                    row.append(static_cast<size_t>(fill), ' ');
                    screen_col += fill;
                    char_idx++;
                } else {
                    const int charWidth = Utf8DisplayWidth(line, char_idx);
                    const int next = Utf8Next(line, char_idx);
                    if (screen_col + charWidth <= width) {
                        row += EscapeTerminalControls(std::string_view(
                            line.data() + char_idx, static_cast<size_t>(next - char_idx)));
                        screen_col += (std::max)(1, charWidth);
                    } else {
                        row.append(static_cast<size_t>(width - screen_col), ' ');
                        screen_col = width;
                    }
                    char_idx = next;
                }

                if (is_bracket_match || is_multi_cursor) {
                    row += "\x1b[0m" + IrisThemeManager::GetCurrentTheme().text.ToFgAnsi();
                    lastToken = SyntaxTokenType::Default;
                }
            } else {
                if (in_selection) {
                    row += "\x1b[27m";
                    in_selection = false;
                }
                if (lastToken != SyntaxTokenType::Default) {
                    row += IrisThemeManager::GetCurrentTheme().text.ToFgAnsi();
                    lastToken = SyntaxTokenType::Default;
                }
                const int remaining = width - screen_col;
                if (remaining > 0) {
                    row.append(static_cast<size_t>(remaining), ' ');
                }
                break;
            }
        }
        if (in_selection) row += "\x1b[27m";
        row += "\x1b[0m";
    }

    std::string ThemeTextAnsi() const {
        return IrisThemeManager::GetCurrentTheme().text.ToFgAnsi();
    }

    std::string ThemeStatusAnsi() const {
        return IrisThemeManager::GetStatusAnsi();
    }

    static const char* ThemeName(IrisTheme theme) {
        (void)theme;
        return IrisThemeManager::GetCurrentTheme().name.c_str();
    }

    std::string BuildStatusLine(int width) const {
        std::string lang_tag = "[" + Highlighter::GetLangName(active_buf->current_lang) + "]";
        std::string status = " Buffer: " + active_buf->buffer_name;
        if (!git_branch.empty()) {
            status += " [git:" + git_branch + "]";
        }
        if (split_mode == SplitMode::Vertical) {
            status += " [VSPLIT]";
        } else if (split_mode == SplitMode::Horizontal) {
            status += " [HSPLIT]";
        }
        if (active_buf->hex_mode) {
            status += " [HEX]";
        }
        if (active_buf->is_large_file) {
            status += " [LARGE]";
        }
        if (!active_buf->extra_cursors.empty()) {
            status += " [MC:" + std::to_string(active_buf->extra_cursors.size() + 1) + "]";
        }
        status += " (" + active_buf->filename + ";" +
            std::to_string(active_buf->save_version) + (active_buf->modified ? " *" : "") + ") " + lang_tag;
        while (status.size() < 42) status += " ";
        status += "| " + std::string(active_buf->read_only ? "Read-only" : "Write") + " | " + 
                  std::string(active_buf->insert_mode ? "Insert" : "Overstrike") + " | " + 
                  (active_buf->forward_dir ? "Forward" : "Reverse") + " | Ln " +
                  std::to_string(active_buf->cursor_y + 1) + "/" + std::to_string(active_buf->buffer.size()) +
                  ", Col " + std::to_string(VisualColumn(active_buf->cursor_y, active_buf->cursor_x) + 1);
        if (lsp_client.IsRunning()) {
            auto diags = lsp_client.GetDiagnostics(active_buf->filename);
            int errors = 0, warnings = 0;
            for (const auto& d : diags) {
                if (d.severity == LspDiagnosticSeverity::Error) errors++;
                else if (d.severity == LspDiagnosticSeverity::Warning) warnings++;
            }
            if (errors > 0 || warnings > 0) {
                status += " | LSP [E:" + std::to_string(errors) + " W:" + std::to_string(warnings) + "]";
            } else {
                status += " | LSP [OK]";
            }
        }
        if (status.size() < (size_t)width) status.append(width - status.size(), ' ');
        if (status.size() > (size_t)width) status = status.substr(0, width);
        return status;
    }

    std::string BuildFooterLine(int width) const {
        std::string footer = in_command_mode ? ("Command: " + command_input) :
            (gold_armed ? ("GOLD-  " + message) : message);
        if (footer.size() < (size_t)width) footer.append(width - footer.size(), ' ');
        if (footer.size() > (size_t)width) footer = footer.substr(0, width);
        return footer;
    }

    void Render() {
        int width, height;
        GetWindowSize(width, height);

        if (in_help_mode) {
            rendered_valid = false;
            const int helpScrollLines = pending_help_scroll_lines;
            pending_help_scroll_lines = 0;
            if (helpScrollLines == 0) RenderHelp(width, height);
            else RenderScrolledHelp(width, height, helpScrollLines);
            return;
        }

        int text_height = height - 2;
        if (text_height < 1 || width < 2) return;

        const int primary_height = split_view ? (std::max)(1, (text_height - 1) / 2) : text_height;

        if (active_buf->cursor_y < active_buf->scroll_y) active_buf->scroll_y = active_buf->cursor_y;
        if (active_buf->cursor_y >= active_buf->scroll_y + primary_height) active_buf->scroll_y = active_buf->cursor_y - primary_height + 1;

        const int cursor_vcol = VisualColumn(active_buf->cursor_y, active_buf->cursor_x);
        if (cursor_vcol < active_buf->scroll_x) active_buf->scroll_x = cursor_vcol;
        if (cursor_vcol >= active_buf->scroll_x + width) active_buf->scroll_x = cursor_vcol - width + 1;
        if (word_wrap) active_buf->scroll_x = 0;

        EnsureHighlightThrough(active_buf->scroll_y + primary_height - 1);
        if (split_view) {
            other_scroll_y = (std::max)(0, (std::min)(other_scroll_y, (std::max)(0, (int)active_buf->buffer.size() - 1)));
            EnsureHighlightThrough(other_scroll_y + (text_height - 1 - primary_height) - 1);
        }

        const std::string status = BuildStatusLine(width);
        const std::string footer = BuildFooterLine(width);
        const std::string safe_status = EscapeTerminalControls(status);
        const std::string safe_footer = EscapeTerminalControls(footer);
        const bool selection = HasTextSelection();
        const int scrollDelta = active_buf->scroll_y - rendered_scroll_y;

        // Only the viewport moved: scroll the region and repaint the exposed rows.
        const bool scrollOnly = !split_view && rendered_valid && scrollDelta != 0 &&
            scrollDelta > -text_height && scrollDelta < text_height &&
            width == rendered_width && height == rendered_height &&
            active_buf->scroll_x == rendered_scroll_x && active_buf->buffer_version == rendered_buffer_version &&
            !selection && !rendered_selection &&
            status == rendered_status && footer == rendered_footer;

        frame_buffer.clear();
        if (frame_buffer.capacity() < 65536) {
            frame_buffer.reserve(65536);
        }
        frame_buffer += "\x1b[?2026h\x1b[?25l";

        if (scrollOnly) {
            const int exposed = scrollDelta < 0 ? -scrollDelta : scrollDelta;
            frame_buffer += "\x1b[1;" + std::to_string(text_height) + "r";
            if (scrollDelta > 0) {
                frame_buffer += "\x1b[1;1H\x1b[" + std::to_string(exposed) + "S";
                for (int row = text_height - exposed; row < text_height; ++row) {
                    frame_buffer += "\x1b[" + std::to_string(row + 1) + ";1H";
                    FormatBufferRow(active_buf->scroll_y + row, width, frame_buffer);
                }
            } else {
                frame_buffer += "\x1b[1;1H\x1b[" + std::to_string(exposed) + "T";
                for (int row = 0; row < exposed; ++row) {
                    frame_buffer += "\x1b[" + std::to_string(row + 1) + ";1H";
                    FormatBufferRow(active_buf->scroll_y + row, width, frame_buffer);
                }
            }
            frame_buffer += "\x1b[r";
        } else if (split_view) {
            if (split_mode == SplitMode::Vertical) {
                const int left_width = (width - 1) / 2;
                const int right_width = width - 1 - left_width;
                BufferState& left_buf = *active_buf;
                BufferState& right_buf = (other_buffer_index < buffers.size()) ? buffers[other_buffer_index] : *active_buf;

                for (int r = 0; r < text_height; ++r) {
                    frame_buffer += "\x1b[" + std::to_string(r + 1) + ";1H";
                    std::string left_row;
                    FormatBufferRow(left_buf.scroll_y + r, left_width, left_row, &left_buf);
                    std::string right_row;
                    FormatBufferRow(right_buf.scroll_y + r, right_width, right_row, &right_buf);
                    frame_buffer += left_row + "\x1b[90m│\x1b[0m" + right_row;
                }
                frame_buffer += "\x1b[" + std::to_string(height - 1) + ";1H" + ThemeStatusAnsi() + safe_status + "\x1b[0m";
                frame_buffer += "\x1b[" + std::to_string(height) + ";1H" + safe_footer;
            } else {
                const int secondary_height = text_height - 1 - primary_height;
                for (int r = 0; r < primary_height; ++r) {
                    frame_buffer += "\x1b[" + std::to_string(r + 1) + ";1H";
                    FormatBufferRow(active_buf->scroll_y + r, width, frame_buffer);
                }
                std::string divider = "--- Other Window: " + active_buf->buffer_name +
                    " (GOLD-9/GOLD-0 scroll, GOLD-2 close) ---";
                if ((int)divider.size() < width) divider.append(width - divider.size(), '-');
                else if ((int)divider.size() > width) divider = divider.substr(0, width);
                frame_buffer += "\x1b[" + std::to_string(primary_height + 1) + ";1H" + ThemeStatusAnsi() + EscapeTerminalControls(divider) + "\x1b[0m";
                for (int r = 0; r < secondary_height; ++r) {
                    frame_buffer += "\x1b[" + std::to_string(primary_height + 2 + r) + ";1H";
                    FormatBufferRow(other_scroll_y + r, width, frame_buffer);
                }
                frame_buffer += "\x1b[" + std::to_string(height - 1) + ";1H" + ThemeStatusAnsi() + safe_status + "\x1b[0m";
                frame_buffer += "\x1b[" + std::to_string(height) + ";1H" + safe_footer;
            }
        } else {
            for (int r = 0; r < text_height; ++r) {
                frame_buffer += "\x1b[" + std::to_string(r + 1) + ";1H";
                FormatBufferRow(active_buf->scroll_y + r, width, frame_buffer);
            }
            frame_buffer += "\x1b[" + std::to_string(height - 1) + ";1H" + ThemeStatusAnsi() + safe_status + "\x1b[0m";
            frame_buffer += "\x1b[" + std::to_string(height) + ";1H" + safe_footer;
        }

        if (in_fuzzy_picker) {
            int box_width = (std::min)(width - 4, 76);
            if (box_width < 20) box_width = 20;
            int box_left = (width - box_width) / 2 + 1;
            int box_top = 2;
            int max_visible_items = 8;
            int inner_width = box_width - 4;

            std::string title = (fuzzy_picker_kind == FuzzyPickerKind::Files) ? " Find File (Fuzzy) " : " Find Buffer (Fuzzy) ";
            int title_pad = (box_width - 2 - (int)title.size()) / 2;
            if (title_pad < 0) title_pad = 0;
            std::string top_border = "+";
            top_border.append(title_pad, '-');
            top_border += title;
            while ((int)top_border.size() < box_width - 1) top_border += "-";
            top_border += "+";

            frame_buffer += "\x1b[" + std::to_string(box_top) + ";" + std::to_string(box_left) + "H\x1b[1;36m" + top_border + "\x1b[0m";

            // Prompt row
            std::string prompt = "> " + fuzzy_query;
            if ((int)prompt.size() > inner_width) prompt = prompt.substr(prompt.size() - inner_width);
            std::string prompt_line = "| " + prompt;
            if ((int)prompt_line.size() < box_width - 1) prompt_line.append(box_width - 1 - prompt_line.size(), ' ');
            prompt_line += "|";
            frame_buffer += "\x1b[" + std::to_string(box_top + 1) + ";" + std::to_string(box_left) + "H\x1b[1;37m" + EscapeTerminalControls(prompt_line) + "\x1b[0m";

            // Separator
            std::string sep = "+";
            sep.append(box_width - 2, '-');
            sep += "+";
            frame_buffer += "\x1b[" + std::to_string(box_top + 2) + ";" + std::to_string(box_left) + "H\x1b[1;36m" + sep + "\x1b[0m";

            // Match rows
            for (int i = 0; i < max_visible_items; ++i) {
                int row_y = box_top + 3 + i;
                std::string item_text;
                bool is_sel = (i == fuzzy_selected_idx);
                if (i < static_cast<int>(fuzzy_matches.size())) {
                    item_text = (is_sel ? "> " : "  ") + fuzzy_matches[i].text;
                } else if (i == 0 && fuzzy_matches.empty()) {
                    item_text = "  (no matching items)";
                }
                if ((int)item_text.size() > inner_width) item_text = item_text.substr(0, inner_width);
                std::string row_str = "| " + item_text;
                if ((int)row_str.size() < box_width - 1) row_str.append(box_width - 1 - row_str.size(), ' ');
                row_str += "|";

                frame_buffer += "\x1b[" + std::to_string(row_y) + ";" + std::to_string(box_left) + "H";
                if (is_sel && i < static_cast<int>(fuzzy_matches.size())) {
                    frame_buffer += "\x1b[1;30;46m" + EscapeTerminalControls(row_str) + "\x1b[0m";
                } else {
                    frame_buffer += "\x1b[0;37m" + EscapeTerminalControls(row_str) + "\x1b[0m";
                }
            }

            // Bottom border
            frame_buffer += "\x1b[" + std::to_string(box_top + 3 + max_visible_items) + ";" + std::to_string(box_left) + "H\x1b[1;36m" + sep + "\x1b[0m";

            // Place cursor at prompt line
            int cx = box_left + 4 + (int)fuzzy_query.size();
            frame_buffer += "\x1b[" + std::to_string(box_top + 1) + ";" + std::to_string(cx) + "H";
        } else if (in_grep_picker) {
            int box_width = (std::min)(width - 4, 80);
            if (box_width < 20) box_width = 20;
            int box_left = (width - box_width) / 2 + 1;
            int box_top = 2;
            int max_visible_items = 8;
            int inner_width = box_width - 4;

            std::string title = " Project Grep (Live Search) ";
            int title_pad = (box_width - 2 - (int)title.size()) / 2;
            if (title_pad < 0) title_pad = 0;
            std::string top_border = "+";
            top_border.append(title_pad, '-');
            top_border += title;
            while ((int)top_border.size() < box_width - 1) top_border += "-";
            top_border += "+";

            frame_buffer += "\x1b[" + std::to_string(box_top) + ";" + std::to_string(box_left) + "H\x1b[1;33m" + top_border + "\x1b[0m";

            // Prompt row
            std::string prompt = "Query: " + grep_query;
            if ((int)prompt.size() > inner_width) prompt = prompt.substr(prompt.size() - inner_width);
            std::string prompt_line = "| " + prompt;
            if ((int)prompt_line.size() < box_width - 1) prompt_line.append(box_width - 1 - prompt_line.size(), ' ');
            prompt_line += "|";
            frame_buffer += "\x1b[" + std::to_string(box_top + 1) + ";" + std::to_string(box_left) + "H\x1b[1;37m" + EscapeTerminalControls(prompt_line) + "\x1b[0m";

            // Separator
            std::string sep = "+";
            sep.append(box_width - 2, '-');
            sep += "+";
            frame_buffer += "\x1b[" + std::to_string(box_top + 2) + ";" + std::to_string(box_left) + "H\x1b[1;33m" + sep + "\x1b[0m";

            // Match rows
            for (int i = 0; i < max_visible_items; ++i) {
                int row_y = box_top + 3 + i;
                std::string item_text;
                bool is_sel = (i == grep_selected_idx);
                if (i < static_cast<int>(grep_matches.size())) {
                    const auto& m = grep_matches[i];
                    item_text = (is_sel ? "> " : "  ") + m.file_path + ":" + std::to_string(m.line_number) + " " + m.line_content;
                } else if (i == 0 && grep_matches.empty()) {
                    item_text = grep_query.empty() ? "  (type query to search project)" : "  (no matching occurrences)";
                }
                if ((int)item_text.size() > inner_width) item_text = item_text.substr(0, inner_width);
                std::string row_str = "| " + item_text;
                if ((int)row_str.size() < box_width - 1) row_str.append(box_width - 1 - row_str.size(), ' ');
                row_str += "|";

                frame_buffer += "\x1b[" + std::to_string(row_y) + ";" + std::to_string(box_left) + "H";
                if (is_sel && i < static_cast<int>(grep_matches.size())) {
                    frame_buffer += "\x1b[1;30;43m" + EscapeTerminalControls(row_str) + "\x1b[0m";
                } else {
                    frame_buffer += "\x1b[0;37m" + EscapeTerminalControls(row_str) + "\x1b[0m";
                }
            }

            // Bottom border
            frame_buffer += "\x1b[" + std::to_string(box_top + 3 + max_visible_items) + ";" + std::to_string(box_left) + "H\x1b[1;33m" + sep + "\x1b[0m";

            // Place cursor at prompt line
            int cx = box_left + 9 + (int)grep_query.size();
            frame_buffer += "\x1b[" + std::to_string(box_top + 1) + ";" + std::to_string(cx) + "H";
        } else if (in_command_mode) {
            int cx = 10 + (int)command_input.size();
            frame_buffer += "\x1b[" + std::to_string(height) + ";" + std::to_string(cx) + "H";
        } else {
            int cx = (cursor_vcol - active_buf->scroll_x) + 1 + (show_line_numbers ? 7 : 0);
            int cy = (active_buf->cursor_y - active_buf->scroll_y) + 1;
            if (split_mode == SplitMode::Vertical && active_pane_is_secondary) {
                cx += (width - 1) / 2 + 1;
            }
            frame_buffer += "\x1b[" + std::to_string(cy) + ";" + std::to_string(cx) + "H";
        }
        frame_buffer += "\x1b[?25h\x1b[?2026l";

        std::cout << frame_buffer;
        std::cout.flush();

        rendered_valid = true;
        rendered_buffer_version = active_buf->buffer_version;
        rendered_scroll_x = active_buf->scroll_x;
        rendered_scroll_y = active_buf->scroll_y;
        rendered_width = width;
        rendered_height = height;
        rendered_selection = selection;
        rendered_status = status;
        rendered_footer = footer;
    }

    static bool IsWordChar(uint32_t cp) {
        return (cp < 256 && std::isalnum(static_cast<unsigned char>(cp))) || cp == '_';
    }

    void MoveWordLeft() {
        if (active_buf->cursor_x == 0) {
            if (active_buf->cursor_y > 0) {
                active_buf->cursor_y--;
                active_buf->cursor_x = (int)GetLine(*active_buf, active_buf->cursor_y).size();
            }
            return;
        }

        const std::string line = GetLine(*active_buf, active_buf->cursor_y);
        int x = active_buf->cursor_x;

        // Skip leading whitespace / non-alphanumeric going left
        while (x > 0) {
            int prev = Utf8Previous(line, x);
            uint32_t cp = Utf8CodePoint(line, prev);
            if (IsWordChar(cp)) break;
            x = prev;
        }

        // Skip alphanumeric going left
        while (x > 0) {
            int prev = Utf8Previous(line, x);
            uint32_t cp = Utf8CodePoint(line, prev);
            if (!IsWordChar(cp)) break;
            x = prev;
        }

        active_buf->cursor_x = x;
    }

    void MoveWordRight() {
        const std::string line = GetLine(*active_buf, active_buf->cursor_y);
        if (active_buf->cursor_x >= (int)line.size()) {
            if (active_buf->cursor_y < (int)active_buf->buffer.size() - 1) {
                active_buf->cursor_y++;
                active_buf->cursor_x = 0;
            }
            return;
        }

        int x = active_buf->cursor_x;
        int len = (int)line.size();

        // Skip leading alphanumeric going right
        while (x < len) {
            uint32_t cp = Utf8CodePoint(line, x);
            if (!IsWordChar(cp)) break;
            x = Utf8Next(line, x);
        }

        // Skip whitespace / non-alphanumeric going right to find next word start
        while (x < len) {
            uint32_t cp = Utf8CodePoint(line, x);
            if (IsWordChar(cp)) break;
            x = Utf8Next(line, x);
        }

        active_buf->cursor_x = x;
    }

    void MoveParagraphUp() {
        if (active_buf->cursor_y <= 0) return;
        int y = active_buf->cursor_y - 1;
        bool start_blank = Trim(GetLine(*active_buf, active_buf->cursor_y)).empty();
        if (start_blank) {
            while (y > 0 && Trim(GetLine(*active_buf, y)).empty()) y--;
        }
        while (y > 0 && !Trim(GetLine(*active_buf, y)).empty()) y--;
        active_buf->cursor_y = y;
        if (active_buf->cursor_x > (int)GetLine(*active_buf, active_buf->cursor_y).size()) active_buf->cursor_x = (int)GetLine(*active_buf, active_buf->cursor_y).size();
    }

    void MoveParagraphDown() {
        if (active_buf->cursor_y >= (int)active_buf->buffer.size() - 1) return;
        int y = active_buf->cursor_y + 1;
        bool start_blank = Trim(GetLine(*active_buf, active_buf->cursor_y)).empty();
        if (start_blank) {
            while (y < (int)active_buf->buffer.size() - 1 && Trim(GetLine(*active_buf, y)).empty()) y++;
        }
        while (y < (int)active_buf->buffer.size() - 1 && !Trim(GetLine(*active_buf, y)).empty()) y++;
        active_buf->cursor_y = y;
        if (active_buf->cursor_x > (int)GetLine(*active_buf, active_buf->cursor_y).size()) active_buf->cursor_x = (int)GetLine(*active_buf, active_buf->cursor_y).size();
    }

    void MoveCursorLeft() {
        if (active_buf->cursor_x > 0) {
            active_buf->cursor_x = Utf8Previous(GetLine(*active_buf, active_buf->cursor_y), active_buf->cursor_x);
        } else if (active_buf->cursor_y > 0) {
            active_buf->cursor_y--;
            active_buf->cursor_x = (int)GetLine(*active_buf, active_buf->cursor_y).size();
        }
    }

    void MoveCursorRight() {
        if (active_buf->cursor_x < (int)GetLine(*active_buf, active_buf->cursor_y).size()) {
            active_buf->cursor_x = Utf8Next(GetLine(*active_buf, active_buf->cursor_y), active_buf->cursor_x);
        } else if (active_buf->cursor_y < (int)active_buf->buffer.size() - 1) {
            active_buf->cursor_y++;
            active_buf->cursor_x = 0;
        }
    }

    void MoveCursorUp() {
        if (active_buf->cursor_y > 0) {
            active_buf->cursor_y--;
            if (active_buf->cursor_x > (int)GetLine(*active_buf, active_buf->cursor_y).size()) {
                active_buf->cursor_x = (int)GetLine(*active_buf, active_buf->cursor_y).size();
            }
        }
    }

    void MoveCursorDown() {
        if (active_buf->cursor_y < (int)active_buf->buffer.size() - 1) {
            active_buf->cursor_y++;
            if (active_buf->cursor_x > (int)GetLine(*active_buf, active_buf->cursor_y).size()) {
                active_buf->cursor_x = (int)GetLine(*active_buf, active_buf->cursor_y).size();
            }
        }
    }

    void ScrollBy(int lines) {
        int width, height;
        GetWindowSize(width, height);
        int max_scroll = (std::max)(0, (int)active_buf->buffer.size() - (height - 2));

        active_buf->scroll_y = (std::max)(0, (std::min)(max_scroll, active_buf->scroll_y + lines));
        active_buf->cursor_y = (std::max)(0, (std::min)((int)active_buf->buffer.size() - 1, active_buf->cursor_y + lines));
        if (active_buf->cursor_x > (int)GetLine(*active_buf, active_buf->cursor_y).size()) active_buf->cursor_x = (int)GetLine(*active_buf, active_buf->cursor_y).size();
    }

    void ScrollHelpBy(int lines) {
        int width, height;
        GetWindowSize(width, height);
        const int max_scroll = (std::max)(0, static_cast<int>(HelpLines().size()) - height);
        const int previous_scroll = help_scroll_y;
        help_scroll_y = (std::max)(0, (std::min)(max_scroll, help_scroll_y + lines));
        pending_help_scroll_lines += help_scroll_y - previous_scroll;
    }

    void AdvanceExitConfirm(bool save) {
        if (!in_exit_confirm || exit_confirm_cursor >= exit_confirm_pending.size()) return;
        LoadActiveBufferState(exit_confirm_pending[exit_confirm_cursor]);
        if (save && !SaveFile(active_buf->filename)) {
            // Abort EXIT instead of discarding this buffer's changes silently; SaveFile
            // already set an explanatory %IRIS-E-... message.
            in_exit_confirm = false;
            exit_confirm_pending.clear();
            return;
        }
        ++exit_confirm_cursor;
        if (exit_confirm_cursor >= exit_confirm_pending.size()) {
            in_exit_confirm = false;
            running = false;
        } else {
            LoadActiveBufferState(exit_confirm_pending[exit_confirm_cursor]);
            message = "Save changes to " + active_buf->buffer_name + "? (Y/N, Ctrl+C to cancel EXIT)";
        }
    }

    void CancelExitConfirm() {
        in_exit_confirm = false;
        exit_confirm_pending.clear();
        message = "%IRIS-I-CANCELLED, EXIT cancelled";
    }

    static const std::vector<std::string>& CanonicalCommands() {
        static const std::vector<std::string> commands = {
            "HELP", "EXIT", "QUIT", "WRITE", "SAVE", "OPEN", "GET", "INCLUDE", "CLOSE", "SHOW", "BUFFERS",
            "BUFFER", "TOP", "BOTTOM", "RELOAD", "REVERT", "MARK", "GOTO", "LINE", "FIND", "FINDNEXT", "NEXT",
            "UNDO", "REDO", "REPLACE", "SUBSTITUTE", "SUBST", "SET", "FORWARD", "REVERSE", "INSERT",
            "OVERSTRIKE", "CHANGE", "SELECT", "REMOVE", "CUT", "COPY", "PASTE", "FILL", "RECOVER", "LEARN",
            "EXECUTE", "SPLIT", "THEME", "THEMES", "DIFF", "GREP", "HEX", "OTHER", "LUA", "DO", "LUAFILE", "FUZZY", "LSP"
        };
        return commands;
    }

    // DCL-style abbreviation: expands an unambiguous command prefix to its full canonical form.
    bool ExpandCommandAbbreviation(std::string& verb, std::string& error) const {
        const auto& commands = CanonicalCommands();
        if (verb == "EX" || verb == "Q") return true; // established short aliases stay as-is
        if (std::find(commands.begin(), commands.end(), verb) != commands.end()) return true;
        std::vector<std::string> matches;
        for (const auto& command : commands) {
            if (command.rfind(verb, 0) == 0) matches.push_back(command);
        }
        if (matches.size() == 1) { verb = matches.front(); return true; }
        if (matches.size() > 1) {
            error = "%IRIS-E-AMBIGUOUS, Ambiguous command \"" + verb + "\" (";
            for (size_t i = 0; i < matches.size(); ++i) { if (i) error += ", "; error += matches[i]; }
            error += ")";
            return false;
        }
        return true; // no canonical match; fall through to the unrecognized-command handler
    }

    bool ExecuteCommand(const std::string& cmd_str) override {
        std::string trimmed = Trim(cmd_str);
        if (trimmed.empty()) return true;

        std::stringstream ss(trimmed);
        std::string verb;
        ss >> verb;
        verb = ToUpper(verb);

        std::string rest;
        std::getline(ss, rest);
        rest = Trim(rest);

        std::string abbrevError;
        if (!ExpandCommandAbbreviation(verb, abbrevError)) { message = abbrevError; return false; }

        if (verb == "HELP") {
            in_help_mode = true;
            help_scroll_y = 0;
            pending_help_scroll_lines = 0;
        } else if (verb == "EXIT" || verb == "EX") {
            exit_confirm_pending.clear();
            for (size_t i = 0; i < buffers.size(); ++i) {
                if (buffers[i].modified) exit_confirm_pending.push_back(i);
            }
            if (exit_confirm_pending.empty()) {
                running = false;
            } else {
                exit_confirm_cursor = 0;
                in_exit_confirm = true;
                LoadActiveBufferState(exit_confirm_pending[0]);
                message = "Save changes to " + active_buf->buffer_name + "? (Y/N, Ctrl+C to cancel EXIT)";
            }
        } else if (verb == "QUIT" || verb == "Q") {
            bool hasModified = false;
            for (const auto& buffer : buffers) hasModified = hasModified || buffer.modified;
            if (hasModified && ToUpper(rest) != "/FORCE") {
                message = "%IRIS-W-MODIFIED, Unsaved changes; use QUIT /FORCE to discard them";
            } else {
                running = false;
            }
        } else if (verb == "WRITE" || verb == "SAVE") {
            if (rest.empty()) {
                SaveFile(active_buf->filename);
            } else {
                std::string path;
                if (!ParsePathArgument(rest, path)) {
                    message = "%IRIS-E-SYNTAX, invalid file name";
                } else {
                    SaveFile(path);
                }
            }
        } else if (verb == "OPEN" || verb == "GET" || verb == "INCLUDE") {
            if (rest.empty()) {
                message = "%IRIS-E-SYNTAX, OPEN requires a filename";
            } else {
                std::string open_path;
                if (!ParsePathArgument(rest, open_path)) {
                    message = "%IRIS-E-SYNTAX, invalid file name";
                    return false;
                }
                int found_idx = -1;
                for (size_t i = 0; i < buffers.size(); ++i) {
                    if (ToUpper(buffers[i].filename) == ToUpper(open_path)) {
                        found_idx = static_cast<int>(i);
                        break;
                    }
                }
                
                if (found_idx != -1) {
                    LoadActiveBufferState(static_cast<size_t>(found_idx));
                    message = "Switched to buffer: " + active_buf->buffer_name;
                } else {
                    BufferState b;
                    b.filename = open_path;
                    b.buffer_name = GetBufferNameFromPath(open_path);
                    b.read_only = read_only_session;
                    bool is_new = false;
                    std::string load_error;
                    if (!LoadBufferFromFile(b, open_path, is_new, load_error)) {
                        message = "%IRIS-E-READ, " + load_error;
                        return false;
                    }
                    b.current_lang = Highlighter::DetectLanguage(open_path);
                    b.highlight_tokens.resize(b.buffer.size());
                    b.highlight_end_states.resize(b.buffer.size(), HighlightState{});
                    b.highlight_valid.resize(b.buffer.size(), false);
                    
                    if (IsFileReadOnly(open_path)) { b.read_only = true; }
                    
                    buffers.push_back(std::move(b));
                    LoadActiveBufferState(buffers.size() - 1);
                    message = is_new ? "[New File: " + active_buf->filename + "]" :
                        "Opened new buffer: " + active_buf->buffer_name;
                }
            }
        } else if (verb == "CLOSE") {
            if (buffers.size() == 1) {
                message = "%IRIS-E-LASTBUFFER, Cannot close the only buffer";
            } else if (active_buf->modified && ToUpper(rest) != "/FORCE") {
                message = "%IRIS-W-MODIFIED, Save changes or use CLOSE /FORCE";
            } else {
                buffers.erase(buffers.begin() + active_buffer_index);
                if (other_buffer_index >= buffers.size()) {
                    other_buffer_index = buffers.empty() ? 0 : buffers.size() - 1;
                }
                LoadActiveBufferState(active_buffer_index >= buffers.size() ? buffers.size() - 1 : active_buffer_index);
                message = "Buffer closed: " + active_buf->buffer_name;
            }
        } else if (verb == "SHOW" && ToUpper(rest) == "BUFFERS") {
            std::string msg = "Buffers: ";
            for (size_t i = 0; i < buffers.size(); ++i) {
                if (i > 0) msg += ", ";
                msg += (i == active_buffer_index) ? "[" + buffers[i].buffer_name + "]" : buffers[i].buffer_name;
            }
            message = msg;
        } else if (verb == "BUFFERS") {
            std::string msg = "Buffers: ";
            for (size_t i = 0; i < buffers.size(); ++i) {
                if (i > 0) msg += ", ";
                msg += (i == active_buffer_index) ? "[" + buffers[i].buffer_name + "]" : buffers[i].buffer_name;
            }
            message = msg;
        } else if (verb == "BUFFER") {
            if (rest.empty()) {
                message = "Current buffer: " + active_buf->buffer_name;
            } else {
                std::string target = ToUpper(rest);
                int found_idx = -1;
                for (size_t i = 0; i < buffers.size(); ++i) {
                    if (buffers[i].buffer_name == target) {
                        found_idx = static_cast<int>(i);
                        break;
                    }
                }
                if (found_idx != -1) {
                    LoadActiveBufferState(static_cast<size_t>(found_idx));
                    message = "Switched to buffer: " + active_buf->buffer_name;
                } else {
                    LoadActiveBufferState(active_buffer_index);
                    message = "%IRIS-E-NOBUFFER, No buffer named " + target;
                }
            }
        } else if (verb == "TOP") {
            active_buf->cursor_y = 0; active_buf->cursor_x = 0;
            message = "Top of buffer";
        } else if (verb == "BOTTOM" || verb == "BOT") {
            active_buf->cursor_y = (int)active_buf->buffer.size() - 1;
            active_buf->cursor_x = (int)GetLine(*active_buf, active_buf->cursor_y).size();
            message = "Bottom of buffer";
        } else if (verb == "RELOAD" || verb == "REVERT") {
            if (active_buf->modified && ToUpper(rest) != "/FORCE") {
                message = "%IRIS-W-MODIFIED, Use RELOAD /FORCE to discard buffer changes";
            } else {
                LoadFile(active_buf->filename);
            }
        } else if (verb == "MARK") {
            if (rest.empty()) message = "%IRIS-E-SYNTAX, MARK requires a name";
            else { active_buf->bookmarks[ToUpper(rest)] = active_buf->cursor_y; message = "Marked " + ToUpper(rest); }
        } else if (verb == "SHOW" && ToUpper(rest) == "MARKS") {
            std::string marks = "Marks: ";
            for (const auto& [name, line] : active_buf->bookmarks) marks += name + "=" + std::to_string(line + 1) + " ";
            message = marks;
        } else if (verb == "GOTO" && ToUpper(rest).rfind("MARK ", 0) == 0) {
            const std::string name = ToUpper(Trim(rest.substr(5)));
            auto mark = active_buf->bookmarks.find(name);
            if (mark == active_buf->bookmarks.end()) message = "%IRIS-E-NOMARK, No mark named " + name;
            else { active_buf->cursor_y = mark->second; active_buf->cursor_x = 0; message = "Mark " + name; }
        } else if (verb == "GOTO" || verb == "LINE") {
            try {
                std::string num_part = rest;
                if (verb == "GOTO" && rest.size() >= 5 && ToUpper(rest.substr(0, 5)) == "LINE ") {
                    num_part = Trim(rest.substr(5));
                }
                int line = std::stoi(num_part);
                if (line > 0 && line <= (int)active_buf->buffer.size()) {
                    active_buf->cursor_y = line - 1;
                    active_buf->cursor_x = 0;
                    message = "Line " + std::to_string(line);
                } else {
                    message = "%IRIS-E-OUTRANGE, Line number out of range";
                }
            } catch (...) { message = "%IRIS-E-SYNTAX, Invalid line number"; }
        } else if (verb == "FIND") {
            std::string sub = ToUpper(Trim(rest));
            if (sub == "FILE" || sub == "FILES") {
                StartFuzzyPicker(FuzzyPickerKind::Files);
            } else if (sub == "BUFFER" || sub == "BUFFERS") {
                StartFuzzyPicker(FuzzyPickerKind::Buffers);
            } else {
                FindText(rest);
            }
        } else if (verb == "FINDNEXT" || verb == "NEXT") {
            FindText(last_search);
        } else if (verb == "UNDO") {
            Undo();
        } else if (verb == "REDO") {
            Redo();
        } else if (verb == "REPLACE" || verb == "SUBSTITUTE" || verb == "SUBST") {
            ReplaceText(rest);
        } else if (verb == "FILL") {
            FillParagraph();
        } else if (verb == "RECOVER") {
            RecoverFromJournal();
        } else if (verb == "LEARN") {
            ToggleLearn();
        } else if (verb == "EXECUTE") {
            ExecuteLearn();
        } else if (verb == "SPLIT") {
            std::string opt = ToUpper(rest);
            if (opt == "VERT" || opt == "VERTICAL") {
                if (split_mode == SplitMode::Vertical) {
                    split_mode = SplitMode::None;
                    split_view = false;
                    message = "Split view disabled";
                } else {
                    split_mode = SplitMode::Vertical;
                    split_view = true;
                    other_buffer_index = (active_buffer_index + 1 < buffers.size()) ? active_buffer_index + 1 : active_buffer_index;
                    message = "Vertical split enabled (GOLD-O or OTHER to switch pane)";
                }
                rendered_valid = false;
            } else {
                if (split_mode == SplitMode::Horizontal) {
                    split_mode = SplitMode::None;
                    split_view = false;
                    message = "Split view disabled";
                } else {
                    split_mode = SplitMode::Horizontal;
                    split_view = true;
                    other_scroll_y = active_buf->scroll_y;
                    other_buffer_index = active_buffer_index;
                    message = "Horizontal split enabled (GOLD-9/GOLD-0 scroll other window)";
                }
                rendered_valid = false;
            }
        } else if (verb == "OTHER" || verb == "OTHER_WINDOW") {
            if (!split_view) {
                message = "%IRIS-E-NOSPLIT, Split view is not active";
            } else {
                active_pane_is_secondary = !active_pane_is_secondary;
                if (split_mode == SplitMode::Vertical && other_buffer_index < buffers.size()) {
                    size_t cur = active_buffer_index;
                    active_buffer_index = other_buffer_index;
                    other_buffer_index = cur;
                    active_buf = &buffers[active_buffer_index];
                }
                rendered_valid = false;
                message = active_pane_is_secondary ? "Active pane: Secondary" : "Active pane: Primary";
            }
        } else if (verb == "THEME") {
            std::string color = ToUpper(rest);
            if (color.empty()) {
                message = "%IRIS-E-SYNTAX, THEME requires a name: DEFAULT, ONEDARK, MONOKAI, DRACULA, NORD, SOLARIZED, GRUVBOX, etc. (type THEMES to list)";
            } else if (IrisThemeManager::SetTheme(color)) {
                rendered_valid = false;
                message = "Theme: " + IrisThemeManager::GetCurrentTheme().name;
            } else {
                message = "%IRIS-E-UNKNOWN, Unknown theme \"" + rest + "\" (type THEMES to list all)";
            }
        } else if (verb == "THEMES") {
            auto list = IrisThemeManager::GetAvailableThemes();
            std::string s = "Available themes: ";
            for (size_t i = 0; i < list.size(); ++i) {
                if (i > 0) s += ", ";
                s += list[i];
            }
            message = s;
        } else if (verb == "DIFF") {
            UpdateGitGutter(*active_buf);
            std::vector<std::string> cur_lines;
            cur_lines.reserve(active_buf->buffer.size());
            for (size_t i = 0; i < active_buf->buffer.size(); ++i) {
                cur_lines.push_back(GetLine(*active_buf, static_cast<int>(i)));
            }
            std::string diff_output = IrisGit::GenerateUnifiedDiff(active_buf->buffer_name, active_buf->git_head_lines, cur_lines);
            int found_idx = -1;
            for (size_t i = 0; i < buffers.size(); ++i) {
                if (buffers[i].buffer_name == "[DIFF]") {
                    found_idx = static_cast<int>(i);
                    break;
                }
            }
            if (found_idx >= 0) {
                LoadActiveBufferState(found_idx);
            } else {
                BufferState b;
                b.buffer_name = "[DIFF]";
                b.filename = "[DIFF]";
                b.current_lang = Lang::Plain;
                buffers.push_back(std::move(b));
                LoadActiveBufferState(buffers.size() - 1);
            }
            active_buf->buffer.clear();
            std::istringstream stream(diff_output);
            std::string line;
            while (std::getline(stream, line)) {
                if (!line.empty() && line.back() == '\r') line.pop_back();
                PushLine(active_buf->buffer, std::move(line));
            }
            if (active_buf->buffer.empty()) PushLine(active_buf->buffer, "");
            active_buf->read_only = true;
            active_buf->modified = false;
            rendered_valid = false;
            message = "Generated unified diff against git HEAD in buffer [DIFF]";
        } else if (verb == "GREP") {
            StartGrepPicker(rest);
        } else if (verb == "HEX") {
            if (!rest.empty()) {
                ExecuteCommand("OPEN " + rest);
            }
            active_buf->hex_mode = !active_buf->hex_mode;
            rendered_valid = false;
            message = active_buf->hex_mode ? "Hex / binary mode enabled" : "Hex / binary mode disabled";
        } else if (verb == "SET") {
            std::string opt = ToUpper(rest);
            if (opt == "AUTO CLOSE ON" || opt == "AUTOCLOSE ON") { auto_close_enabled = true; message = "Auto-closing brackets enabled"; }
            else if (opt == "AUTO CLOSE OFF" || opt == "AUTOCLOSE OFF") { auto_close_enabled = false; message = "Auto-closing brackets disabled"; }
            else if (opt == "BRACKET ON" || opt == "BRACKET MATCH ON") { bracket_match_enabled = true; message = "Bracket matching enabled"; }
            else if (opt == "BRACKET OFF" || opt == "BRACKET MATCH OFF") { bracket_match_enabled = false; message = "Bracket matching disabled"; }
            else if (opt == "PERSISTENT UNDO ON" || opt == "UNDO CACHE ON") { persistent_undo_enabled = true; message = "Persistent undo enabled"; }
            else if (opt == "PERSISTENT UNDO OFF" || opt == "UNDO CACHE OFF") { persistent_undo_enabled = false; message = "Persistent undo disabled"; }
            else if (opt == "INSERT") { active_buf->insert_mode = true; message = "Insert mode"; }
            else if (opt == "OVERSTRIKE") { active_buf->insert_mode = false; message = "Overstrike mode"; }
            else if (opt == "FORWARD") { active_buf->forward_dir = true; message = "Forward direction"; }
            else if (opt == "REVERSE") { active_buf->forward_dir = false; message = "Reverse direction"; }
            else if (opt == "READ-ONLY" || opt == "READONLY") { active_buf->read_only = true; message = "Read-only mode"; }
            else if (opt == "WRITE") { active_buf->read_only = false; message = "Write mode"; }
            else if (opt == "CASE ON") { search_case_sensitive = true; message = "Case-sensitive search"; }
            else if (opt == "CASE OFF") { search_case_sensitive = false; message = "Case-insensitive search"; }
            else if (opt == "WORD ON") { search_whole_word = true; message = "Whole-word search"; }
            else if (opt == "WORD OFF") { search_whole_word = false; message = "Substring search"; }
            else if (opt == "LINE NUMBERS ON") { show_line_numbers = true; message = "Line numbers enabled"; }
            else if (opt == "LINE NUMBERS OFF") { show_line_numbers = false; message = "Line numbers disabled"; }
            else if (opt == "HIGHLIGHT ON") { syntax_highlighting = true; message = "Syntax highlighting enabled"; }
            else if (opt == "HIGHLIGHT OFF") { syntax_highlighting = false; message = "Syntax highlighting disabled"; }
            else if (opt == "WRAP ON") { word_wrap = true; message = "Word wrap enabled"; }
            else if (opt == "WRAP OFF") { word_wrap = false; message = "Word wrap disabled"; }
            else if (opt.rfind("TAB WIDTH ", 0) == 0) {
                try { tab_width = (std::max)(1, (std::min)(16, std::stoi(Trim(rest.substr(10))))); message = "Tab width: " + std::to_string(tab_width); }
                catch (...) { message = "%IRIS-E-SYNTAX, Tab width must be 1 through 16"; }
            } else if (opt == "RECTANGLE ON") { rectangular_selection = true; message = "Rectangular selection enabled"; }
            else if (opt == "RECTANGLE OFF") { rectangular_selection = false; message = "Stream selection enabled"; }
            else if (opt == "SPLIT ON") { split_view = true; other_scroll_y = active_buf->scroll_y; rendered_valid = false; message = "Split window enabled"; }
            else if (opt == "SPLIT OFF") { split_view = false; rendered_valid = false; message = "Split window disabled"; }
            else if (opt == "AUTO INDENT ON") { auto_indent = true; message = "Auto indent enabled"; }
            else if (opt == "AUTO INDENT OFF") { auto_indent = false; message = "Auto indent disabled"; }
            else if (opt.rfind("LEFT MARGIN ", 0) == 0) {
                try { left_margin = (std::max)(0, std::stoi(Trim(rest.substr(12)))); message = "Left margin: " + std::to_string(left_margin); }
                catch (...) { message = "%IRIS-E-SYNTAX, Left margin must be a number"; }
            } else if (opt.rfind("RIGHT MARGIN ", 0) == 0) {
                try { right_margin = (std::max)(1, std::stoi(Trim(rest.substr(13)))); message = "Right margin: " + std::to_string(right_margin); }
                catch (...) { message = "%IRIS-E-SYNTAX, Right margin must be a number"; }
            } else if (opt.rfind("LANGUAGE ", 0) == 0) {
                const std::string language = ToUpper(Trim(rest.substr(9)));
                static const std::vector<std::pair<std::string, Lang>> languages = {{"TEXT", Lang::Plain}, {"C", Lang::C_Cpp}, {"C++", Lang::C_Cpp}, {"PYTHON", Lang::Python}, {"JAVASCRIPT", Lang::JavaScript}, {"POWERSHELL", Lang::PowerShell}, {"SHELL", Lang::Shell}, {"BASIC", Lang::Basic}, {"LUA", Lang::Lua}};
                auto found = std::find_if(languages.begin(), languages.end(), [&language](const auto& entry) { return entry.first == language; });
                if (found == languages.end()) message = "%IRIS-E-UNKNOWN, Unknown language";
                else { active_buf->current_lang = found->second; InvalidateHighlightFrom(0); message = "Language: " + Highlighter::GetLangName(found->second); }
            }
            else message = "%IRIS-E-UNKNOWN, Unknown SET qualifier";
        } else if (verb == "FORWARD") {
            active_buf->forward_dir = true;
            message = "Forward direction";
        } else if (verb == "REVERSE") {
            active_buf->forward_dir = false;
            message = "Reverse direction";
        } else if (verb == "INSERT") {
            active_buf->insert_mode = true;
            message = "Insert mode";
        } else if (verb == "OVERSTRIKE") {
            active_buf->insert_mode = false;
            message = "Overstrike mode";
        } else if (verb == "CHANGE") {
            std::string opt = ToUpper(rest);
            if (opt == "DIRECTION") {
                active_buf->forward_dir = !active_buf->forward_dir;
                message = active_buf->forward_dir ? "Forward direction" : "Reverse direction";
            } else if (opt == "MODE") {
                active_buf->insert_mode = !active_buf->insert_mode;
                message = active_buf->insert_mode ? "Insert mode" : "Overstrike mode";
            } else {
                message = "%IRIS-E-UNKNOWN, Unknown CHANGE qualifier";
            }
        } else if (verb == "SELECT") {
            selecting = true; sel_start_x = active_buf->cursor_x; sel_start_y = active_buf->cursor_y;
            message = "Select start marked";
        } else if (verb == "REMOVE" || verb == "CUT") {
            CutSelection();
        } else if (verb == "COPY") {
            CopySelection();
        } else if ((verb == "INSERT" && ToUpper(rest) == "HERE") || verb == "PASTE") {
            PasteClipboard();
        } else if (verb == "LUA") {
            if (rest.empty()) {
                message = "%IRIS-E-SYNTAX, LUA requires lua code string";
                return false;
            }
            std::string err;
            if (!script_engine.RunString(rest, err)) {
                message = "%IRIS-E-LUA, " + err;
                return false;
            }
            return true;
        } else if (verb == "DO" || verb == "LUAFILE") {
            if (rest.empty()) {
                message = "%IRIS-E-SYNTAX, DO requires a script file path";
                return false;
            }
            std::string err;
            if (!script_engine.RunFile(rest, err)) {
                message = "%IRIS-E-LUA, " + err;
                return false;
            }
            return true;
        } else if (verb == "FUZZY") {
            std::string sub = ToUpper(rest);
            if (sub == "BUFFERS" || sub == "BUFFER") {
                StartFuzzyPicker(FuzzyPickerKind::Buffers);
            } else {
                StartFuzzyPicker(FuzzyPickerKind::Files);
            }
            return true;
        } else if (verb == "LSP") {
            std::string sub = ToUpper(rest);
            if (sub.rfind("START", 0) == 0 || sub.rfind("INIT", 0) == 0) {
                size_t sp = rest.find(' ');
                std::string cmd = (sp != std::string::npos) ? Trim(rest.substr(sp + 1)) : "";
                if (cmd.empty()) {
                    message = "%IRIS-E-SYNTAX, LSP START requires server command (e.g. LSP START clangd)";
                    return false;
                }
                std::string err;
                if (!StartLsp(cmd, ".", err)) {
                    message = "%IRIS-E-LSP, " + err;
                    return false;
                }
                message = "LSP server started: " + cmd;
                return true;
            } else if (sub == "STOP") {
                StopLsp();
                message = "LSP server stopped";
                return true;
            } else if (sub == "STATUS") {
                message = lsp_client.IsRunning() ? "LSP active (" + lsp_client.GetServerCommand() + ")" : "LSP stopped";
                return true;
            } else if (sub == "HOVER") {
                RequestLspHover();
                return true;
            } else if (sub == "GOTO" || sub == "DEFINITION" || sub == "DEF") {
                RequestLspGoto();
                return true;
            } else if (sub == "NEXT" || sub == "DIAGNOSTIC" || sub == "DIAGNOSTICS") {
                RequestLspNextDiagnostic();
                return true;
            } else {
                message = "%IRIS-E-SYNTAX, LSP commands: START <cmd>, STOP, STATUS, HOVER, GOTO, NEXT";
                return false;
            }
        } else if (script_engine.HasCustomCommand(verb)) {
            std::string err;
            if (!script_engine.ExecuteCustomCommand(verb, rest, err)) {
                message = "%IRIS-E-LUA, " + err;
                return false;
            }
            return true;
        } else {
            message = "%IRIS-E-UNREC, Unrecognized command: " + verb + " (Type HELP for list)";
            return false;
        }
        return true;
    }

    void SetMessage(const std::string& msg) override {
        message = msg;
        rendered_valid = false;
    }

    size_t GetLineCount() const override {
        return active_buf ? active_buf->buffer.size() : 0;
    }

    std::string GetLine(size_t line_1based) const override {
        if (!active_buf || line_1based == 0 || line_1based > active_buf->buffer.size()) return "";
        return IrisEditor::GetLine(*active_buf, static_cast<int>(line_1based - 1));
    }

    bool SetLine(size_t line_1based, const std::string& text) override {
        if (!active_buf || line_1based == 0 || line_1based > active_buf->buffer.size() || CheckReadOnly()) return false;
        SaveUndoSnapshot();
        IrisEditor::SetLine(*active_buf, static_cast<int>(line_1based - 1), text);
        InvalidateHighlightLine(static_cast<int>(line_1based - 1));
        active_buf->modified = true;
        rendered_valid = false;
        return true;
    }

    bool InsertLine(size_t line_1based, const std::string& text) override {
        if (!active_buf || line_1based == 0 || line_1based > active_buf->buffer.size() + 1 || CheckReadOnly()) return false;
        SaveUndoSnapshot();
        InsertLineAt(active_buf->buffer, active_buf->buffer.begin() + (line_1based - 1), text);
        SyncHighlightStorage();
        InvalidateHighlightFrom(static_cast<int>(line_1based - 1));
        active_buf->modified = true;
        rendered_valid = false;
        return true;
    }

    bool DeleteLine(size_t line_1based) override {
        if (!active_buf || line_1based == 0 || line_1based > active_buf->buffer.size() || CheckReadOnly()) return false;
        SaveUndoSnapshot();
        size_t idx = line_1based - 1;
        active_buf->buffer.erase(active_buf->buffer.begin() + idx);
        if (idx < active_buf->highlight_tokens.size()) {
            active_buf->highlight_tokens.erase(active_buf->highlight_tokens.begin() + idx);
            active_buf->highlight_end_states.erase(active_buf->highlight_end_states.begin() + idx);
            active_buf->highlight_valid.erase(active_buf->highlight_valid.begin() + idx);
        }
        if (active_buf->buffer.empty()) PushLine(active_buf->buffer, "");
        if (active_buf->cursor_y >= static_cast<int>(active_buf->buffer.size())) {
            active_buf->cursor_y = (std::max)(0, static_cast<int>(active_buf->buffer.size()) - 1);
        }
        SyncHighlightStorage();
        InvalidateHighlightFrom(static_cast<int>(idx));
        active_buf->modified = true;
        rendered_valid = false;
        return true;
    }

    void InsertText(const std::string& text) override {
        if (CheckReadOnly() || text.empty()) return;
        SaveUndoSnapshot();
        std::vector<std::string> parts;
        std::string current;
        for (char c : text) {
            if (c == '\r') continue;
            if (c == '\n') {
                parts.push_back(current);
                current.clear();
            } else {
                current.push_back(c);
            }
        }
        parts.push_back(current);

        std::string curLine = IrisEditor::GetLine(*active_buf, active_buf->cursor_y);
        const std::string suffix = curLine.substr(active_buf->cursor_x);
        curLine.erase(active_buf->cursor_x);
        curLine += parts.front();

        int changedLine = active_buf->cursor_y;
        if (parts.size() == 1) {
            curLine += suffix;
            IrisEditor::SetLine(*active_buf, active_buf->cursor_y, std::move(curLine));
            active_buf->cursor_x += static_cast<int>(parts.front().size());
            InvalidateHighlightLine(changedLine);
        } else {
            IrisEditor::SetLine(*active_buf, active_buf->cursor_y, std::move(curLine));
            auto insertion = active_buf->buffer.begin() + active_buf->cursor_y + 1;
            for (size_t index = 1; index + 1 < parts.size(); ++index) {
                insertion = InsertLineAt(active_buf->buffer, insertion, parts[index]) + 1;
            }
            InsertLineAt(active_buf->buffer, insertion, parts.back() + suffix);
            active_buf->cursor_y += static_cast<int>(parts.size()) - 1;
            active_buf->cursor_x = static_cast<int>(parts.back().size());
            SyncHighlightStorage();
            InvalidateHighlightFrom(changedLine);
        }
        active_buf->modified = true;
        rendered_valid = false;
    }

    std::pair<int, int> GetCursor() const override {
        return { active_buf ? active_buf->cursor_y + 1 : 1, active_buf ? active_buf->cursor_x + 1 : 1 };
    }

    void SetCursor(int line_1based, int col_1based) override {
        if (!active_buf) return;
        int y = (std::max)(0, (std::min)(static_cast<int>(active_buf->buffer.size()) - 1, line_1based - 1));
        std::string line = IrisEditor::GetLine(*active_buf, y);
        int x = (std::max)(0, (std::min)(static_cast<int>(line.size()), col_1based - 1));
        active_buf->cursor_y = y;
        active_buf->cursor_x = x;
        rendered_valid = false;
    }

    std::string GetBufferName() const override {
        return active_buf ? active_buf->buffer_name : "";
    }

    std::string GetFilename() const override {
        return active_buf ? active_buf->filename : "";
    }

    bool GetSelection(int& s_line, int& s_col, int& e_line, int& e_col, std::string& text) const override {
        if (!HasTextSelection()) return false;
        int startX = 0, startY = 0, endX = 0, endY = 0;
        GetSelectionBounds(startX, startY, endX, endY);
        s_line = startY + 1;
        s_col = startX + 1;
        e_line = endY + 1;
        e_col = endX + 1;
        text.clear();
        if (startY == endY) {
            text = IrisEditor::GetLine(*active_buf, startY).substr(startX, endX - startX);
        } else {
            text = IrisEditor::GetLine(*active_buf, startY).substr(startX);
            for (int line = startY + 1; line < endY; ++line) {
                text += "\n" + IrisEditor::GetLine(*active_buf, line);
            }
            text += "\n" + IrisEditor::GetLine(*active_buf, endY).substr(0, endX);
        }
        return true;
    }

    void OpenFuzzyPicker(bool files) override {
        StartFuzzyPicker(files ? FuzzyPickerKind::Files : FuzzyPickerKind::Buffers);
    }

    bool StartLsp(const std::string& cmd, const std::string& dir, std::string& error) override {
        bool ok = lsp_client.Start(cmd, dir, error);
        if (ok && active_buf) {
            lsp_client.NotifyDidOpen(active_buf->filename, Highlighter::GetLangName(active_buf->current_lang), GetFullBufferText(*active_buf));
        }
        rendered_valid = false;
        return ok;
    }

    void StopLsp() override {
        lsp_client.Stop();
        rendered_valid = false;
    }

    bool IsLspRunning() const override {
        return lsp_client.IsRunning();
    }

    void RequestLspHover() override {
        if (!lsp_client.IsRunning() || !active_buf) {
            message = "%IRIS-E-NOLSP, LSP server not active (use LSP START <cmd>)";
            return;
        }
        lsp_client.RequestHover(active_buf->filename, active_buf->cursor_y + 1, active_buf->cursor_x + 1,
            [this](const std::string& hover_text) {
                if (hover_text.empty()) {
                    message = "LSP: No hover information available";
                } else {
                    std::stringstream ss(hover_text);
                    std::string first_line;
                    while (std::getline(ss, first_line)) {
                        std::string t = Trim(first_line);
                        if (!t.empty() && t != "```" && t.rfind("```", 0) != 0) {
                            message = "LSP: " + t;
                            break;
                        }
                    }
                    if (message.rfind("LSP: ", 0) != 0) message = "LSP: " + hover_text.substr(0, 80);
                }
                rendered_valid = false;
            });
    }

    void RequestLspGoto() override {
        if (!lsp_client.IsRunning() || !active_buf) {
            message = "%IRIS-E-NOLSP, LSP server not active (use LSP START <cmd>)";
            return;
        }
        lsp_client.RequestDefinition(active_buf->filename, active_buf->cursor_y + 1, active_buf->cursor_x + 1,
            [this](const std::vector<LspLocation>& locs) {
                if (locs.empty()) {
                    message = "LSP: No definition found";
                } else {
                    const auto& target = locs.front();
                    ExecuteCommand("OPEN " + target.file_path);
                    SetCursor(target.line, target.col);
                    message = "LSP: Jumped to definition at " + target.file_path + ":" + std::to_string(target.line);
                }
                rendered_valid = false;
            });
    }

    void RequestLspNextDiagnostic() override {
        if (!lsp_client.IsRunning() || !active_buf) {
            message = "%IRIS-E-NOLSP, LSP server not active (use LSP START <cmd>)";
            return;
        }
        LspDiagnostic diag;
        if (lsp_client.GetNextDiagnostic(active_buf->filename, active_buf->cursor_y + 1, diag)) {
            SetCursor(diag.line, diag.col);
            const char* sev = diag.severity == LspDiagnosticSeverity::Error ? "Error" :
                             (diag.severity == LspDiagnosticSeverity::Warning ? "Warning" : "Info");
            message = std::string(sev) + " [Ln " + std::to_string(diag.line) + "]: " + diag.message;
        } else {
            message = "LSP: No diagnostics reported for this file";
        }
        rendered_valid = false;
    }

    bool SetTheme(const std::string& name) override {
        bool ok = IrisThemeManager::SetTheme(name);
        if (ok) {
            rendered_valid = false;
            message = "Theme: " + IrisThemeManager::GetCurrentTheme().name;
        }
        return ok;
    }

    std::string GetGitBranch() const override {
        return git_branch;
    }

    void ProjectGrep(const std::string& query) override {
        StartGrepPicker(query);
    }

    void FormatWithLsp() override {
        if (!lsp_client.IsRunning() || !active_buf) {
            message = "%IRIS-E-NOLSP, LSP server not active (use LSP START <cmd>)";
            return;
        }
        message = "Requesting LSP formatting...";
        lsp_client.RequestFormatting(active_buf->filename, tab_width, true, [this](const std::vector<LspTextEdit>& edits) {
            if (read_only_session || !active_buf || active_buf->read_only) {
                message = "%IRIS-E-READONLY, Buffer is read-only";
                rendered_valid = false;
                return;
            }
            if (edits.empty()) {
                message = "LSP: Already formatted (no changes needed)";
                return;
            }
            struct PreparedEdit {
                const LspTextEdit* edit;
                int start_line;
                int start_col;
                int end_line;
                int end_col;
            };
            std::vector<PreparedEdit> prepared;
            prepared.reserve(edits.size());
            const LspPositionEncoding encoding = lsp_client.GetPositionEncoding();
            for (const auto& edit : edits) {
                if (!edit.valid || edit.start_line < 1 ||
                    edit.start_line > static_cast<int>(active_buf->buffer.size()) ||
                    edit.end_line < edit.start_line ||
                    edit.end_line > static_cast<int>(active_buf->buffer.size()) ||
                    edit.start_col < 1 || edit.end_col < 1) {
                    message = "%IRIS-E-LSP, Invalid formatting edit range";
                    rendered_valid = false;
                    return;
                }
                std::size_t start_byte = 0, end_byte = 0;
                if (!LspCharacterToByteOffset(
                        GetLine(*active_buf, edit.start_line - 1), edit.start_col - 1,
                        encoding, start_byte) ||
                    !LspCharacterToByteOffset(
                        GetLine(*active_buf, edit.end_line - 1), edit.end_col - 1,
                        encoding, end_byte) ||
                    (edit.start_line == edit.end_line && start_byte > end_byte)) {
                    message = "%IRIS-E-LSP, Formatting edit position is outside the buffer";
                    rendered_valid = false;
                    return;
                }
                prepared.push_back({
                    &edit, edit.start_line - 1, static_cast<int>(start_byte),
                    edit.end_line - 1, static_cast<int>(end_byte)
                });
            }

            std::sort(prepared.begin(), prepared.end(), [](const PreparedEdit& a, const PreparedEdit& b) {
                if (a.start_line != b.start_line) return a.start_line < b.start_line;
                return a.start_col < b.start_col;
            });
            for (size_t i = 1; i < prepared.size(); ++i) {
                const auto& previous = prepared[i - 1];
                const auto& current = prepared[i];
                const bool starts_before_previous_end =
                    current.start_line < previous.end_line ||
                    (current.start_line == previous.end_line &&
                     current.start_col < previous.end_col);
                const bool duplicate_start = current.start_line == previous.start_line &&
                    current.start_col == previous.start_col;
                if (starts_before_previous_end || duplicate_start) {
                    message = "%IRIS-E-LSP, Overlapping formatting edits rejected";
                    rendered_valid = false;
                    return;
                }
            }
            std::sort(prepared.begin(), prepared.end(), [](const PreparedEdit& a, const PreparedEdit& b) {
                if (a.start_line != b.start_line) return a.start_line > b.start_line;
                return a.start_col > b.start_col;
            });

            SaveUndoSnapshot();
            for (const auto& prepared_edit : prepared) {
                const LspTextEdit& edit = *prepared_edit.edit;
                const int s_line = prepared_edit.start_line;
                const int e_line = prepared_edit.end_line;
                const int s_col = prepared_edit.start_col;
                const int e_col = prepared_edit.end_col;

                std::string prefix = GetLine(*active_buf, s_line).substr(0, s_col);
                std::string suffix = GetLine(*active_buf, e_line).substr(e_col);

                std::vector<std::string> replacement_lines;
                std::istringstream iss(edit.new_text);
                std::string l;
                while (std::getline(iss, l)) {
                    if (!l.empty() && l.back() == '\r') l.pop_back();
                    replacement_lines.push_back(std::move(l));
                }
                if (replacement_lines.empty()) replacement_lines.push_back("");

                replacement_lines.front() = prefix + replacement_lines.front();
                replacement_lines.back() += suffix;

                active_buf->buffer.erase(active_buf->buffer.begin() + s_line, active_buf->buffer.begin() + e_line + 1);
                BufferType new_nodes;
                for (auto& rl : replacement_lines) {
                    PushLine(new_nodes, std::move(rl));
                }
                active_buf->buffer.insert(active_buf->buffer.begin() + s_line, new_nodes.begin(), new_nodes.end());
            }
            active_buf->modified = true;
            ++active_buf->buffer_version;
            SyncHighlightStorage();
            InvalidateHighlightFrom(0);
            message = "LSP: Formatted buffer (" + std::to_string(edits.size()) + " edits applied)";
            rendered_valid = false;
        });
    }

    void FindText(const std::string& target) {
        if (target.empty()) return;
        last_search = target;
        const std::string needle = search_case_sensitive ? target : ToUpper(target);
        auto matches = [&](const std::string& line, size_t start, bool reverse) {
            const std::string haystack = search_case_sensitive ? line : ToUpper(line);
            size_t found = reverse ? haystack.rfind(needle, start) : haystack.find(needle, start);
            while (found != std::string::npos && search_whole_word) {
                const bool left = found == 0 || !IsWordChar(static_cast<unsigned char>(line[found - 1]));
                const size_t after = found + target.size();
                const bool right = after >= line.size() || !IsWordChar(static_cast<unsigned char>(line[after]));
                if (left && right) break;
                found = reverse ? (found == 0 ? std::string::npos : haystack.rfind(needle, found - 1)) : haystack.find(needle, found + 1);
            }
            return found;
        };
        if (active_buf->forward_dir) {
            for (int r = active_buf->cursor_y; r < (int)active_buf->buffer.size(); ++r) {
                size_t pos = matches(GetLine(*active_buf, r), (r == active_buf->cursor_y ? active_buf->cursor_x + 1 : 0), false);
                if (pos != std::string::npos) {
                    active_buf->cursor_y = r; active_buf->cursor_x = (int)pos;
                    message = "Found: " + target;
                    return;
                }
            }
        } else {
            for (int r = active_buf->cursor_y; r >= 0; --r) {
                if (r == active_buf->cursor_y && active_buf->cursor_x == 0) continue;
                size_t pos = matches(GetLine(*active_buf, r), (r == active_buf->cursor_y ? active_buf->cursor_x - 1 : std::string::npos), true);
                if (pos != std::string::npos) {
                    active_buf->cursor_y = r; active_buf->cursor_x = (int)pos;
                    message = "Found: " + target;
                    return;
                }
            }
        }
        message = "%IRIS-W-NOTFOUND, String not found: " + target;
    }

    bool ParseCommandArguments(const std::string& input, std::vector<std::string>& args, std::string& error) const {
        args.clear();
        std::string current;
        bool inQuote = false;
        bool escaped = false;
        bool tokenStarted = false;

        for (char ch : input) {
            if (escaped) {
                current += ch;
                escaped = false;
                tokenStarted = true;
                continue;
            }
            if (inQuote && ch == '\\') {
                escaped = true;
                tokenStarted = true;
                continue;
            }
            if (ch == '"') {
                inQuote = !inQuote;
                tokenStarted = true;
                continue;
            }
            if (!inQuote && std::isspace((unsigned char)ch)) {
                if (tokenStarted) {
                    args.push_back(current);
                    current.clear();
                    tokenStarted = false;
                }
                continue;
            }
            current += ch;
            tokenStarted = true;
        }

        if (escaped) current += '\\';
        if (inQuote) {
            error = "%IRIS-E-SYNTAX, Missing closing quote";
            return false;
        }
        if (tokenStarted) args.push_back(current);
        return true;
    }

    void ReplaceText(const std::string& spec) {
        if (CheckReadOnly()) return;
        SaveUndoSnapshot();

        std::vector<std::string> args;
        std::string error;
        if (!ParseCommandArguments(spec, args, error)) {
            message = error;
            return;
        }

        bool replaceAll = false;
        if (!args.empty() && ToUpper(args.front()) == "ALL") {
            replaceAll = true;
            args.erase(args.begin());
        }
        if (!args.empty() && ToUpper(args.back()) == "ALL") {
            replaceAll = true;
            args.pop_back();
        }

        if (args.size() != 2 || args[0].empty()) {
            message = "%IRIS-E-SYNTAX, Use REPLACE <old> <new> or REPLACE ALL <old> <new>";
            return;
        }

        const std::string& target = args[0];
        const std::string& replacement = args[1];
        int firstChangedLine = -1;
        int replacements = 0;

        if (replaceAll) {
            for (int lineIndex = 0; lineIndex < static_cast<int>(active_buf->buffer.size()); ++lineIndex) {
                std::string line = GetLine(*active_buf, lineIndex);
                size_t pos = 0;
                bool changed = false;
                while ((pos = line.find(target, pos)) != std::string::npos) {
                    line.replace(pos, target.size(), replacement);
                    if (firstChangedLine < 0) firstChangedLine = lineIndex;
                    ++replacements;
                    pos += replacement.size();
                    changed = true;
                }
                if (changed) SetLine(*active_buf, lineIndex, std::move(line));
            }
        } else if (active_buf->forward_dir) {
            for (int lineIndex = active_buf->cursor_y; lineIndex < static_cast<int>(active_buf->buffer.size()); ++lineIndex) {
                std::string line = GetLine(*active_buf, lineIndex);
                size_t start = (lineIndex == active_buf->cursor_y) ? static_cast<size_t>(active_buf->cursor_x) : 0;
                size_t pos = line.find(target, start);
                if (pos != std::string::npos) {
                    line.replace(pos, target.size(), replacement);
                    SetLine(*active_buf, lineIndex, std::move(line));
                    active_buf->cursor_y = lineIndex;
                    active_buf->cursor_x = static_cast<int>(pos + replacement.size());
                    firstChangedLine = lineIndex;
                    replacements = 1;
                    break;
                }
            }
        } else {
            for (int lineIndex = active_buf->cursor_y; lineIndex >= 0; --lineIndex) {
                std::string line = GetLine(*active_buf, lineIndex);
                size_t pos = std::string::npos;
                if (lineIndex == active_buf->cursor_y) {
                    if (active_buf->cursor_x > 0) pos = line.rfind(target, active_buf->cursor_x - 1);
                } else {
                    pos = line.rfind(target);
                }
                if (pos != std::string::npos) {
                    line.replace(pos, target.size(), replacement);
                    SetLine(*active_buf, lineIndex, std::move(line));
                    active_buf->cursor_y = lineIndex;
                    active_buf->cursor_x = static_cast<int>(pos);
                    firstChangedLine = lineIndex;
                    replacements = 1;
                    break;
                }
            }
        }

        if (replacements == 0) {
            message = "%IRIS-W-NOTFOUND, String not found: " + target;
            return;
        }

        active_buf->modified = true;
        InvalidateHighlightFrom(firstChangedLine);
        selecting = false;
        message = replaceAll ? std::to_string(replacements) + " replacements made" : "Replaced: " + target;
    }

    bool HasTextSelection() const {
        return selecting && (sel_start_x != active_buf->cursor_x || sel_start_y != active_buf->cursor_y);
    }

    void IndentSelection(bool removeIndent) {
        if (CheckReadOnly()) return;
        const int firstLine = HasTextSelection() ? (std::min)(sel_start_y, active_buf->cursor_y) : active_buf->cursor_y;
        const int lastLine = HasTextSelection() ? (std::max)(sel_start_y, active_buf->cursor_y) : active_buf->cursor_y;
        SaveUndoSnapshot();
        for (int line = firstLine; line <= lastLine; ++line) {
            std::string text = GetLine(*active_buf, line);
            if (removeIndent) {
                if (text.rfind("    ", 0) == 0) text.erase(0, 4);
                else if (!text.empty() && text[0] == '\t') text.erase(0, 1);
            } else {
                text.insert(0, "    ");
            }
            SetLine(*active_buf, line, std::move(text));
        }
        active_buf->modified = true;
        InvalidateHighlightFrom(firstLine);
        message = removeIndent ? "Selection outdented" : "Selection indented";
    }

    void GetSelectionBounds(int& startX, int& startY, int& endX, int& endY) const {
        const bool anchorBeforeCursor = sel_start_y < active_buf->cursor_y ||
            (sel_start_y == active_buf->cursor_y && sel_start_x <= active_buf->cursor_x);
        startX = anchorBeforeCursor ? sel_start_x : active_buf->cursor_x;
        startY = anchorBeforeCursor ? sel_start_y : active_buf->cursor_y;
        endX = anchorBeforeCursor ? active_buf->cursor_x : sel_start_x;
        endY = anchorBeforeCursor ? active_buf->cursor_y : sel_start_y;
    }

    bool IsSelectionCharacter(int line, int column) const {
        if (!HasTextSelection()) return false;

        int startX, startY, endX, endY;
        GetSelectionBounds(startX, startY, endX, endY);
        if (rectangular_selection) {
            const int left = (std::min)(sel_start_x, active_buf->cursor_x);
            const int right = (std::max)(sel_start_x, active_buf->cursor_x);
            const int top = (std::min)(sel_start_y, active_buf->cursor_y);
            const int bottom = (std::max)(sel_start_y, active_buf->cursor_y);
            return line >= top && line <= bottom && column >= left && column < right;
        }
        if (line < startY || line > endY) return false;
        if (startY == endY) return line == startY && column >= startX && column < endX;
        if (line == startY) return column >= startX;
        if (line == endY) return column < endX;
        return true;
    }

    bool CopySelection() {
        if (!HasTextSelection()) {
            clipboard = GetLine(*active_buf, active_buf->cursor_y);
            WriteSystemClipboard();
            message = std::to_string(clipboard.size()) + " characters copied from current line";
            return true;
        }

        int startX, startY, endX, endY;
        GetSelectionBounds(startX, startY, endX, endY);
        clipboard.clear();
        if (rectangular_selection) {
            const int left = (std::min)(sel_start_x, active_buf->cursor_x);
            const int right = (std::max)(sel_start_x, active_buf->cursor_x);
            const int top = (std::min)(sel_start_y, active_buf->cursor_y);
            const int bottom = (std::max)(sel_start_y, active_buf->cursor_y);
            for (int line = top; line <= bottom; ++line) {
                const std::string text = GetLine(*active_buf, line);
                if (line > top) clipboard += "\n";
                if (left < static_cast<int>(text.size())) clipboard += text.substr(left, right - left);
            }
            WriteSystemClipboard();
            selecting = false;
            message = std::to_string(clipboard.size()) + " characters copied";
            return true;
        }
        if (startY == endY) {
            clipboard = GetLine(*active_buf, startY).substr(startX, endX - startX);
        } else {
            clipboard = GetLine(*active_buf, startY).substr(startX);
            for (int line = startY + 1; line < endY; ++line) {
                clipboard += "\n" + GetLine(*active_buf, line);
            }
            clipboard += "\n" + GetLine(*active_buf, endY).substr(0, endX);
        }
        WriteSystemClipboard();
        selecting = false;
        message = std::to_string(clipboard.size()) + " characters copied";
        return true;
    }

    bool CheckReadOnly() {
        if (active_buf->read_only) {
            std::cout << "\a";
            std::cout.flush();
            message = "%IRIS-E-READONLY, Buffer is read-only";
            return true;
        }
        return false;
    }

    void WriteSystemClipboard() const {
        console.WriteClipboard(clipboard);
    }

    bool ReadSystemClipboard() {
        return console.ReadClipboard(clipboard);
    }

    void CutSelection() {
        if (CheckReadOnly()) return;
        SaveUndoSnapshot();
        int changedLine = active_buf->cursor_y;
        if (!HasTextSelection()) {
            clipboard = GetLine(*active_buf, active_buf->cursor_y);
            if (active_buf->buffer.size() > 1) {
                active_buf->buffer.erase(active_buf->buffer.begin() + active_buf->cursor_y);
                if (active_buf->cursor_y < static_cast<int>(active_buf->highlight_tokens.size())) {
                    active_buf->highlight_tokens.erase(active_buf->highlight_tokens.begin() + active_buf->cursor_y);
                    active_buf->highlight_end_states.erase(active_buf->highlight_end_states.begin() + active_buf->cursor_y);
                    active_buf->highlight_valid.erase(active_buf->highlight_valid.begin() + active_buf->cursor_y);
                }
                if (active_buf->cursor_y >= static_cast<int>(active_buf->buffer.size())) active_buf->cursor_y = static_cast<int>(active_buf->buffer.size()) - 1;
            } else {
                SetLine(*active_buf, 0, "");
            }
            active_buf->cursor_x = 0;
        } else {
            int startX, startY, endX, endY;
            GetSelectionBounds(startX, startY, endX, endY);
            changedLine = startY;
            CopySelection();

            if (rectangular_selection) {
                const int left = (std::min)(sel_start_x, active_buf->cursor_x);
                const int right = (std::max)(sel_start_x, active_buf->cursor_x);
                const int top = (std::min)(sel_start_y, active_buf->cursor_y);
                const int bottom = (std::max)(sel_start_y, active_buf->cursor_y);
                for (int line = top; line <= bottom; ++line) {
                    std::string text = GetLine(*active_buf, line);
                    if (left < static_cast<int>(text.size())) {
                        text.erase(left, right - left);
                        SetLine(*active_buf, line, std::move(text));
                    }
                }
                changedLine = top;
                active_buf->cursor_y = top;
                active_buf->cursor_x = left;
            } else if (startY == endY) {
                std::string text = GetLine(*active_buf, startY);
                text.erase(startX, endX - startX);
                SetLine(*active_buf, startY, std::move(text));
            } else {
                SetLine(*active_buf, startY, GetLine(*active_buf, startY).substr(0, startX) + GetLine(*active_buf, endY).substr(endX));
                active_buf->buffer.erase(active_buf->buffer.begin() + startY + 1, active_buf->buffer.begin() + endY + 1);
                if (startY + 1 < static_cast<int>(active_buf->highlight_tokens.size())) {
                    size_t erase_end = (std::min)(active_buf->highlight_tokens.size(), static_cast<size_t>(endY + 1));
                    active_buf->highlight_tokens.erase(active_buf->highlight_tokens.begin() + startY + 1, active_buf->highlight_tokens.begin() + erase_end);
                    active_buf->highlight_end_states.erase(active_buf->highlight_end_states.begin() + startY + 1, active_buf->highlight_end_states.begin() + erase_end);
                    active_buf->highlight_valid.erase(active_buf->highlight_valid.begin() + startY + 1, active_buf->highlight_valid.begin() + erase_end);
                }
            }
            active_buf->cursor_y = startY;
            active_buf->cursor_x = startX;
        }
        InvalidateHighlightFrom(changedLine);
        active_buf->modified = true;
        WriteSystemClipboard();
        message = std::to_string(clipboard.size()) + " characters removed";
    }

    void PasteClipboard() {
        if (CheckReadOnly()) return;
        ReadSystemClipboard();
        if (clipboard.empty()) {
            message = "%IRIS-E-NODATA, Clipboard is empty";
            return;
        }
        SaveUndoSnapshot();

        const int changedLine = active_buf->cursor_y;
        std::vector<std::string> parts;
        std::stringstream stream(clipboard);
        std::string part;
        while (std::getline(stream, part, '\n')) parts.push_back(part);
        if (!clipboard.empty() && clipboard.back() == '\n') parts.push_back("");

        std::string currentLine = GetLine(*active_buf, active_buf->cursor_y);
        const std::string suffix = currentLine.substr(active_buf->cursor_x);
        currentLine.erase(active_buf->cursor_x);
        currentLine += parts.front();

        if (parts.size() == 1) {
            currentLine += suffix;
            SetLine(*active_buf, active_buf->cursor_y, std::move(currentLine));
            active_buf->cursor_x += static_cast<int>(parts.front().size());
            InvalidateHighlightLine(changedLine);
        } else {
            SetLine(*active_buf, active_buf->cursor_y, std::move(currentLine));
            auto insertion = active_buf->buffer.begin() + active_buf->cursor_y + 1;
            for (size_t index = 1; index + 1 < parts.size(); ++index) {
                insertion = InsertLineAt(active_buf->buffer, insertion, parts[index]) + 1;
            }
            InsertLineAt(active_buf->buffer, insertion, parts.back() + suffix);
            active_buf->cursor_y += static_cast<int>(parts.size()) - 1;
            active_buf->cursor_x = static_cast<int>(parts.back().size());
            SyncHighlightStorage();
            InvalidateHighlightFrom(changedLine);
        }
        active_buf->modified = true;
        message = std::to_string(clipboard.size()) + " characters inserted";
    }

    void InsertStr(const std::string& s) {
        if (CheckReadOnly()) return;
        SaveUndoSnapshot();
        if (active_buf->cursor_y >= (int)active_buf->buffer.size()) PushLine(active_buf->buffer, "");
        std::string line = GetLine(*active_buf, active_buf->cursor_y);
        if (active_buf->cursor_x > (int)line.size()) line.append(active_buf->cursor_x - line.size(), ' ');

        if (active_buf->insert_mode) {
            line.insert(active_buf->cursor_x, s);
        } else {
            if (active_buf->cursor_x < (int)line.size()) {
                int next = Utf8Next(line, active_buf->cursor_x);
                line.erase(active_buf->cursor_x, next - active_buf->cursor_x);
            }
            line.insert(active_buf->cursor_x, s);
        }
        active_buf->cursor_x += (int)s.size();
        SetLine(*active_buf, active_buf->cursor_y, std::move(line));
        InvalidateHighlightLine(active_buf->cursor_y);
        active_buf->modified = true;
    }

    void InsertChar(char c) {
        if (auto_close_enabled) {
            std::string line = GetLine(*active_buf, active_buf->cursor_y);
            if ((c == ')' || c == ']' || c == '}' || c == '"' || c == '\'') &&
                active_buf->cursor_x < (int)line.size() && line[active_buf->cursor_x] == c) {
                active_buf->cursor_x++;
                return;
            }
            if (c == '(') { InsertStr("()"); active_buf->cursor_x--; return; }
            if (c == '[') { InsertStr("[]"); active_buf->cursor_x--; return; }
            if (c == '{') { InsertStr("{}"); active_buf->cursor_x--; return; }
            if (c == '"') { InsertStr("\"\""); active_buf->cursor_x--; return; }
            if (c == '\'') { InsertStr("''"); active_buf->cursor_x--; return; }
        }
        InsertStr(std::string(1, c));
    }

    void NewLine() {
        if (CheckReadOnly()) return;
        SaveUndoSnapshot();
        std::string line = GetLine(*active_buf, active_buf->cursor_y);
        std::string rest = "";
        if (active_buf->cursor_x < (int)line.size()) {
            rest = line.substr(active_buf->cursor_x);
            line = line.substr(0, active_buf->cursor_x);
        }
        std::string indent;
        if (auto_indent) {
            const size_t nonBlank = line.find_first_not_of(" \t");
            indent = line.substr(0, nonBlank == std::string::npos ? line.size() : nonBlank);
        }
        if (left_margin > 0 && (int)indent.size() < left_margin) indent.append(left_margin - indent.size(), ' ');
        rest = indent + rest;
        SetLine(*active_buf, active_buf->cursor_y, std::move(line));
        InsertLineAt(active_buf->buffer, active_buf->buffer.begin() + active_buf->cursor_y + 1, rest);
        active_buf->cursor_y++;
        active_buf->cursor_x = (int)indent.size();
        SyncHighlightStorage();
        InvalidateHighlightFrom(active_buf->cursor_y - 1);
        active_buf->modified = true;
    }

    void Backspace() {
        if (CheckReadOnly()) return;
        SaveUndoSnapshot();
        if (active_buf->cursor_x > 0) {
            std::string line = GetLine(*active_buf, active_buf->cursor_y);
            const int previous = Utf8Previous(line, active_buf->cursor_x);
            line.erase(previous, active_buf->cursor_x - previous);
            active_buf->cursor_x = previous;
            SetLine(*active_buf, active_buf->cursor_y, std::move(line));
            active_buf->modified = true;
            InvalidateHighlightLine(active_buf->cursor_y);
        } else if (active_buf->cursor_y > 0) {
            active_buf->cursor_x = (int)GetLine(*active_buf, active_buf->cursor_y - 1).size();
            SetLine(*active_buf, active_buf->cursor_y - 1, GetLine(*active_buf, active_buf->cursor_y - 1) + GetLine(*active_buf, active_buf->cursor_y));
            active_buf->buffer.erase(active_buf->buffer.begin() + active_buf->cursor_y);
            if (active_buf->cursor_y < static_cast<int>(active_buf->highlight_tokens.size())) {
                active_buf->highlight_tokens.erase(active_buf->highlight_tokens.begin() + active_buf->cursor_y);
                active_buf->highlight_end_states.erase(active_buf->highlight_end_states.begin() + active_buf->cursor_y);
                active_buf->highlight_valid.erase(active_buf->highlight_valid.begin() + active_buf->cursor_y);
            }
            active_buf->cursor_y--;
            active_buf->modified = true;
            InvalidateHighlightFrom(active_buf->cursor_y);
        }
    }

    void Delete() {
        if (CheckReadOnly()) return;
        SaveUndoSnapshot();
        std::string line = GetLine(*active_buf, active_buf->cursor_y);
        if (active_buf->cursor_x < (int)line.size()) {
            line.erase(active_buf->cursor_x, Utf8Next(line, active_buf->cursor_x) - active_buf->cursor_x);
            SetLine(*active_buf, active_buf->cursor_y, std::move(line));
            active_buf->modified = true;
            InvalidateHighlightLine(active_buf->cursor_y);
        } else if (active_buf->cursor_y < (int)active_buf->buffer.size() - 1) {
            line += GetLine(*active_buf, active_buf->cursor_y + 1);
            SetLine(*active_buf, active_buf->cursor_y, std::move(line));
            active_buf->buffer.erase(active_buf->buffer.begin() + active_buf->cursor_y + 1);
            if (active_buf->cursor_y + 1 < static_cast<int>(active_buf->highlight_tokens.size())) {
                active_buf->highlight_tokens.erase(active_buf->highlight_tokens.begin() + active_buf->cursor_y + 1);
                active_buf->highlight_end_states.erase(active_buf->highlight_end_states.begin() + active_buf->cursor_y + 1);
                active_buf->highlight_valid.erase(active_buf->highlight_valid.begin() + active_buf->cursor_y + 1);
            }
            active_buf->modified = true;
            InvalidateHighlightFrom(active_buf->cursor_y);
        }
    }

    // Direction-sensitive character delete: Forward removes the char under the cursor
    // (like Delete); Reverse removes the char before it (like Backspace).
    void RemoveCharacterDirectional() {
        if (active_buf->forward_dir) Delete();
        else Backspace();
    }

    // Rewraps the paragraph around the cursor to fit between left_margin and right_margin,
    // mirroring FILL command.
    void FillParagraph() {
        if (CheckReadOnly()) return;
        int start = active_buf->cursor_y;
        while (start > 0 && !Trim(GetLine(*active_buf, start - 1)).empty()) --start;
        int end = active_buf->cursor_y;
        while (end + 1 < (int)active_buf->buffer.size() && !Trim(GetLine(*active_buf, end + 1)).empty()) ++end;
        if (Trim(GetLine(*active_buf, active_buf->cursor_y)).empty()) { message = "%IRIS-W-NOTEXT, No paragraph at cursor to fill"; return; }

        SaveUndoSnapshot();
        std::string words;
        for (int line = start; line <= end; ++line) {
            if (!words.empty()) words += ' ';
            words += Trim(GetLine(*active_buf, line));
        }

        std::vector<std::string> filled;
        std::string indent(left_margin, ' ');
        std::string current = indent;
        std::stringstream stream(words);
        std::string word;
        while (stream >> word) {
            const size_t candidateLength = current.size() + (current.size() > indent.size() ? 1 : 0) + word.size();
            if (candidateLength > (size_t)right_margin && current.size() > indent.size()) {
                filled.push_back(current);
                current = indent + word;
            } else {
                if (current.size() > indent.size()) current += ' ';
                current += word;
            }
        }
        filled.push_back(current);

        active_buf->buffer.erase(active_buf->buffer.begin() + start, active_buf->buffer.begin() + end + 1);
        BufferType filledLines;
        filledLines.reserve(filled.size());
        for (auto& text : filled) PushLine(filledLines, std::move(text));
        active_buf->buffer.insert(active_buf->buffer.begin() + start, filledLines.begin(), filledLines.end());
        active_buf->cursor_y = start + (int)filled.size() - 1;
        active_buf->cursor_x = (int)GetLine(*active_buf, active_buf->cursor_y).size();
        SyncHighlightStorage();
        InvalidateHighlightFrom(start);
        active_buf->modified = true;
        message = "Filled " + std::to_string(filled.size()) + " lines";
    }

    static std::filesystem::path RecoveryDirectory() {
        const std::filesystem::path user_data = UserDataDirectory();
        if (user_data.empty()) return {};
        const std::filesystem::path dir = user_data / "CrossShell" / "iris" / "recovery";
        std::error_code error;
        std::filesystem::create_directories(dir, error);
        if (error) return {};
        return dir;
    }

    std::filesystem::path JournalPathFor(const BufferState& buffer) const {
        const std::filesystem::path directory = RecoveryDirectory();
        return directory.empty() ? std::filesystem::path{} :
            directory / (UniqueRecoveryStem(buffer) + ".jou");
    }

    std::filesystem::path PersistentUndoPathFor(const BufferState& buffer) const {
        if (buffer.filename.empty() || buffer.filename == "NONAME.TXT") return {};
        const std::filesystem::path directory = RecoveryDirectory();
        return directory.empty() ? std::filesystem::path{} :
            directory / (UniqueRecoveryStem(buffer) + ".undo");
    }

    void SavePersistentUndo(const BufferState& buffer) const {
        if (!persistent_undo_enabled || buffer.undo_history.empty()) return;
        const std::filesystem::path path = PersistentUndoPathFor(buffer);
        if (path.empty()) return;
        std::ofstream out(path, std::ios::binary);
        if (!out.is_open()) return;

        // Cap persistent undo history to the most recent 25 snapshots to avoid large I/O stalls on exit
        constexpr size_t kMaxPersistentSnapshots = 25;
        const size_t total = buffer.undo_history.size();
        const size_t start_idx = (total > kMaxPersistentSnapshots) ? (total - kMaxPersistentSnapshots) : 0;
        const size_t to_write = total - start_idx;

        out << "IRIS_UNDO_V1\n";
        out << to_write << "\n";
        for (size_t i = start_idx; i < total; ++i) {
            const auto& snap = buffer.undo_history[i];
            out << snap.cursor_x << " " << snap.cursor_y << " " << snap.buffer.size() << "\n";
            for (const auto& line_ptr : snap.buffer) {
                const std::string& line = line_ptr ? *line_ptr : "";
                out << line.size() << "\n" << line << "\n";
            }
        }
    }

    void LoadPersistentUndo(BufferState& buffer) {
        if (!persistent_undo_enabled) return;
        const std::filesystem::path path = PersistentUndoPathFor(buffer);
        if (path.empty()) return;
        std::ifstream in(path, std::ios::binary);
        if (!in.is_open()) return;

        std::string header;
        if (!std::getline(in, header) || header != "IRIS_UNDO_V1") return;

        size_t count = 0;
        if (!(in >> count) || count > 100) return;

        try {
            buffer.undo_history.clear();
            for (size_t s = 0; s < count; ++s) {
                EditSnapshot snap;
                size_t num_lines = 0;
                if (!(in >> snap.cursor_x >> snap.cursor_y >> num_lines) || num_lines > 500000) break;
                std::string dummy;
                std::getline(in, dummy);

                snap.buffer.reserve(num_lines);
                for (size_t l = 0; l < num_lines; ++l) {
                    size_t len = 0;
                    if (!(in >> len) || len > 10 * 1024 * 1024) break;
                    std::getline(in, dummy);
                    std::string line_str;
                    line_str.resize(len);
                    in.read(&line_str[0], len);
                    std::getline(in, dummy);
                    PushLine(snap.buffer, std::move(line_str));
                }
                buffer.undo_history.push_back(std::move(snap));
            }
        } catch (...) {
            buffer.undo_history.clear();
        }
    }

    void UpdateGitGutter(BufferState& b) {
        if (b.filename.empty() || b.filename == "NONAME.TXT" || b.is_large_file) return;
        if (b.git_gutter_valid && b.git_gutter_computed_version == b.buffer_version) return;

        if (b.git_head_lines.empty()) {
            if (!IrisGit::LoadHeadLines(b.filename, b.git_head_lines)) {
                b.git_gutter_valid = true;
                b.git_gutter_marks.assign(b.buffer.size(), GitGutterMark::None);
                b.git_gutter_computed_version = b.buffer_version;
                return;
            }
        }

        std::vector<std::string> cur_lines;
        cur_lines.reserve(b.buffer.size());
        for (size_t i = 0; i < b.buffer.size(); ++i) {
            cur_lines.push_back(GetLine(b, static_cast<int>(i)));
        }

        b.git_gutter_marks = IrisGit::ComputeGutterMarks(b.git_head_lines, cur_lines);
        b.git_gutter_computed_version = b.buffer_version;
        b.git_gutter_valid = true;
    }

    // Continuously flushes the active buffer's content to a journal file so it survives a
    // crash; distinct from WriteRecoveryFiles(), which only fires on abnormal termination.
    // Only the serialized text crosses to the background writer thread, never the live
    // buffer, so a slow disk/network share can't stall the interactive input loop.
    void MaybeWriteJournal() {
        if (active_buf->buffer_version == active_buf->journaled_version) return;
        const std::filesystem::path path = JournalPathFor(*active_buf);
        if (path.empty()) {
            message = "%IRIS-W-JOURNAL, per-user recovery directory is unavailable";
            needs_render = true;
            return;
        }

        std::string content;
        const char* newline = active_buf->use_crlf ? "\r\n" : "\n";
        try {
            for (size_t i = 0; i < active_buf->buffer.size(); ++i) {
                content += GetLine(*active_buf, static_cast<int>(i));
                if (i + 1 < active_buf->buffer.size() || active_buf->final_newline) {
                    content += newline;
                }
            }
        } catch (const std::bad_alloc&) {
            message = "%IRIS-W-JOURNAL, not enough memory to prepare recovery data";
            needs_render = true;
            return;
        }
        {
            std::lock_guard<std::mutex> lock(journal_writer_mutex);
            const auto result = journal_writer_results.find(path);
            if (result != journal_writer_results.end() &&
                result->second.version == active_buf->buffer_version) {
                if (result->second.succeeded) {
                    active_buf->journaled_version = result->second.version;
                    return;
                }
                message = "%IRIS-W-JOURNAL, " + result->second.error;
                needs_render = true;
                return;
            }
            const auto queued = journal_queued_versions.find(path);
            if (queued != journal_queued_versions.end() &&
                queued->second == active_buf->buffer_version) {
                return;
            }
            journal_writer_queue[path] = {
                std::move(content), active_buf->buffer_version, false
            };
            journal_queued_versions[path] = active_buf->buffer_version;
        }
        journal_writer_cv.notify_all();
    }

    void RecoverFromJournal() {
        if (CheckReadOnly()) return;
        const std::filesystem::path path = JournalPathFor(*active_buf);
        if (path.empty()) {
            message = "%IRIS-E-JOURNAL, per-user recovery directory is unavailable";
            return;
        }
        std::string contents;
        std::string error;
        const FileReadResult result = ReadFileBytes(path, contents, error);
        if (result == FileReadResult::Missing) {
            message = "%IRIS-E-NOJOURNAL, No journal file found for " + active_buf->buffer_name;
            return;
        }
        if (result == FileReadResult::Error) {
            message = "%IRIS-E-JOURNAL, " + error;
            return;
        }
        SaveUndoSnapshot();
        active_buf->buffer.clear();
        size_t start = 0;
        while (start < contents.size()) {
            const size_t end = contents.find('\n', start);
            const size_t line_end = end == std::string::npos ? contents.size() : end;
            std::string line = contents.substr(start, line_end - start);
            if (!line.empty() && line.back() == '\r') line.pop_back();
            PushLine(active_buf->buffer, std::move(line));
            if (end == std::string::npos) break;
            start = end + 1;
        }
        if (active_buf->buffer.empty()) PushLine(active_buf->buffer, "");
        active_buf->final_newline = !contents.empty() && contents.back() == '\n';
        active_buf->cursor_x = active_buf->cursor_y = 0;
        active_buf->modified = true;
        SyncHighlightStorage();
        InvalidateHighlightFrom(0);
        message = "Recovered " + std::to_string(active_buf->buffer.size()) + " lines from journal";
    }

    void ToggleLearn() {
        if (!learning) {
            learn_buffer.clear();
            learning = true;
            message = "Learn sequence started (GOLD-K or LEARN to stop)";
        } else {
            learning = false;
            learn_has_content = !learn_buffer.empty();
            message = "Learn sequence stored (" + std::to_string(learn_buffer.size()) + " keystrokes); GOLD-E or EXECUTE to replay";
        }
    }

    void ExecuteLearn() {
        if (learning) { message = "%IRIS-E-LEARNING, Stop the LEARN sequence (GOLD-K) before executing it"; return; }
        if (!learn_has_content || learn_buffer.empty()) { message = "%IRIS-E-NOLEARN, No learn sequence has been recorded"; return; }
        replaying_learn = true;
        for (const IrisKeyEvent& recorded : learn_buffer) DispatchEditKey(recorded);
        replaying_learn = false;
        message = "Executed learn sequence (" + std::to_string(learn_buffer.size()) + " keystrokes)";
    }

    void HandleMouse(const IrisMouseEvent& mouse) {
        int width, height;
        GetWindowSize(width, height);
        int text_height = height - 2;

        if (in_help_mode) {
            if (mouse.action == IrisMouseEvent::Action::WheelUp) {
                ScrollHelpBy(-3);
                return;
            }
            if (mouse.action == IrisMouseEvent::Action::WheelDown) {
                ScrollHelpBy(3);
                return;
            }
            if (mouse.action == IrisMouseEvent::Action::Press) {
                in_help_mode = false;
            }
            return;
        }

        if (mouse.action == IrisMouseEvent::Action::WheelUp) {
            ScrollBy(-3);
            return;
        }
        if (mouse.action == IrisMouseEvent::Action::WheelDown) {
            ScrollBy(3);
            return;
        }

        if (mouse.action == IrisMouseEvent::Action::Press || (mouse.action == IrisMouseEvent::Action::Move && mouse.left_button)) {
            int click_y = mouse.y;
            int click_x = mouse.x;

            if (click_y < text_height) {
                int target_y = active_buf->scroll_y + click_y;
                int target_x = active_buf->scroll_x + click_x;

                int clamped_y = (std::max)(0, (std::min)(target_y, (int)active_buf->buffer.size() - 1));
                int clamped_x = VisualToByteIndex(GetLine(*active_buf, clamped_y), target_x);

                if (mouse.action == IrisMouseEvent::Action::Press) {
                    sel_start_x = clamped_x;
                    sel_start_y = clamped_y;
                    selecting = false;
                } else {
                    selecting = true;
                }

                active_buf->cursor_y = clamped_y;
                active_buf->cursor_x = clamped_x;
                in_command_mode = false;
            } else if (click_y == height - 1) {
                in_command_mode = true;
            }
        }
    }

    void CompleteCommandPath() {
        const size_t argumentStart = command_input.find_first_of(" \t");
        if (argumentStart == std::string::npos) return;
        const std::string prefix = Trim(command_input.substr(argumentStart + 1));
        const size_t separator = prefix.find_last_of("\\/");
        const std::string directory = separator == std::string::npos ? "." : prefix.substr(0, separator + 1);
        const std::string namePrefix = separator == std::string::npos ? prefix : prefix.substr(separator + 1);
        std::error_code error;
        for (const auto& entry : std::filesystem::directory_iterator(directory.empty() ? "." : directory, error)) {
            const std::string name = entry.path().filename().string();
            if (name.rfind(namePrefix, 0) != 0) continue;
            command_input = command_input.substr(0, argumentStart + 1) + (separator == std::string::npos ? "" : prefix.substr(0, separator + 1)) + name;
            if (entry.is_directory(error)) command_input += "/";
            return;
        }
    }

    bool HandleGoldCommand(Key key, uint32_t codepoint) {
        (void)key;
        char ch = (codepoint >= 32 && codepoint <= 126) ? static_cast<char>(std::toupper(static_cast<unsigned char>(codepoint))) : '\0';
        switch (ch) {
            case 'T': ExecuteCommand("TOP"); return true;
            case 'B': ExecuteCommand("BOTTOM"); return true;
            case 'F': ExecuteCommand("FINDNEXT"); return true;
            case 'L': in_command_mode = true; command_input = "GOTO "; return true;
            case 'U': Undo(); return true;
            case 'Y': Redo(); return true;
            case 'W': SaveFile(active_buf->filename); return true;
            case 'R': CutSelection(); return true;
            case 'P': PasteClipboard(); return true;
            case 'D': RemoveCharacterDirectional(); return true;
            case 'J': FillParagraph(); return true;
            case 'K': ToggleLearn(); return true;
            case 'E': ExecuteLearn(); return true;
            case '2':
                split_view = !split_view;
                if (split_view) other_scroll_y = active_buf->scroll_y;
                rendered_valid = false;
                message = split_view ? "Split window enabled (GOLD-9/GOLD-0 scroll other window)" : "Split window disabled";
                return true;
            case '3':
                ExecuteCommand("SPLIT VERTICAL");
                return true;
            case '7':
                ExecuteCommand("SPLIT HORIZONTAL");
                return true;
            case 'M':
                AddNextOccurrenceMultiCursor();
                return true;
            case 'Q':
                ExecuteCommand("DIFF");
                return true;
            case 'S':
                StartGrepPicker("");
                return true;
            case '9':
                other_scroll_y = (std::max)(0, other_scroll_y - 10);
                message = "Other window scrolled up";
                return true;
            case '0':
                other_scroll_y = (std::min)((std::max)(0, (int)active_buf->buffer.size() - 1), other_scroll_y + 10);
                message = "Other window scrolled down";
                return true;
            case '.':
                selecting = true; sel_start_x = active_buf->cursor_x; sel_start_y = active_buf->cursor_y;
                message = "Select start marked";
                return true;
            case 'A':
                active_buf->insert_mode = !active_buf->insert_mode;
                message = active_buf->insert_mode ? "Insert mode" : "Overstrike mode";
                return true;
            case 'C':
                active_buf->forward_dir = !active_buf->forward_dir;
                message = active_buf->forward_dir ? "Forward direction" : "Reverse direction";
                return true;
            case 'O': StartFuzzyPicker(FuzzyPickerKind::Files); return true;
            case 'G': RequestLspGoto(); return true;
            case 'N': RequestLspNextDiagnostic(); return true;
            case 'H': in_help_mode = true; help_scroll_y = 0; pending_help_scroll_lines = 0; return true;
            default: {
                if (ch != '\0' && script_engine.HasGoldBinding(ch)) {
                    std::string err;
                    if (script_engine.ExecuteGoldBinding(ch, err)) {
                        return true;
                    } else {
                        message = "%IRIS-E-LUA, " + err;
                        return true;
                    }
                }
                message = "%IRIS-I-NOGOLD, No GOLD command bound to that key";
                return true;
            }
        }
    }

    void AddNextOccurrenceMultiCursor() {
        if (!active_buf) return;
        std::string query;
        if (HasTextSelection()) {
            int sX, sY, eX, eY;
            GetSelectionBounds(sX, sY, eX, eY);
            if (sY == eY) {
                std::string line = GetLine(*active_buf, sY);
                if (sX >= 0 && eX <= (int)line.size() && eX > sX) {
                    query = line.substr(sX, eX - sX);
                }
            }
        }
        if (query.empty()) {
            std::string line = GetLine(*active_buf, active_buf->cursor_y);
            int cx = active_buf->cursor_x;
            if (cx >= (int)line.size()) cx = (int)line.size() - 1;
            if (cx >= 0) {
                int left = cx;
                while (left > 0 && (std::isalnum((unsigned char)line[left - 1]) || line[left - 1] == '_')) left--;
                int right = cx;
                while (right < (int)line.size() && (std::isalnum((unsigned char)line[right]) || line[right] == '_')) right++;
                if (right > left) {
                    query = line.substr(left, right - left);
                    sel_start_x = left;
                    sel_start_y = active_buf->cursor_y;
                    active_buf->cursor_x = right;
                    selecting = true;
                    message = "Selected: " + query + " (Ctrl+D to add next)";
                    return;
                }
            }
        }
        if (query.empty()) return;

        int search_y = active_buf->cursor_y;
        int search_x = active_buf->cursor_x;
        if (!active_buf->extra_cursors.empty()) {
            search_y = active_buf->extra_cursors.back().y;
            search_x = active_buf->extra_cursors.back().x;
        }

        bool found = false;
        int found_x = 0, found_y = 0;
        for (int y = search_y; y < (int)active_buf->buffer.size(); ++y) {
            std::string line = GetLine(*active_buf, y);
            size_t pos = (y == search_y) ? line.find(query, search_x) : line.find(query);
            if (pos != std::string::npos) {
                found = true;
                found_x = static_cast<int>(pos);
                found_y = y;
                break;
            }
        }
        if (!found) {
            for (int y = 0; y <= search_y; ++y) {
                std::string line = GetLine(*active_buf, y);
                size_t pos = (y == search_y) ? line.substr(0, search_x).find(query) : line.find(query);
                if (pos != std::string::npos) {
                    found = true;
                    found_x = static_cast<int>(pos);
                    found_y = y;
                    break;
                }
            }
        }

        if (found) {
            BufferState::ExtraCursor ec;
            ec.x = found_x + static_cast<int>(query.size());
            ec.y = found_y;
            ec.sel_x = found_x;
            ec.sel_y = found_y;
            active_buf->extra_cursors.push_back(ec);
            message = "Multi-cursor: " + std::to_string(active_buf->extra_cursors.size() + 1) + " cursors";
        } else {
            message = "No more occurrences of: " + query;
        }
    }

    void DispatchEditKey(const IrisKeyEvent& ke) {
        if (learning && !replaying_learn) {
            constexpr size_t kMaxLearnKeys = 10000;
            if (learn_buffer.size() < kMaxLearnKeys) {
                learn_buffer.push_back(ke);
            }
        }

        if (ke.shift && (ke.key == Key::Up || ke.key == Key::Down || ke.key == Key::Left || ke.key == Key::Right ||
                         ke.key == Key::Home || ke.key == Key::End || ke.key == Key::PageUp || ke.key == Key::PageDown)) {
            if (!selecting) { selecting = true; sel_start_x = active_buf->cursor_x; sel_start_y = active_buf->cursor_y; }
        } else if (!ke.shift && (ke.key == Key::Up || ke.key == Key::Down || ke.key == Key::Left || ke.key == Key::Right ||
                                 ke.key == Key::Home || ke.key == Key::End || ke.key == Key::PageUp || ke.key == Key::PageDown)) {
            selecting = false;
            if (active_buf) active_buf->extra_cursors.clear();
        }

        switch (ke.key) {
            case Key::Up:    MoveCursorUp(); break;
            case Key::Down:  MoveCursorDown(); break;
            case Key::Left:  MoveCursorLeft(); break;
            case Key::Right: MoveCursorRight(); break;
            case Key::Home:  active_buf->cursor_x = 0; break;
            case Key::End:   active_buf->cursor_x = (int)GetLine(*active_buf, active_buf->cursor_y).size(); break;
            case Key::PageUp: ScrollBy(-15); break;
            case Key::PageDown: ScrollBy(15); break;
            case Key::Backspace:
                Backspace();
                if (active_buf && !active_buf->extra_cursors.empty()) {
                    for (auto& cur : active_buf->extra_cursors) {
                        if (cur.x > 0) {
                            std::string line = GetLine(*active_buf, cur.y);
                            if (cur.x <= (int)line.size()) {
                                line.erase(cur.x - 1, 1);
                                SetLine(*active_buf, cur.y, std::move(line));
                                cur.x--;
                                cur.sel_x = cur.x;
                            }
                        }
                    }
                    active_buf->modified = true;
                    ++active_buf->buffer_version;
                }
                break;
            case Key::Delete: Delete(); break;
            case Key::Return: NewLine(); break;
            case Key::Tab:   InsertChar('\t'); break;
            case Key::F3:    FindText(last_search); break;
            case Key::F4:    search_whole_word = !search_whole_word; message = search_whole_word ? "Whole-word search" : "Substring search"; break;
            default: {
                if (ke.codepoint >= 32) {
                    std::string utf8_char;
                    uint32_t codePoint = ke.codepoint;
                    if (codePoint < 0x80) {
                        utf8_char.push_back(static_cast<char>(codePoint));
                    } else if (codePoint < 0x800) {
                        utf8_char.push_back(static_cast<char>(0xC0 | (codePoint >> 6)));
                        utf8_char.push_back(static_cast<char>(0x80 | (codePoint & 0x3F)));
                    } else if (codePoint < 0x10000) {
                        utf8_char.push_back(static_cast<char>(0xE0 | (codePoint >> 12)));
                        utf8_char.push_back(static_cast<char>(0x80 | ((codePoint >> 6) & 0x3F)));
                        utf8_char.push_back(static_cast<char>(0x80 | (codePoint & 0x3F)));
                    } else if (codePoint <= 0x10FFFF) {
                        utf8_char.push_back(static_cast<char>(0xF0 | (codePoint >> 18)));
                        utf8_char.push_back(static_cast<char>(0x80 | ((codePoint >> 12) & 0x3F)));
                        utf8_char.push_back(static_cast<char>(0x80 | ((codePoint >> 6) & 0x3F)));
                        utf8_char.push_back(static_cast<char>(0x80 | (codePoint & 0x3F)));
                    }
                    InsertStr(utf8_char);
                    if (active_buf && !active_buf->extra_cursors.empty()) {
                        for (auto& cur : active_buf->extra_cursors) {
                            std::string line = GetLine(*active_buf, cur.y);
                            if (cur.x <= (int)line.size()) {
                                line.insert(cur.x, utf8_char);
                                SetLine(*active_buf, cur.y, std::move(line));
                                cur.x += static_cast<int>(utf8_char.size());
                                cur.sel_x = cur.x;
                            }
                        }
                        active_buf->modified = true;
                        ++active_buf->buffer_version;
                    }
                }
                break;
            }
        }
    }

    bool Run() {
        while (running && !console.ShutdownRequested()) {
            CheckExternalChanges();
            MaybeWriteJournal();
            if (needs_render) {
                Render();
                needs_render = false;
            }

            std::string wait_error;
            const ConsoleWaitResult wait_result = console.WaitForInput(100, wait_error);
            lsp_client.Update();
            if (wait_result == ConsoleWaitResult::ShutdownRequested) break;
            if (wait_result == ConsoleWaitResult::Timeout) continue;
            if (wait_result == ConsoleWaitResult::Error) {
                startup_error = wait_error;
                running = false;
                break;
            }

            IrisInputEvent event;
            if (!console.ReadEvent(event)) continue;

            if (in_help_mode) {
                if (event.type == IrisInputEvent::Type::Key) {
                    in_help_mode = false;
                    needs_render = true;
                } else if (event.type == IrisInputEvent::Type::Mouse) {
                    HandleMouse(event.mouse);
                    needs_render = true;
                }
                continue;
            }

            if (event.type == IrisInputEvent::Type::Mouse) {
                HandleMouse(event.mouse);
                needs_render = true;
                continue;
            }

            if (event.type != IrisInputEvent::Type::Key) continue;
            needs_render = true;

            const IrisKeyEvent& ke = event.key;

            if (in_exit_confirm) {
                if (ke.key == Key::Character) {
                    char upperCh = (char)std::toupper((unsigned char)ke.codepoint);
                    if (upperCh == 'Y') AdvanceExitConfirm(true);
                    else if (upperCh == 'N') AdvanceExitConfirm(false);
                    else if (ke.ctrl && upperCh == 'C') CancelExitConfirm();
                }
                continue;
            }

            // DO Key toggle: Ctrl+Z or ESC
            if (ke.key == Key::Escape || (ke.ctrl && (ke.codepoint == 'Z' || ke.codepoint == 'z'))) {
                if (active_buf && !active_buf->extra_cursors.empty()) {
                    active_buf->extra_cursors.clear();
                    message = "Multi-cursors cleared";
                    rendered_valid = false;
                    continue;
                }
                in_command_mode = !in_command_mode;
                command_input.clear();
                continue;
            }

            // GOLD key (F1)
            if (!in_command_mode && ke.key == Key::F1) {
                gold_armed = !gold_armed;
                if (gold_armed) message = "GOLD- (press a command key, or F1 to cancel)";
                continue;
            }
            if (gold_armed && !in_command_mode) {
                gold_armed = false;
                if (HandleGoldCommand(ke.key, ke.codepoint)) continue;
            }

            if (in_fuzzy_picker) {
                if (ke.key == Key::Escape || (ke.ctrl && (ke.codepoint == 'Z' || ke.codepoint == 'z' || ke.codepoint == 'C' || ke.codepoint == 'c'))) {
                    in_fuzzy_picker = false;
                    rendered_valid = false;
                    continue;
                }
                if (ke.key == Key::Return) {
                    in_fuzzy_picker = false;
                    if (!fuzzy_matches.empty() && fuzzy_selected_idx >= 0 && fuzzy_selected_idx < (int)fuzzy_matches.size()) {
                        std::string target = fuzzy_matches[fuzzy_selected_idx].text;
                        if (fuzzy_picker_kind == FuzzyPickerKind::Files) {
                            ExecuteCommand("OPEN " + target);
                        } else {
                            ExecuteCommand("BUFFER " + target);
                        }
                    }
                    rendered_valid = false;
                    continue;
                }
                if (ke.key == Key::Up) {
                    if (fuzzy_selected_idx > 0) fuzzy_selected_idx--;
                    rendered_valid = false;
                    continue;
                }
                if (ke.key == Key::Down) {
                    if (fuzzy_selected_idx + 1 < (int)fuzzy_matches.size()) fuzzy_selected_idx++;
                    rendered_valid = false;
                    continue;
                }
                if (ke.key == Key::Backspace) {
                    if (!fuzzy_query.empty()) {
                        fuzzy_query.pop_back();
                        UpdateFuzzyMatches();
                    }
                    rendered_valid = false;
                    continue;
                }
                if (ke.key == Key::Character && ke.codepoint >= 32 && ke.codepoint <= 126) {
                    fuzzy_query.push_back(static_cast<char>(ke.codepoint));
                    UpdateFuzzyMatches();
                    rendered_valid = false;
                    continue;
                }
                continue;
            }

            if (in_grep_picker) {
                if (ke.key == Key::Escape || (ke.ctrl && (ke.codepoint == 'Z' || ke.codepoint == 'z' || ke.codepoint == 'C' || ke.codepoint == 'c'))) {
                    in_grep_picker = false;
                    rendered_valid = false;
                    continue;
                }
                if (ke.key == Key::Return) {
                    in_grep_picker = false;
                    if (!grep_matches.empty() && grep_selected_idx >= 0 && grep_selected_idx < (int)grep_matches.size()) {
                        const auto& match = grep_matches[grep_selected_idx];
                        ExecuteCommand("OPEN " + match.file_path);
                        SetCursor(match.line_number, match.col_offset + 1);
                        message = "Jumped to " + match.file_path + ":" + std::to_string(match.line_number);
                    }
                    rendered_valid = false;
                    continue;
                }
                if (ke.key == Key::Up) {
                    if (grep_selected_idx > 0) grep_selected_idx--;
                    rendered_valid = false;
                    continue;
                }
                if (ke.key == Key::Down) {
                    if (grep_selected_idx + 1 < (int)grep_matches.size()) grep_selected_idx++;
                    rendered_valid = false;
                    continue;
                }
                if (ke.key == Key::Backspace) {
                    if (!grep_query.empty()) {
                        grep_query.pop_back();
                        UpdateGrepMatches();
                    }
                    rendered_valid = false;
                    continue;
                }
                if (ke.key == Key::Character && ke.codepoint >= 32 && ke.codepoint <= 126) {
                    grep_query.push_back(static_cast<char>(ke.codepoint));
                    UpdateGrepMatches();
                    rendered_valid = false;
                    continue;
                }
                continue;
            }

            if (in_command_mode) {
                if (ke.key == Key::Return) {
                    in_command_mode = false;
                    if (!Trim(command_input).empty()) {
                        command_history.push_back(command_input);
                        if (command_history.size() > 50) command_history.erase(command_history.begin());
                        ExecuteCommand(command_input);
                    }
                    command_input.clear();
                    command_history_index = -1;
                } else if (ke.key == Key::Backspace) {
                    if (!command_input.empty()) command_input.pop_back();
                } else if (ke.key == Key::Up && !command_history.empty()) {
                    if (command_history_index < 0) command_history_index = static_cast<int>(command_history.size()) - 1;
                    else if (command_history_index > 0) --command_history_index;
                    command_input = command_history[command_history_index];
                } else if (ke.key == Key::Down && command_history_index >= 0) {
                    if (++command_history_index >= static_cast<int>(command_history.size())) { command_history_index = -1; command_input.clear(); }
                    else command_input = command_history[command_history_index];
                } else if (ke.key == Key::Tab) {
                    const auto& commands = CanonicalCommands();
                    const size_t wordEnd = command_input.find_first_of(" \t");
                    if (wordEnd == std::string::npos) {
                        const std::string prefix = ToUpper(command_input);
                        auto match = std::find_if(commands.begin(), commands.end(), [&prefix](const std::string& command) { return command.rfind(prefix, 0) == 0; });
                        if (match != commands.end()) command_input = *match + " ";
                    } else CompleteCommandPath();
                } else if (ke.key == Key::Character && ke.codepoint >= 32 && ke.codepoint <= 126) {
                    command_input.push_back(static_cast<char>(ke.codepoint));
                }
                continue;
            }

            if (ke.ctrl) {
                char upperCh = (char)std::toupper((unsigned char)ke.codepoint);
                if (upperCh == 'A') {
                    active_buf->insert_mode = !active_buf->insert_mode;
                    message = active_buf->insert_mode ? "Insert mode" : "Overstrike mode";
                    continue;
                } else if (upperCh == 'D') {
                    AddNextOccurrenceMultiCursor();
                    continue;
                } else if (ke.shift && upperCh == 'F') {
                    StartGrepPicker("");
                    continue;
                } else if (upperCh == 'K') {
                    CutSelection();
                    continue;
                } else if (upperCh == 'U') {
                    PasteClipboard();
                    continue;
                } else if (upperCh == 'W') {
                    SaveFile(active_buf->filename);
                    continue;
                } else if (upperCh == 'P') {
                    StartFuzzyPicker(FuzzyPickerKind::Files);
                    continue;
                } else if (upperCh == 'B') {
                    StartFuzzyPicker(FuzzyPickerKind::Buffers);
                    continue;
                } else if (upperCh == 'Y') {
                    Redo();
                    continue;
                } else if (upperCh == 'F') {
                    in_command_mode = true;
                    command_input = "FIND ";
                    continue;
                } else if (ke.key == Key::Tab) {
                    IndentSelection(ke.shift);
                    continue;
                } else if (ke.key == Key::Left) {
                    MoveWordLeft();
                    continue;
                } else if (ke.key == Key::Right) {
                    MoveWordRight();
                    continue;
                } else if (ke.key == Key::Up) {
                    MoveParagraphUp();
                    continue;
                } else if (ke.key == Key::Down) {
                    MoveParagraphDown();
                    continue;
                } else if (ke.key == Key::PageUp) {
                    if (!buffers.empty()) {
                        size_t prev_idx = (active_buffer_index > 0) ? active_buffer_index - 1 : buffers.size() - 1;
                        LoadActiveBufferState(prev_idx);
                        message = "Switched to buffer: " + active_buf->buffer_name;
                    }
                    continue;
                } else if (ke.key == Key::PageDown) {
                    if (!buffers.empty()) {
                        size_t next_idx = (active_buffer_index + 1 < buffers.size()) ? active_buffer_index + 1 : 0;
                        LoadActiveBufferState(next_idx);
                        message = "Switched to buffer: " + active_buf->buffer_name;
                    }
                    continue;
                }
            }

            // Text Navigation & Editing
            DispatchEditKey(ke);
        }
        return !console.ShutdownRequested() && startup_error.empty();
    }
    bool IsReady() const noexcept { return console_ready && startup_error.empty(); }
    const std::string& Error() const noexcept { return startup_error; }
};

EditorRunStatus RunEditor(const std::vector<std::string>& files, bool read_only, std::string& error) {
    IrisEditor editor(files, read_only);
    if (!editor.IsReady()) {
        error = editor.Error();
        return EditorRunStatus::Failed;
    }
    if (editor.Run()) return EditorRunStatus::Completed;
    if (editor.Error().empty()) return EditorRunStatus::Interrupted;
    error = editor.Error();
    return EditorRunStatus::Failed;
}
