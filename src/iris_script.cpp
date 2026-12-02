#define _CRT_SECURE_NO_WARNINGS
#include "iris_script.h"
#include "iris_theme.h"

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <sstream>
#include <unordered_map>
#include <vector>

extern "C" {
#include "lua/lua.h"
#include "lua/lauxlib.h"
#include "lua/lualib.h"
}

struct GoldBinding {
    int lua_ref = LUA_NOREF;
    std::string command;
};

struct IrisScriptEngine::Impl {
    lua_State* L = nullptr;
    IIrisEditorAPI* api = nullptr;
    std::unordered_map<std::string, int> custom_commands; // uppercase name -> registry ref
    std::unordered_map<char, GoldBinding> gold_bindings;  // uppercase char -> GoldBinding

    ~Impl() {
        Cleanup();
    }

    void Cleanup() {
        if (L) {
            for (auto& kv : custom_commands) {
                if (kv.second != LUA_NOREF) {
                    luaL_unref(L, LUA_REGISTRYINDEX, kv.second);
                }
            }
            custom_commands.clear();

            for (auto& kv : gold_bindings) {
                if (kv.second.lua_ref != LUA_NOREF) {
                    luaL_unref(L, LUA_REGISTRYINDEX, kv.second.lua_ref);
                }
            }
            gold_bindings.clear();

            lua_close(L);
            L = nullptr;
        }
        api = nullptr;
    }

    static Impl* GetImpl(lua_State* L) {
        lua_pushstring(L, "__iris_engine");
        lua_rawget(L, LUA_REGISTRYINDEX);
        auto* impl = static_cast<Impl*>(lua_touserdata(L, -1));
        lua_pop(L, 1);
        return impl;
    }

    // Lua C API callbacks
    static int l_execute(lua_State* L) {
        Impl* impl = GetImpl(L);
        if (!impl || !impl->api) return luaL_error(L, "Iris API not available");
        const char* cmd = luaL_checkstring(L, 1);
        bool result = impl->api->ExecuteCommand(cmd);
        lua_pushboolean(L, result ? 1 : 0);
        return 1;
    }

    static int l_set_message(lua_State* L) {
        Impl* impl = GetImpl(L);
        if (!impl || !impl->api) return luaL_error(L, "Iris API not available");
        const char* msg = luaL_checkstring(L, 1);
        impl->api->SetMessage(msg);
        return 0;
    }

    static int l_get_line_count(lua_State* L) {
        Impl* impl = GetImpl(L);
        if (!impl || !impl->api) return luaL_error(L, "Iris API not available");
        lua_pushinteger(L, static_cast<lua_Integer>(impl->api->GetLineCount()));
        return 1;
    }

    static int l_get_line(lua_State* L) {
        Impl* impl = GetImpl(L);
        if (!impl || !impl->api) return luaL_error(L, "Iris API not available");
        lua_Integer line = luaL_checkinteger(L, 1);
        if (line <= 0) {
            lua_pushnil(L);
            return 1;
        }
        std::string text = impl->api->GetLine(static_cast<size_t>(line));
        lua_pushlstring(L, text.data(), text.size());
        return 1;
    }

    static int l_set_line(lua_State* L) {
        Impl* impl = GetImpl(L);
        if (!impl || !impl->api) return luaL_error(L, "Iris API not available");
        lua_Integer line = luaL_checkinteger(L, 1);
        const char* text = luaL_checkstring(L, 2);
        if (line <= 0) {
            lua_pushboolean(L, 0);
            return 1;
        }
        bool res = impl->api->SetLine(static_cast<size_t>(line), text);
        lua_pushboolean(L, res ? 1 : 0);
        return 1;
    }

    static int l_insert_line(lua_State* L) {
        Impl* impl = GetImpl(L);
        if (!impl || !impl->api) return luaL_error(L, "Iris API not available");
        lua_Integer line = luaL_checkinteger(L, 1);
        const char* text = luaL_optstring(L, 2, "");
        if (line <= 0) {
            lua_pushboolean(L, 0);
            return 1;
        }
        bool res = impl->api->InsertLine(static_cast<size_t>(line), text);
        lua_pushboolean(L, res ? 1 : 0);
        return 1;
    }

    static int l_delete_line(lua_State* L) {
        Impl* impl = GetImpl(L);
        if (!impl || !impl->api) return luaL_error(L, "Iris API not available");
        lua_Integer line = luaL_checkinteger(L, 1);
        if (line <= 0) {
            lua_pushboolean(L, 0);
            return 1;
        }
        bool res = impl->api->DeleteLine(static_cast<size_t>(line));
        lua_pushboolean(L, res ? 1 : 0);
        return 1;
    }

    static int l_insert_text(lua_State* L) {
        Impl* impl = GetImpl(L);
        if (!impl || !impl->api) return luaL_error(L, "Iris API not available");
        const char* text = luaL_checkstring(L, 1);
        impl->api->InsertText(text);
        return 0;
    }

    static int l_get_cursor(lua_State* L) {
        Impl* impl = GetImpl(L);
        if (!impl || !impl->api) return luaL_error(L, "Iris API not available");
        auto [line, col] = impl->api->GetCursor();
        lua_pushinteger(L, line);
        lua_pushinteger(L, col);
        return 2;
    }

    static int l_set_cursor(lua_State* L) {
        Impl* impl = GetImpl(L);
        if (!impl || !impl->api) return luaL_error(L, "Iris API not available");
        lua_Integer line = luaL_checkinteger(L, 1);
        lua_Integer col = luaL_checkinteger(L, 2);
        impl->api->SetCursor(static_cast<int>(line), static_cast<int>(col));
        return 0;
    }

    static int l_get_buffer_name(lua_State* L) {
        Impl* impl = GetImpl(L);
        if (!impl || !impl->api) return luaL_error(L, "Iris API not available");
        std::string name = impl->api->GetBufferName();
        lua_pushstring(L, name.c_str());
        return 1;
    }

    static int l_get_filename(lua_State* L) {
        Impl* impl = GetImpl(L);
        if (!impl || !impl->api) return luaL_error(L, "Iris API not available");
        std::string fname = impl->api->GetFilename();
        lua_pushstring(L, fname.c_str());
        return 1;
    }

    static int l_get_selection(lua_State* L) {
        Impl* impl = GetImpl(L);
        if (!impl || !impl->api) return luaL_error(L, "Iris API not available");
        int s_line = 0, s_col = 0, e_line = 0, e_col = 0;
        std::string text;
        if (impl->api->GetSelection(s_line, s_col, e_line, e_col, text)) {
            lua_pushlstring(L, text.data(), text.size());
            lua_pushinteger(L, s_line);
            lua_pushinteger(L, s_col);
            lua_pushinteger(L, e_line);
            lua_pushinteger(L, e_col);
            return 5;
        }
        lua_pushnil(L);
        return 1;
    }

    static int l_register_command(lua_State* L) {
        Impl* impl = GetImpl(L);
        if (!impl) return luaL_error(L, "Iris engine not available");
        const char* name = luaL_checkstring(L, 1);
        luaL_checktype(L, 2, LUA_TFUNCTION);

        std::string uname = name;
        std::transform(uname.begin(), uname.end(), uname.begin(), [](unsigned char c) {
            return static_cast<char>(std::toupper(c));
        });

        // Unref existing command if present
        auto it = impl->custom_commands.find(uname);
        if (it != impl->custom_commands.end() && it->second != LUA_NOREF) {
            luaL_unref(L, LUA_REGISTRYINDEX, it->second);
        }

        lua_pushvalue(L, 2);
        int ref = luaL_ref(L, LUA_REGISTRYINDEX);
        impl->custom_commands[uname] = ref;
        return 0;
    }

    static int l_bind_gold(lua_State* L) {
        Impl* impl = GetImpl(L);
        if (!impl) return luaL_error(L, "Iris engine not available");
        const char* key_str = luaL_checkstring(L, 1);
        if (!key_str || key_str[0] == '\0') {
            return luaL_error(L, "Invalid key for bind_gold");
        }
        char key = static_cast<char>(std::toupper(static_cast<unsigned char>(key_str[0])));

        GoldBinding binding;
        if (lua_isfunction(L, 2)) {
            lua_pushvalue(L, 2);
            binding.lua_ref = luaL_ref(L, LUA_REGISTRYINDEX);
        } else if (lua_isstring(L, 2)) {
            binding.command = lua_tostring(L, 2);
        } else {
            return luaL_error(L, "bind_gold expects a function or command string as second argument");
        }

        auto it = impl->gold_bindings.find(key);
        if (it != impl->gold_bindings.end() && it->second.lua_ref != LUA_NOREF) {
            luaL_unref(L, LUA_REGISTRYINDEX, it->second.lua_ref);
        }

        impl->gold_bindings[key] = binding;
        return 0;
    }

    static int l_print(lua_State* L) {
        Impl* impl = GetImpl(L);
        int n = lua_gettop(L);
        std::string out;
        for (int i = 1; i <= n; ++i) {
            if (i > 1) out += "\t";
            if (lua_isstring(L, i)) {
                out += lua_tostring(L, i);
            } else if (lua_isboolean(L, i)) {
                out += lua_toboolean(L, i) ? "true" : "false";
            } else if (lua_isnil(L, i)) {
                out += "nil";
            } else {
                out += lua_typename(L, lua_type(L, i));
            }
        }
        if (impl && impl->api) {
            impl->api->SetMessage(out);
        }
        return 0;
    }

    static int l_fuzzy_files(lua_State* L) {
        Impl* impl = GetImpl(L);
        if (impl && impl->api) {
            impl->api->OpenFuzzyPicker(true);
        }
        return 0;
    }

    static int l_fuzzy_buffers(lua_State* L) {
        Impl* impl = GetImpl(L);
        if (impl && impl->api) {
            impl->api->OpenFuzzyPicker(false);
        }
        return 0;
    }

    static int l_lsp_start(lua_State* L) {
        Impl* impl = GetImpl(L);
        if (!impl || !impl->api) return luaL_error(L, "Iris API not available");
        const char* cmd = luaL_checkstring(L, 1);
        const char* dir = luaL_optstring(L, 2, "");
        std::string err;
        bool ok = impl->api->StartLsp(cmd, dir, err);
        lua_pushboolean(L, ok ? 1 : 0);
        if (!ok) {
            lua_pushstring(L, err.c_str());
            return 2;
        }
        return 1;
    }

    static int l_lsp_stop(lua_State* L) {
        Impl* impl = GetImpl(L);
        if (impl && impl->api) {
            impl->api->StopLsp();
        }
        return 0;
    }

    static int l_lsp_is_running(lua_State* L) {
        Impl* impl = GetImpl(L);
        bool running = (impl && impl->api) ? impl->api->IsLspRunning() : false;
        lua_pushboolean(L, running ? 1 : 0);
        return 1;
    }

    static int l_lsp_hover(lua_State* L) {
        Impl* impl = GetImpl(L);
        if (impl && impl->api) {
            impl->api->RequestLspHover();
        }
        return 0;
    }

    static int l_lsp_goto(lua_State* L) {
        Impl* impl = GetImpl(L);
        if (impl && impl->api) {
            impl->api->RequestLspGoto();
        }
        return 0;
    }

    static int l_lsp_next_diagnostic(lua_State* L) {
        Impl* impl = GetImpl(L);
        if (impl && impl->api) {
            impl->api->RequestLspNextDiagnostic();
        }
        return 0;
    }

    static int l_set_theme(lua_State* L) {
        Impl* impl = GetImpl(L);
        if (!impl || !impl->api) return 0;
        if (lua_isstring(L, 1)) {
            const char* name = lua_tostring(L, 1);
            bool ok = impl->api->SetTheme(name ? name : "DEFAULT");
            lua_pushboolean(L, ok);
            return 1;
        } else if (lua_istable(L, 1)) {
            ThemeColors tc;
            lua_getfield(L, 1, "name");
            tc.name = lua_isstring(L, -1) ? lua_tostring(L, -1) : "CUSTOM";
            lua_pop(L, 1);

            auto get_hex = [&](const char* field, IrisColor fallback) -> IrisColor {
                lua_getfield(L, 1, field);
                IrisColor res = fallback;
                if (lua_isstring(L, -1)) {
                    res = IrisColor::FromHex(lua_tostring(L, -1), fallback.fallback_ansi);
                }
                lua_pop(L, 1);
                return res;
            };

            ThemeColors def = IrisThemeManager::GetCurrentTheme();
            tc.text = get_hex("text", def.text);
            tc.background = get_hex("background", def.background);
            tc.keyword = get_hex("keyword", def.keyword);
            tc.type = get_hex("type", def.type);
            tc.function = get_hex("function", def.function);
            tc.constant = get_hex("constant", def.constant);
            tc.string_token = get_hex("string", def.string_token);
            tc.comment = get_hex("comment", def.comment);
            tc.number = get_hex("number", def.number);
            tc.directive = get_hex("directive", def.directive);
            tc.operator_token = get_hex("operator", def.operator_token);
            tc.status_bg = get_hex("status_bg", def.status_bg);
            tc.status_fg = get_hex("status_fg", def.status_fg);
            tc.gutter_fg = get_hex("gutter_fg", def.gutter_fg);
            tc.selection_bg = get_hex("selection_bg", def.selection_bg);
            tc.bracket_match = get_hex("bracket_match", def.bracket_match);
            tc.git_add = get_hex("git_add", def.git_add);
            tc.git_mod = get_hex("git_mod", def.git_mod);
            tc.git_del = get_hex("git_del", def.git_del);

            IrisThemeManager::RegisterCustomTheme(tc);
            bool ok = impl->api->SetTheme(tc.name);
            lua_pushboolean(L, ok);
            return 1;
        }
        lua_pushboolean(L, false);
        return 1;
    }

    static int l_git_branch(lua_State* L) {
        Impl* impl = GetImpl(L);
        if (!impl || !impl->api) {
            lua_pushstring(L, "");
            return 1;
        }
        std::string b = impl->api->GetGitBranch();
        lua_pushstring(L, b.c_str());
        return 1;
    }

    static int l_grep(lua_State* L) {
        Impl* impl = GetImpl(L);
        const char* q = lua_tostring(L, 1);
        if (impl && impl->api && q) {
            impl->api->ProjectGrep(q);
        }
        return 0;
    }

    static int l_lsp_format(lua_State* L) {
        Impl* impl = GetImpl(L);
        if (impl && impl->api) {
            impl->api->FormatWithLsp();
        }
        return 0;
    }
};

IrisScriptEngine::IrisScriptEngine() : impl_(new Impl()) {}

IrisScriptEngine::~IrisScriptEngine() {
    delete impl_;
}

bool IrisScriptEngine::Initialize(IIrisEditorAPI* api, std::string& error) {
    if (!impl_) return false;
    impl_->Cleanup();
    impl_->api = api;

    lua_State* L = luaL_newstate();
    if (!L) {
        error = "Failed to create Lua state";
        return false;
    }
    impl_->L = L;

    // Open standard Lua libraries
    luaL_openlibs(L);

    // Store engine pointer in registry
    lua_pushstring(L, "__iris_engine");
    lua_pushlightuserdata(L, impl_);
    lua_rawset(L, LUA_REGISTRYINDEX);

    // Register iris table
    lua_newtable(L);

    lua_pushcfunction(L, Impl::l_execute);
    lua_setfield(L, -2, "execute");

    lua_pushcfunction(L, Impl::l_set_message);
    lua_setfield(L, -2, "set_message");

    lua_pushcfunction(L, Impl::l_get_line_count);
    lua_setfield(L, -2, "get_line_count");

    lua_pushcfunction(L, Impl::l_get_line);
    lua_setfield(L, -2, "get_line");

    lua_pushcfunction(L, Impl::l_set_line);
    lua_setfield(L, -2, "set_line");

    lua_pushcfunction(L, Impl::l_insert_line);
    lua_setfield(L, -2, "insert_line");

    lua_pushcfunction(L, Impl::l_delete_line);
    lua_setfield(L, -2, "delete_line");

    lua_pushcfunction(L, Impl::l_insert_text);
    lua_setfield(L, -2, "insert_text");

    lua_pushcfunction(L, Impl::l_get_cursor);
    lua_setfield(L, -2, "get_cursor");

    lua_pushcfunction(L, Impl::l_set_cursor);
    lua_setfield(L, -2, "set_cursor");

    lua_pushcfunction(L, Impl::l_get_buffer_name);
    lua_setfield(L, -2, "get_buffer_name");

    lua_pushcfunction(L, Impl::l_get_filename);
    lua_setfield(L, -2, "get_filename");

    lua_pushcfunction(L, Impl::l_get_selection);
    lua_setfield(L, -2, "get_selection");

    lua_pushcfunction(L, Impl::l_register_command);
    lua_setfield(L, -2, "register_command");

    lua_pushcfunction(L, Impl::l_bind_gold);
    lua_setfield(L, -2, "bind_gold");

    lua_pushcfunction(L, Impl::l_fuzzy_files);
    lua_setfield(L, -2, "fuzzy_files");

    lua_pushcfunction(L, Impl::l_fuzzy_buffers);
    lua_setfield(L, -2, "fuzzy_buffers");

    lua_pushcfunction(L, Impl::l_lsp_start);
    lua_setfield(L, -2, "lsp_start");

    lua_pushcfunction(L, Impl::l_lsp_stop);
    lua_setfield(L, -2, "lsp_stop");

    lua_pushcfunction(L, Impl::l_lsp_is_running);
    lua_setfield(L, -2, "lsp_is_running");

    lua_pushcfunction(L, Impl::l_lsp_hover);
    lua_setfield(L, -2, "lsp_hover");

    lua_pushcfunction(L, Impl::l_lsp_goto);
    lua_setfield(L, -2, "lsp_goto");

    lua_pushcfunction(L, Impl::l_lsp_next_diagnostic);
    lua_setfield(L, -2, "lsp_next_diagnostic");

    lua_pushcfunction(L, Impl::l_set_theme);
    lua_setfield(L, -2, "set_theme");

    lua_pushcfunction(L, Impl::l_git_branch);
    lua_setfield(L, -2, "git_branch");

    lua_pushcfunction(L, Impl::l_grep);
    lua_setfield(L, -2, "grep");

    lua_pushcfunction(L, Impl::l_lsp_format);
    lua_setfield(L, -2, "lsp_format");

    lua_pushcfunction(L, Impl::l_print);
    lua_setfield(L, -2, "print");

    lua_pushstring(L, "IRIS 7.6.1");
    lua_setfield(L, -2, "version");

    lua_setglobal(L, "iris");

    // Also redirect standard print to iris.print
    lua_pushcfunction(L, Impl::l_print);
    lua_setglobal(L, "print");

    return true;
}

bool IrisScriptEngine::RunString(const std::string& code, std::string& error) {
    if (!impl_ || !impl_->L) {
        error = "Script engine not initialized";
        return false;
    }
    const int top = lua_gettop(impl_->L);
    int status = luaL_dostring(impl_->L, code.c_str());
    if (status != LUA_OK) {
        const char* msg = lua_tostring(impl_->L, -1);
        error = msg ? msg : "Unknown Lua runtime error";
        lua_settop(impl_->L, top);
        return false;
    }
    lua_settop(impl_->L, top);
    return true;
}

bool IrisScriptEngine::RunFile(const std::string& path, std::string& error) {
    if (!impl_ || !impl_->L) {
        error = "Script engine not initialized";
        return false;
    }
    const int top = lua_gettop(impl_->L);
    int status = luaL_dofile(impl_->L, path.c_str());
    if (status != LUA_OK) {
        const char* msg = lua_tostring(impl_->L, -1);
        error = msg ? msg : "Unknown Lua file error";
        lua_settop(impl_->L, top);
        return false;
    }
    lua_settop(impl_->L, top);
    return true;
}

void IrisScriptEngine::AutoLoadInitScripts() {
    std::string err;
    std::vector<std::filesystem::path> search_paths;

    // 1. Current working directory
    search_paths.push_back(std::filesystem::path("init.lua"));

    // 2. User directory paths (Windows & Linux)
#if defined(_WIN32)
    const char* local_app_data = std::getenv("LOCALAPPDATA");
    if (local_app_data && *local_app_data) {
        search_paths.push_back(std::filesystem::path(local_app_data) / "CrossShell" / "init.lua");
        search_paths.push_back(std::filesystem::path(local_app_data) / "Iris" / "init.lua");
    }
    const char* user_profile = std::getenv("USERPROFILE");
    if (user_profile && *user_profile) {
        search_paths.push_back(std::filesystem::path(user_profile) / ".iris" / "init.lua");
    }
#else
    const char* xdg_config = std::getenv("XDG_CONFIG_HOME");
    const char* home = std::getenv("HOME");
    if (xdg_config && *xdg_config) {
        search_paths.push_back(std::filesystem::path(xdg_config) / "iris" / "init.lua");
    } else if (home && *home) {
        search_paths.push_back(std::filesystem::path(home) / ".config" / "iris" / "init.lua");
    }
    if (home && *home) {
        search_paths.push_back(std::filesystem::path(home) / ".iris" / "init.lua");
    }
#endif

    for (const auto& p : search_paths) {
        std::error_code ec;
        if (std::filesystem::exists(p, ec) && !ec && std::filesystem::is_regular_file(p, ec)) {
            if (RunFile(p.string(), err)) {
                if (impl_->api) {
                    impl_->api->SetMessage("Loaded " + p.filename().string());
                }
                break; // Load first valid init script
            }
        }
    }
}

bool IrisScriptEngine::HasCustomCommand(const std::string& name) const {
    if (!impl_) return false;
    std::string uname = name;
    std::transform(uname.begin(), uname.end(), uname.begin(), [](unsigned char c) {
        return static_cast<char>(std::toupper(c));
    });
    return impl_->custom_commands.find(uname) != impl_->custom_commands.end();
}

bool IrisScriptEngine::ExecuteCustomCommand(const std::string& name, const std::string& args, std::string& error) {
    if (!impl_ || !impl_->L) {
        error = "Script engine not initialized";
        return false;
    }
    std::string uname = name;
    std::transform(uname.begin(), uname.end(), uname.begin(), [](unsigned char c) {
        return static_cast<char>(std::toupper(c));
    });
    auto it = impl_->custom_commands.find(uname);
    if (it == impl_->custom_commands.end() || it->second == LUA_NOREF) {
        error = "No such custom command";
        return false;
    }

    lua_rawgeti(impl_->L, LUA_REGISTRYINDEX, it->second);
    lua_pushlstring(impl_->L, args.data(), args.size());

    if (lua_pcall(impl_->L, 1, 0, 0) != LUA_OK) {
        const char* msg = lua_tostring(impl_->L, -1);
        error = msg ? msg : "Error executing custom command";
        lua_pop(impl_->L, 1);
        return false;
    }
    return true;
}

bool IrisScriptEngine::HasGoldBinding(char key) const {
    if (!impl_) return false;
    char ukey = static_cast<char>(std::toupper(static_cast<unsigned char>(key)));
    return impl_->gold_bindings.find(ukey) != impl_->gold_bindings.end();
}

bool IrisScriptEngine::ExecuteGoldBinding(char key, std::string& error) {
    if (!impl_ || !impl_->L) {
        error = "Script engine not initialized";
        return false;
    }
    char ukey = static_cast<char>(std::toupper(static_cast<unsigned char>(key)));
    auto it = impl_->gold_bindings.find(ukey);
    if (it == impl_->gold_bindings.end()) {
        error = "No binding for GOLD key";
        return false;
    }

    if (it->second.lua_ref != LUA_NOREF) {
        lua_rawgeti(impl_->L, LUA_REGISTRYINDEX, it->second.lua_ref);
        if (lua_pcall(impl_->L, 0, 0, 0) != LUA_OK) {
            const char* msg = lua_tostring(impl_->L, -1);
            error = msg ? msg : "Error executing GOLD callback";
            lua_pop(impl_->L, 1);
            return false;
        }
        return true;
    } else if (!it->second.command.empty()) {
        if (impl_->api) {
            impl_->api->ExecuteCommand(it->second.command);
            return true;
        }
    }
    return false;
}

std::vector<std::string> IrisScriptEngine::GetCustomCommandNames() const {
    std::vector<std::string> names;
    if (impl_) {
        for (const auto& kv : impl_->custom_commands) {
            names.push_back(kv.first);
        }
        std::sort(names.begin(), names.end());
    }
    return names;
}
