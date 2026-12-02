#pragma once

#include "iris_types.h"

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

struct IrisColor {
    uint8_t r = 0;
    uint8_t g = 0;
    uint8_t b = 0;
    bool is_rgb = false;
    std::string fallback_ansi;

    static IrisColor FromRgb(uint8_t r, uint8_t g, uint8_t b);
    static IrisColor FromHex(const std::string& hex, const std::string& fallback = "");
    static IrisColor FromAnsi(const std::string& ansi);

    std::string ToFgAnsi() const;
    std::string ToBgAnsi() const;
};

struct ThemeColors {
    std::string name = "DEFAULT";
    IrisColor text;
    IrisColor background;
    IrisColor keyword;
    IrisColor type;
    IrisColor function;
    IrisColor constant;
    IrisColor string_token;
    IrisColor comment;
    IrisColor number;
    IrisColor directive;
    IrisColor operator_token;
    IrisColor status_bg;
    IrisColor status_fg;
    IrisColor gutter_fg;
    IrisColor selection_bg;
    IrisColor bracket_match;
    IrisColor git_add;
    IrisColor git_mod;
    IrisColor git_del;
};

class IrisThemeManager {
public:
    static void Initialize();
    static bool SetTheme(const std::string& name);
    static const ThemeColors& GetCurrentTheme();
    static std::string GetTokenAnsi(SyntaxTokenType t);
    static std::string GetStatusAnsi();
    static std::string GetGutterAnsi();
    static std::string GetSelectionAnsi();
    static std::string GetBracketMatchAnsi();
    static std::string GetGitMarkerAnsi(char marker);
    static std::vector<std::string> GetAvailableThemes();
    static bool RegisterCustomTheme(const ThemeColors& custom);
};
