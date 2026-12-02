#pragma once

#include <string>
#include <utility>
#include <vector>

class IIrisEditorAPI {
public:
    virtual ~IIrisEditorAPI() = default;
    virtual bool ExecuteCommand(const std::string& cmd) = 0;
    virtual void SetMessage(const std::string& msg) = 0;
    virtual size_t GetLineCount() const = 0;
    virtual std::string GetLine(size_t line_1based) const = 0;
    virtual bool SetLine(size_t line_1based, const std::string& text) = 0;
    virtual bool InsertLine(size_t line_1based, const std::string& text) = 0;
    virtual bool DeleteLine(size_t line_1based) = 0;
    virtual void InsertText(const std::string& text) = 0;
    virtual std::pair<int, int> GetCursor() const = 0; // 1-based (line, col)
    virtual void SetCursor(int line_1based, int col_1based) = 0;
    virtual std::string GetBufferName() const = 0;
    virtual std::string GetFilename() const = 0;
    virtual bool GetSelection(int& s_line, int& s_col, int& e_line, int& e_col, std::string& text) const = 0;
    virtual void OpenFuzzyPicker(bool files) = 0;
    virtual bool StartLsp(const std::string& cmd, const std::string& dir, std::string& error) = 0;
    virtual void StopLsp() = 0;
    virtual bool IsLspRunning() const = 0;
    virtual void RequestLspHover() = 0;
    virtual void RequestLspGoto() = 0;
    virtual void RequestLspNextDiagnostic() = 0;
    virtual bool SetTheme(const std::string& name) = 0;
    virtual std::string GetGitBranch() const = 0;
    virtual void ProjectGrep(const std::string& query) = 0;
    virtual void FormatWithLsp() = 0;
};

class IrisScriptEngine {
public:
    IrisScriptEngine();
    ~IrisScriptEngine();

    IrisScriptEngine(const IrisScriptEngine&) = delete;
    IrisScriptEngine& operator=(const IrisScriptEngine&) = delete;

    bool Initialize(IIrisEditorAPI* api, std::string& error);
    bool RunString(const std::string& code, std::string& error);
    bool RunFile(const std::string& path, std::string& error);
    void AutoLoadInitScripts();

    bool HasCustomCommand(const std::string& name) const;
    bool ExecuteCustomCommand(const std::string& name, const std::string& args, std::string& error);

    bool HasGoldBinding(char key) const;
    bool ExecuteGoldBinding(char key, std::string& error);

    std::vector<std::string> GetCustomCommandNames() const;

private:
    struct Impl;
    Impl* impl_ = nullptr;
};
