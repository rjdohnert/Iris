--[[
    Iris Console Text Editor - Example Configuration Script (init.lua)

    Place this file in one of the following locations:
      - Current Workspace:           ./init.lua
      - Windows Per-User:            %LOCALAPPDATA%\Iris\init.lua (or %USERPROFILE%\.iris\init.lua)
      - Linux / POSIX:               ~/.config/iris/init.lua (or ~/.iris/init.lua)
--]]

-- 1. Color Theme & Visuals
-- Available TrueColor themes: ONEDARK, MONOKAI, DRACULA, NORD, SOLARIZED, GRUVBOX, DEFAULT
iris.set_theme("ONEDARK")

-- 2. Editor Preferences
iris.execute("SET BRACKET_MATCH ON")
iris.execute("SET AUTO_CLOSE ON")
iris.execute("SET NUMBERS ON")

-- 3. Custom Commands
-- Define a command to format the active buffer using the Language Server
iris.register_command("FORMAT", function(args)
    if iris.lsp_is_running() then
        iris.format_lsp()
        iris.set_message("Code formatted via active LSP server.")
    else
        iris.set_message("%IRIS-W-NOLSP, No active language server. Use LSP START <cmd>.")
    end
end)

-- Define a command to insert an automated header banner
iris.register_command("HEADER", function(title)
    if not title or title == "" then
        title = iris.get_buffer_name()
    end
    local banner = string.format(
        "/* ==========================================================================\n" ..
        " * %s\n" ..
        " * ========================================================================== */\n",
        title
    )
    iris.insert_text(banner)
    iris.set_message("Header banner inserted.")
end)

-- 4. Custom GOLD Key Chords (F1 followed by key)
-- F1 then 'D': Generate Git diff against HEAD
iris.bind_gold("D", "DIFF")

-- F1 then 'G': Project Grep search
iris.bind_gold("S", function()
    iris.execute("GREP ")
end)

-- 5. Define Custom 24-bit TrueColor Palette (Optional Example)
--[[
iris.set_theme({
    name = "CYBERPUNK",
    text = "#e0e6ed",
    background = "#120e24",
    status_fg = "#00ffff",
    status_bg = "#211b38",
    gutter_fg = "#5c5678",
    keyword = "#ff007f",
    type = "#00f0ff",
    string = "#ffe600",
    comment = "#716d8a",
    number = "#ff9900"
})
--]]

iris.set_message("Initialized Iris user profile from init.lua")
