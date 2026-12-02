#define _CRT_SECURE_NO_WARNINGS
#include "iris_theme.h"

#include <algorithm>
#include <cctype>
#include <cstdio>

IrisColor IrisColor::FromRgb(uint8_t r, uint8_t g, uint8_t b) {
    IrisColor c;
    c.r = r;
    c.g = g;
    c.b = b;
    c.is_rgb = true;
    return c;
}

IrisColor IrisColor::FromHex(const std::string& hex_str, const std::string& fallback) {
    IrisColor c;
    c.fallback_ansi = fallback;
    std::string s = hex_str;
    if (!s.empty() && s[0] == '#') s = s.substr(1);
    if (s.size() == 6) {
        unsigned int hex_val = 0;
        if (std::sscanf(s.c_str(), "%x", &hex_val) == 1) {
            c.r = static_cast<uint8_t>((hex_val >> 16) & 0xFF);
            c.g = static_cast<uint8_t>((hex_val >> 8) & 0xFF);
            c.b = static_cast<uint8_t>(hex_val & 0xFF);
            c.is_rgb = true;
            return c;
        }
    }
    return c;
}

IrisColor IrisColor::FromAnsi(const std::string& ansi) {
    IrisColor c;
    c.fallback_ansi = ansi;
    c.is_rgb = false;
    return c;
}

std::string IrisColor::ToFgAnsi() const {
    if (is_rgb) {
        return "\x1b[38;2;" + std::to_string(r) + ";" + std::to_string(g) + ";" + std::to_string(b) + "m";
    }
    return fallback_ansi;
}

std::string IrisColor::ToBgAnsi() const {
    if (is_rgb) {
        return "\x1b[48;2;" + std::to_string(r) + ";" + std::to_string(g) + ";" + std::to_string(b) + "m";
    }
    return fallback_ansi;
}

namespace {

std::string ToUpperStr(std::string s) {
    for (char& c : s) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    return s;
}

std::unordered_map<std::string, ThemeColors> g_themes;
std::string g_current_theme_name = "DEFAULT";
bool g_initialized = false;

ThemeColors CreateDefaultTheme() {
    ThemeColors t;
    t.name = "DEFAULT";
    t.text = IrisColor::FromAnsi("\x1b[39m");
    t.background = IrisColor::FromAnsi("\x1b[49m");
    t.keyword = IrisColor::FromAnsi("\x1b[94m");
    t.type = IrisColor::FromAnsi("\x1b[96m");
    t.function = IrisColor::FromAnsi("\x1b[92m");
    t.constant = IrisColor::FromAnsi("\x1b[33m");
    t.string_token = IrisColor::FromAnsi("\x1b[93m");
    t.comment = IrisColor::FromAnsi("\x1b[90m");
    t.number = IrisColor::FromAnsi("\x1b[95m");
    t.directive = IrisColor::FromAnsi("\x1b[35m");
    t.operator_token = IrisColor::FromAnsi("\x1b[37m");
    t.status_bg = IrisColor::FromAnsi("\x1b[7m");
    t.status_fg = IrisColor::FromAnsi("\x1b[7m");
    t.gutter_fg = IrisColor::FromAnsi("\x1b[90m");
    t.selection_bg = IrisColor::FromAnsi("\x1b[7m");
    t.bracket_match = IrisColor::FromAnsi("\x1b[1;96;7m");
    t.git_add = IrisColor::FromAnsi("\x1b[92m");
    t.git_mod = IrisColor::FromAnsi("\x1b[93m");
    t.git_del = IrisColor::FromAnsi("\x1b[91m");
    return t;
}

ThemeColors CreateOneDarkTheme() {
    ThemeColors t;
    t.name = "ONEDARK";
    t.text = IrisColor::FromHex("#abb2bf", "\x1b[39m");
    t.background = IrisColor::FromHex("#282c34", "\x1b[40m");
    t.keyword = IrisColor::FromHex("#c678dd", "\x1b[95m");
    t.type = IrisColor::FromHex("#e5c07b", "\x1b[93m");
    t.function = IrisColor::FromHex("#61afef", "\x1b[94m");
    t.constant = IrisColor::FromHex("#d19a66", "\x1b[33m");
    t.string_token = IrisColor::FromHex("#98c379", "\x1b[92m");
    t.comment = IrisColor::FromHex("#5c6370", "\x1b[90m");
    t.number = IrisColor::FromHex("#d19a66", "\x1b[33m");
    t.directive = IrisColor::FromHex("#e06c75", "\x1b[91m");
    t.operator_token = IrisColor::FromHex("#56b6c2", "\x1b[96m");
    t.status_bg = IrisColor::FromHex("#21252b", "\x1b[48;5;236m");
    t.status_fg = IrisColor::FromHex("#9da5b4", "\x1b[97m");
    t.gutter_fg = IrisColor::FromHex("#4b5263", "\x1b[90m");
    t.selection_bg = IrisColor::FromHex("#3e4451", "\x1b[48;5;238m");
    t.bracket_match = IrisColor::FromHex("#528bff", "\x1b[1;94;7m");
    t.git_add = IrisColor::FromHex("#98c379", "\x1b[92m");
    t.git_mod = IrisColor::FromHex("#e5c07b", "\x1b[93m");
    t.git_del = IrisColor::FromHex("#e06c75", "\x1b[91m");
    return t;
}

ThemeColors CreateMonokaiTheme() {
    ThemeColors t;
    t.name = "MONOKAI";
    t.text = IrisColor::FromHex("#f8f8f2", "\x1b[97m");
    t.background = IrisColor::FromHex("#272822", "\x1b[40m");
    t.keyword = IrisColor::FromHex("#f92672", "\x1b[91m");
    t.type = IrisColor::FromHex("#66d9ef", "\x1b[96m");
    t.function = IrisColor::FromHex("#a6e22e", "\x1b[92m");
    t.constant = IrisColor::FromHex("#ae81ff", "\x1b[95m");
    t.string_token = IrisColor::FromHex("#e6db74", "\x1b[93m");
    t.comment = IrisColor::FromHex("#75715e", "\x1b[90m");
    t.number = IrisColor::FromHex("#ae81ff", "\x1b[95m");
    t.directive = IrisColor::FromHex("#f92672", "\x1b[91m");
    t.operator_token = IrisColor::FromHex("#f92672", "\x1b[91m");
    t.status_bg = IrisColor::FromHex("#1e1f1c", "\x1b[48;5;235m");
    t.status_fg = IrisColor::FromHex("#f8f8f2", "\x1b[97m");
    t.gutter_fg = IrisColor::FromHex("#75715e", "\x1b[90m");
    t.selection_bg = IrisColor::FromHex("#49483e", "\x1b[48;5;239m");
    t.bracket_match = IrisColor::FromHex("#fd971f", "\x1b[1;93;7m");
    t.git_add = IrisColor::FromHex("#a6e22e", "\x1b[92m");
    t.git_mod = IrisColor::FromHex("#fd971f", "\x1b[93m");
    t.git_del = IrisColor::FromHex("#f92672", "\x1b[91m");
    return t;
}

ThemeColors CreateDraculaTheme() {
    ThemeColors t;
    t.name = "DRACULA";
    t.text = IrisColor::FromHex("#f8f8f2", "\x1b[97m");
    t.background = IrisColor::FromHex("#282a36", "\x1b[40m");
    t.keyword = IrisColor::FromHex("#ff79c6", "\x1b[95m");
    t.type = IrisColor::FromHex("#8be9fd", "\x1b[96m");
    t.function = IrisColor::FromHex("#50fa7b", "\x1b[92m");
    t.constant = IrisColor::FromHex("#bd93f9", "\x1b[95m");
    t.string_token = IrisColor::FromHex("#f1fa8c", "\x1b[93m");
    t.comment = IrisColor::FromHex("#6272a4", "\x1b[90m");
    t.number = IrisColor::FromHex("#bd93f9", "\x1b[95m");
    t.directive = IrisColor::FromHex("#ff79c6", "\x1b[95m");
    t.operator_token = IrisColor::FromHex("#ff79c6", "\x1b[95m");
    t.status_bg = IrisColor::FromHex("#191a21", "\x1b[48;5;234m");
    t.status_fg = IrisColor::FromHex("#f8f8f2", "\x1b[97m");
    t.gutter_fg = IrisColor::FromHex("#6272a4", "\x1b[90m");
    t.selection_bg = IrisColor::FromHex("#44475a", "\x1b[48;5;238m");
    t.bracket_match = IrisColor::FromHex("#ffb86c", "\x1b[1;93;7m");
    t.git_add = IrisColor::FromHex("#50fa7b", "\x1b[92m");
    t.git_mod = IrisColor::FromHex("#ffb86c", "\x1b[93m");
    t.git_del = IrisColor::FromHex("#ff5555", "\x1b[91m");
    return t;
}

ThemeColors CreateNordTheme() {
    ThemeColors t;
    t.name = "NORD";
    t.text = IrisColor::FromHex("#d8dee9", "\x1b[97m");
    t.background = IrisColor::FromHex("#2e3440", "\x1b[40m");
    t.keyword = IrisColor::FromHex("#81a1c1", "\x1b[94m");
    t.type = IrisColor::FromHex("#8fbcbb", "\x1b[96m");
    t.function = IrisColor::FromHex("#88c0d0", "\x1b[96m");
    t.constant = IrisColor::FromHex("#d08770", "\x1b[33m");
    t.string_token = IrisColor::FromHex("#a3be8c", "\x1b[92m");
    t.comment = IrisColor::FromHex("#4c566a", "\x1b[90m");
    t.number = IrisColor::FromHex("#b48ead", "\x1b[95m");
    t.directive = IrisColor::FromHex("#5e81ac", "\x1b[34m");
    t.operator_token = IrisColor::FromHex("#81a1c1", "\x1b[94m");
    t.status_bg = IrisColor::FromHex("#2e3440", "\x1b[48;5;236m");
    t.status_fg = IrisColor::FromHex("#eceff4", "\x1b[97m");
    t.gutter_fg = IrisColor::FromHex("#4c566a", "\x1b[90m");
    t.selection_bg = IrisColor::FromHex("#434c5e", "\x1b[48;5;238m");
    t.bracket_match = IrisColor::FromHex("#88c0d0", "\x1b[1;96;7m");
    t.git_add = IrisColor::FromHex("#a3be8c", "\x1b[92m");
    t.git_mod = IrisColor::FromHex("#ebcb8b", "\x1b[93m");
    t.git_del = IrisColor::FromHex("#bf616a", "\x1b[91m");
    return t;
}

ThemeColors CreateSolarizedTheme() {
    ThemeColors t;
    t.name = "SOLARIZED";
    t.text = IrisColor::FromHex("#839496", "\x1b[37m");
    t.background = IrisColor::FromHex("#002b36", "\x1b[40m");
    t.keyword = IrisColor::FromHex("#859900", "\x1b[92m");
    t.type = IrisColor::FromHex("#b58900", "\x1b[93m");
    t.function = IrisColor::FromHex("#268bd2", "\x1b[94m");
    t.constant = IrisColor::FromHex("#cb4b16", "\x1b[31m");
    t.string_token = IrisColor::FromHex("#2aa198", "\x1b[96m");
    t.comment = IrisColor::FromHex("#586e75", "\x1b[90m");
    t.number = IrisColor::FromHex("#d33682", "\x1b[95m");
    t.directive = IrisColor::FromHex("#6c71c4", "\x1b[35m");
    t.operator_token = IrisColor::FromHex("#859900", "\x1b[92m");
    t.status_bg = IrisColor::FromHex("#073642", "\x1b[48;5;235m");
    t.status_fg = IrisColor::FromHex("#93a1a1", "\x1b[97m");
    t.gutter_fg = IrisColor::FromHex("#586e75", "\x1b[90m");
    t.selection_bg = IrisColor::FromHex("#073642", "\x1b[48;5;235m");
    t.bracket_match = IrisColor::FromHex("#b58900", "\x1b[1;93;7m");
    t.git_add = IrisColor::FromHex("#859900", "\x1b[92m");
    t.git_mod = IrisColor::FromHex("#b58900", "\x1b[93m");
    t.git_del = IrisColor::FromHex("#dc322f", "\x1b[91m");
    return t;
}

ThemeColors CreateGruvboxTheme() {
    ThemeColors t;
    t.name = "GRUVBOX";
    t.text = IrisColor::FromHex("#ebdbb2", "\x1b[97m");
    t.background = IrisColor::FromHex("#282828", "\x1b[40m");
    t.keyword = IrisColor::FromHex("#fb4934", "\x1b[91m");
    t.type = IrisColor::FromHex("#fabd2f", "\x1b[93m");
    t.function = IrisColor::FromHex("#b8bb26", "\x1b[92m");
    t.constant = IrisColor::FromHex("#d3869b", "\x1b[95m");
    t.string_token = IrisColor::FromHex("#b8bb26", "\x1b[92m");
    t.comment = IrisColor::FromHex("#928374", "\x1b[90m");
    t.number = IrisColor::FromHex("#d3869b", "\x1b[95m");
    t.directive = IrisColor::FromHex("#8ec07c", "\x1b[96m");
    t.operator_token = IrisColor::FromHex("#fe8019", "\x1b[33m");
    t.status_bg = IrisColor::FromHex("#1d2021", "\x1b[48;5;234m");
    t.status_fg = IrisColor::FromHex("#ebdbb2", "\x1b[97m");
    t.gutter_fg = IrisColor::FromHex("#928374", "\x1b[90m");
    t.selection_bg = IrisColor::FromHex("#3c3836", "\x1b[48;5;237m");
    t.bracket_match = IrisColor::FromHex("#fabd2f", "\x1b[1;93;7m");
    t.git_add = IrisColor::FromHex("#b8bb26", "\x1b[92m");
    t.git_mod = IrisColor::FromHex("#fabd2f", "\x1b[93m");
    t.git_del = IrisColor::FromHex("#fb4934", "\x1b[91m");
    return t;
}

ThemeColors CreateClassicTheme(const std::string& name, const std::string& status_ansi) {
    ThemeColors t = CreateDefaultTheme();
    t.name = name;
    t.status_bg = IrisColor::FromAnsi(status_ansi);
    t.status_fg = IrisColor::FromAnsi(status_ansi);
    return t;
}

} // namespace

void IrisThemeManager::Initialize() {
    if (g_initialized) return;
    g_themes.clear();
    g_themes["DEFAULT"] = CreateDefaultTheme();
    g_themes["ONEDARK"] = CreateOneDarkTheme();
    g_themes["MONOKAI"] = CreateMonokaiTheme();
    g_themes["DRACULA"] = CreateDraculaTheme();
    g_themes["NORD"] = CreateNordTheme();
    g_themes["SOLARIZED"] = CreateSolarizedTheme();
    g_themes["GRUVBOX"] = CreateGruvboxTheme();

    g_themes["BLACK"] = CreateClassicTheme("BLACK", "\x1b[97;40m");
    g_themes["ORANGE"] = CreateClassicTheme("ORANGE", "\x1b[30;48;5;208m");
    g_themes["GREEN"] = CreateClassicTheme("GREEN", "\x1b[30;42m");
    g_themes["RED"] = CreateClassicTheme("RED", "\x1b[97;41m");
    g_themes["BLUE"] = CreateClassicTheme("BLUE", "\x1b[97;44m");
    g_themes["PINK"] = CreateClassicTheme("PINK", "\x1b[30;48;5;213m");

    g_initialized = true;
}

bool IrisThemeManager::SetTheme(const std::string& name) {
    Initialize();
    std::string key = ToUpperStr(name);
    auto it = g_themes.find(key);
    if (it != g_themes.end()) {
        g_current_theme_name = key;
        return true;
    }
    return false;
}

const ThemeColors& IrisThemeManager::GetCurrentTheme() {
    Initialize();
    auto it = g_themes.find(g_current_theme_name);
    if (it != g_themes.end()) {
        return it->second;
    }
    return g_themes["DEFAULT"];
}

std::string IrisThemeManager::GetTokenAnsi(SyntaxTokenType t) {
    const auto& th = GetCurrentTheme();
    switch (t) {
        case SyntaxTokenType::Keyword:   return th.keyword.ToFgAnsi();
        case SyntaxTokenType::Type:      return th.type.ToFgAnsi();
        case SyntaxTokenType::Function:  return th.function.ToFgAnsi();
        case SyntaxTokenType::Constant:  return th.constant.ToFgAnsi();
        case SyntaxTokenType::String:    return th.string_token.ToFgAnsi();
        case SyntaxTokenType::Comment:   return th.comment.ToFgAnsi();
        case SyntaxTokenType::Number:    return th.number.ToFgAnsi();
        case SyntaxTokenType::Directive: return th.directive.ToFgAnsi();
        case SyntaxTokenType::Operator:  return th.operator_token.ToFgAnsi();
        default:                         return th.text.ToFgAnsi();
    }
}

std::string IrisThemeManager::GetStatusAnsi() {
    const auto& th = GetCurrentTheme();
    if (th.status_bg.is_rgb) {
        return th.status_bg.ToBgAnsi() + th.status_fg.ToFgAnsi();
    }
    return th.status_bg.fallback_ansi;
}

std::string IrisThemeManager::GetGutterAnsi() {
    const auto& th = GetCurrentTheme();
    return th.gutter_fg.ToFgAnsi();
}

std::string IrisThemeManager::GetSelectionAnsi() {
    const auto& th = GetCurrentTheme();
    if (th.selection_bg.is_rgb) {
        return th.selection_bg.ToBgAnsi();
    }
    return th.selection_bg.fallback_ansi;
}

std::string IrisThemeManager::GetBracketMatchAnsi() {
    const auto& th = GetCurrentTheme();
    return th.bracket_match.is_rgb ? th.bracket_match.ToFgAnsi() : th.bracket_match.fallback_ansi;
}

std::string IrisThemeManager::GetGitMarkerAnsi(char marker) {
    const auto& th = GetCurrentTheme();
    if (marker == '+') return th.git_add.ToFgAnsi();
    if (marker == '~') return th.git_mod.ToFgAnsi();
    if (marker == '_') return th.git_del.ToFgAnsi();
    return th.gutter_fg.ToFgAnsi();
}

std::vector<std::string> IrisThemeManager::GetAvailableThemes() {
    Initialize();
    std::vector<std::string> list;
    for (const auto& kv : g_themes) {
        list.push_back(kv.first);
    }
    std::sort(list.begin(), list.end());
    return list;
}

bool IrisThemeManager::RegisterCustomTheme(const ThemeColors& custom) {
    Initialize();
    std::string key = ToUpperStr(custom.name);
    g_themes[key] = custom;
    return true;
}
