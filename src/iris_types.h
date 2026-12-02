#pragma once

#include <cstdint>

enum class Lang {
    Plain, C_Cpp, Java, Python, Swift, Kotlin, Fortran,
    Cobol, Pascal, JavaScript, Basic, PowerShell, Batch, Shell, Lua
};

enum class IrisTheme { Default, Black, Orange, Green, Red, Blue, Pink };

enum class SyntaxTokenType : uint8_t {
    Default, Keyword, Type, Function, Constant, String, Comment, Number, Directive, Operator
};

struct HighlightState {
    char commentTerminator = '\0';
    char quote = '\0';
    bool in_raw_string = false;
    char raw_quote_char = '\0';
    uint16_t scope_depth = 0;

    bool operator==(const HighlightState& other) const {
        return commentTerminator == other.commentTerminator &&
               quote == other.quote &&
               in_raw_string == other.in_raw_string &&
               raw_quote_char == other.raw_quote_char &&
               scope_depth == other.scope_depth;
    }
};

enum class Key {
    None = 0,
    Character,
    Up, Down, Left, Right,
    Home, End, PageUp, PageDown,
    Backspace, Delete, Tab, Return, Escape,
    F1, F2, F3, F4, F5, F6, F7, F8, F9, F10, F11, F12
};

struct IrisKeyEvent {
    Key key = Key::None;
    uint32_t codepoint = 0;
    bool ctrl = false;
    bool shift = false;
    bool alt = false;
};

struct IrisMouseEvent {
    enum class Action { None, Press, Release, Move, WheelUp, WheelDown };
    Action action = Action::None;
    int x = 0;
    int y = 0;
    bool left_button = false;
};

struct IrisInputEvent {
    enum class Type { None, Key, Mouse };
    Type type = Type::None;
    IrisKeyEvent key;
    IrisMouseEvent mouse;
};
