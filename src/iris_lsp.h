#pragma once

#include <cstdint>
#include <cstddef>
#include <functional>
#include <memory>
#include <string>
#include <vector>

enum class LspDiagnosticSeverity {
    Error = 1,
    Warning = 2,
    Information = 3,
    Hint = 4
};

enum class LspPositionEncoding {
    Utf8,
    Utf16,
    Utf32
};

bool LspCharacterToByteOffset(
    const std::string& line, int character, LspPositionEncoding encoding,
    std::size_t& byte_offset);

struct LspDiagnostic {
    int line = 0;       // 1-based
    int col = 0;        // 1-based
    int end_line = 0;   // 1-based
    int end_col = 0;    // 1-based
    LspDiagnosticSeverity severity = LspDiagnosticSeverity::Error;
    std::string message;
    std::string source;
};

struct LspLocation {
    std::string uri;
    std::string file_path;
    int line = 1;       // 1-based
    int col = 1;        // 1-based
};

struct LspCompletionItem {
    std::string label;
    std::string detail;
    std::string documentation;
    int kind = 0;
};

struct LspTextEdit {
    bool valid = true;
    int start_line = 1; // 1-based
    int start_col = 1;  // 1-based
    int end_line = 1;   // 1-based
    int end_col = 1;    // 1-based
    std::string new_text;
};

class IrisLspClient {
public:
    IrisLspClient();
    ~IrisLspClient();

    IrisLspClient(const IrisLspClient&) = delete;
    IrisLspClient& operator=(const IrisLspClient&) = delete;

    bool Start(const std::string& server_cmd, const std::string& workspace_dir, std::string& error);
    void Stop();
    bool IsRunning() const;
    std::string GetServerCommand() const;
    LspPositionEncoding GetPositionEncoding() const;

    void NotifyDidOpen(const std::string& file_path, const std::string& language, const std::string& content);
    void NotifyDidChange(const std::string& file_path, const std::string& content);
    void NotifyDidClose(const std::string& file_path);

    bool RequestHover(const std::string& file_path, int line_1based, int col_1based,
                      std::function<void(const std::string& hover_text)> callback);

    bool RequestDefinition(const std::string& file_path, int line_1based, int col_1based,
                           std::function<void(const std::vector<LspLocation>& locations)> callback);

    bool RequestCompletion(const std::string& file_path, int line_1based, int col_1based,
                           std::function<void(const std::vector<LspCompletionItem>& items)> callback);

    bool RequestFormatting(const std::string& file_path, int tab_size, bool insert_spaces,
                           std::function<void(const std::vector<LspTextEdit>& edits)> callback);

    // Diagnostics published by the server
    std::vector<LspDiagnostic> GetDiagnostics(const std::string& file_path) const;
    bool GetNextDiagnostic(const std::string& file_path, int current_line, LspDiagnostic& out_diag) const;

    // Pump pending callbacks in the main thread
    void Update();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
