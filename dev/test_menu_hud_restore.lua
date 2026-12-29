-- Offline Lua 5.4 checks; never connects to a game or writes a player profile.
-- lua test_menu_hud_restore.lua mod/lua/01_WuWaVR_Comfort.lua
local source = assert(arg[1], "Pass the Comfort script path")
local original_open = io.open
local layout_toggle = "Use saved Menu HUD temporarily / 临时使用已保存的菜单 HUD"
local visibility_toggle = "Temporarily show hidden UI in game menus / 游戏菜单中临时显示隐藏的界面"
local hud = {"UI_X_Offset", "UI_Y_Offset", "UI_Distance", "UI_Size", "UI_FollowView"}
local allowed = {VR_EnableGUI=true}
for _, key in ipairs(hud) do allowed[key] = true end
local initial = {UI_X_Offset="0.25", UI_Y_Offset="-0.3", UI_Distance="2.1", UI_Size="1.2",
    UI_FollowView="false", VR_EnableGUI="false"}
local saved = {UI_X_Offset=0, UI_Y_Offset=0, UI_Distance=2.5, UI_Size=1.6, UI_FollowView=true}
local function equal(a, b)
    return a == b or tonumber(a) and tonumber(b) and math.abs(tonumber(a)-tonumber(b)) < 0.00001
end
local function clone(values)
    local result = {}; for k,v in pairs(values) do result[k]=v end; return result
end

local function fixture(has_menu)
    local s = {values=clone(initial), callbacks={}, writes={}, changes={}, buttons={}, errors={}, text={}, ui=false}
    s.values.WuWaControls_NativeMenu="false"
    s.values.WuWaControls_Focused="true"
    s.values.WuWaControls_AdjustMode="false"
    s.values.VR_ToggleSlateGUIKey="119"
    io.open = function(name, mode)
        if name == "WuWaVR-layouts.json" then
            if has_menu ~= false then return {close=function() end} end
            return nil
        end
        return original_open(name, mode)
    end
    json = {load_file=function() return {version=1, Menu=clone(saved)} end}
    s.own = {} -- as the plugin: the player's own value of a setting that has another one for a while
    function s:saved(key) return self.own[key] or self.values[key] end
    uevr = {
        params={vr={
            get_mod_value=function(_, key)
                if s.unavailable == key then return nil end
                if key == "WuWaSettings_Temporary" then return s.old_plugin and "" or "1" end
                return s.values[key]
            end,
            set_mod_value=function(key, value)
                local before
                if key == "WuWaSettings_Temporary" then
                    assert(not s.old_plugin, "An older plugin does not know this key")
                    key, value = value:match("^([%w_]+)=(.*)$")
                    before = s.own[key] or s.values[key]
                end
                assert(allowed[key], "Unexpected camera/render/input write: " .. key)
                s.writes[#s.writes+1] = {key=key, value=value}
                if s.fail_key == key then
                    s.fail_key = nil
                    if s.partial then s.values[key]=s.partial end
                    if before then s.own[key]=before end
                    return
                end
                s.values[key]=value
                s.own[key]=before
            end,
        }, functions={
            is_drawing_ui=function() return s.ui end,
            log_info=function() end,
            log_error=function(value) s.errors[#s.errors+1]=value end,
        }},
        sdk={callbacks=setmetatable({}, {__index=function(_, key)
            return function(fn) s.callbacks[key]=fn end
        end})},
    }
    imgui = {
        text=function(value) s.text[#s.text+1]=value end,
        checkbox=function(key, current)
            if s.changes[key] ~= nil then
                local result = s.changes[key]; s.changes[key]=nil; return true, result
            end
            return false, current
        end,
        button=function(key) local result=s.buttons[key]; s.buttons[key]=nil; return result end,
        drag_float=function(_, current) return false, current end,
    }
    assert(loadfile(source))()
    function s:tick(detected, delta)
        self.values.WuWaControls_NativeMenu = detected == nil and nil or tostring(detected)
        self.callbacks.on_pre_engine_tick(nil, delta or 0.1)
        assert(#self.errors==0, self.errors[1])
    end
    function s:draw(changes)
        self.changes=changes or {}; self.ui=true; self.callbacks.on_draw_ui(); self.ui=false
    end
    function s:enable(placement, visibility)
        self:draw({[layout_toggle]=placement, [visibility_toggle]=visibility})
        self:tick(false); self:tick(false)
    end
    function s:original(except)
        for key,value in pairs(initial) do
            if not except or except ~= key then assert(equal(self.values[key], value), "Not restored: "..key.." = "..tostring(self.values[key])) end
        end
    end
    function s:active()
        for key,value in pairs(saved) do assert(equal(self.values[key], tostring(value)), "Menu layout absent: "..key) end
        assert(self.values.VR_EnableGUI == "true", "Hidden UI not temporarily shown")
    end
    return s
end

local passed = 0
local function test(name, run)
    run(); passed=passed+1; print("PASS: " .. name)
end

test("default off preserves all settings and does not react to unknown signals", function()
    local s=fixture(); s:tick(true); s:tick(nil); s:tick(false)
    s.values.WuWaControls_Focused="false"; s:tick(true)
    assert(#s.writes==0); s:original()
end)

test("entry applies once, repeated callbacks do not write, stable exit restores exact values", function()
    local s=fixture(); s:enable(true,true); s:tick(true); s:active()
    local writes=#s.writes
    for _=1,20 do s:tick(true) end
    assert(#s.writes==writes)
    s:tick(false); s:active(); s:tick(true); s:active() -- one false tick is ignored
    s:tick(false); s:tick(false); s:original()
    s:tick(true); s:active(); s.callbacks.on_script_reset(); s:original()
    s:tick(true); s:original() -- reset disables both options
end)

test("missing saved Menu never invents a layout; independent visibility remains useful", function()
    local s=fixture(false); s:enable(true,false); s:tick(true); assert(#s.writes==0); s:original()
    s:draw({[visibility_toggle]=true}); s:tick(false); s:tick(false); s:tick(true)
    s:original("VR_EnableGUI"); assert(s.values.VR_EnableGUI=="true")
    s:tick(false); s:tick(false); s:original()
end)

test("manual edits are kept and the same menu visit cannot overwrite them", function()
    local s=fixture(); s:enable(true,true); s:tick(true); s:active()
    s.values.UI_Distance="4.25"; s:tick(true); s:original("UI_Distance")
    assert(s.values.UI_Distance=="4.25")
    local count=#s.writes
    for _=1,5 do s:tick(true) end
    assert(#s.writes==count)
    s:tick(false); s:tick(false); s:tick(true); s:active()
    s:tick(false); s:tick(false); s:original("UI_Distance")
    assert(s.values.UI_Distance=="4.25", "New visit did not snapshot the manual setting")
end)

test("manual adjustment, focus loss and UEVR editing release ownership until next entry", function()
    for _, key in ipairs({"WuWaControls_AdjustMode", "WuWaControls_Focused", "draw_ui"}) do
        local s=fixture(); s:enable(true,true); s:tick(true)
        if key=="draw_ui" then s:draw()
        else s.values[key]=key=="WuWaControls_Focused" and "false" or "true"; s:tick(true) end
        s:original()
        s.values.WuWaControls_AdjustMode="false"; s.values.WuWaControls_Focused="true"
        s:tick(true); s:original()
        s:tick(false); s:tick(false); s:tick(true); s:active()
    end
end)

test("unknown native menu, focus or adjustment signals cannot activate or retain an override", function()
    for _,key in ipairs({"WuWaControls_NativeMenu", "WuWaControls_Focused", "WuWaControls_AdjustMode"}) do
        local s=fixture(); s:enable(true,true); s:tick(true); s:active()
        s.unavailable=key; s:tick(true); s:original()
        s.unavailable=nil; s:tick(true); s:original()
        s:tick(false); s:tick(false); s:tick(true); s:active()
    end
end)

test("partial failed apply restores every attempted field without touching render settings", function()
    local s=fixture(); s:enable(true,true)
    s.fail_key="UI_Size"; s.partial="1.4"; s:tick(true); s:original()
    s:tick(true); s:original()
    s:tick(false); s:tick(false); s:tick(true); s:active()
end)

test("interrupted restore is retained and retried before any reentry", function()
    local s=fixture(); s:enable(true,true); s:tick(true)
    s.fail_key="UI_Distance"; s:tick(false); s:tick(false)
    s:original("UI_Distance"); assert(equal(s.values.UI_Distance,2.5))
    s:tick(true); s:original()
end)

test("unavailable read during restore is not treated as a manual edit", function()
    local s=fixture(); s:enable(true,true); s:tick(true)
    s.unavailable="UI_Distance"; s:tick(true)
    s:original("UI_Distance"); assert(equal(s.values.UI_Distance,2.5))
    s.unavailable=nil; s:tick(true); s:original()
end)

test("disabling inside UEVR restores before editing and options are never persisted", function()
    local s=fixture(); s:enable(true,true); s:tick(true)
    s:draw({[layout_toggle]=false,[visibility_toggle]=false}); s:original()
    local count=#s.writes; s:tick(false); s:tick(false); s:tick(true)
    assert(#s.writes==count); s:original()
    local fresh=fixture(); fresh:tick(true); assert(#fresh.writes==0)
end)

test("a save while the menu HUD is on writes the player's own values", function()
    local s=fixture(); s:enable(true,true); s:tick(true); s:active()
    for key, value in pairs(initial) do assert(equal(s:saved(key), value), "Would be saved: "..key.." = "..s:saved(key)) end
    s:tick(false); s:tick(false); s:original()
    assert(next(s.own)==nil, "The plugin still keeps a value apart")
    s=fixture(); s:enable(true,true); s:tick(true)
    s:draw(); s:original(); assert(next(s.own)==nil) -- the VR menu opens over the game menu
end)

test("with an older plugin the menu HUD works as before", function()
    local s=fixture(); s.old_plugin=true; s:enable(true,true); s:tick(true); s:active()
    s:tick(false); s:tick(false); s:original()
end)

-- Saved layouts: the file is shared by every version of the mod, so saving one must not touch the others.
local function encode(value)
    if type(value) ~= "table" then return type(value) == "string" and '"'..value..'"' or tostring(value) end
    local keys, parts = {}, {}
    for key in pairs(value) do keys[#keys+1] = key end
    table.sort(keys)
    for _, key in ipairs(keys) do parts[#parts+1] = '"'..key..'": '..encode(value[key]) end
    return "{"..table.concat(parts, ", ").."}"
end
local function decode(text)
    local chunk = load("return "..text:gsub('"([%w_]+)"%s*:', '["%1"]='), "json", "t", {})
    return chunk and chunk() or nil
end
local function layouts_session(files, writable)
    local s = fixture(false)
    io.open = function(name, mode)
        if not name:find("WuWaVR-layouts", 1, true) then return original_open(name, mode) end
        if mode:find("w") then
            if writable == false then return nil, "no access" end
            return {write=function(_, text) files[name]=text end, close=function() end}
        end
        if files[name] == nil then return nil end
        return {read=function() return files[name] end, close=function() end}
    end
    json = {load_file=function(name) return decode(assert(files[name], "no file")) end,
        dump_file=function(name, value) if writable == false then return false end; files[name]=encode(value); return true end}
    s.callbacks, s.values = {}, clone(initial)
    s.values.VR_ToggleSlateGUIKey="119"
    assert(loadfile(source))()
    function s:press(label) self.buttons={[label]=true}; self.callbacks.on_draw_ui() end
    return s
end
local LAYOUTS = "WuWaVR-layouts.json"
local function two_layouts()
    local files = {}
    local s = layouts_session(files); s.values.UI_Distance="3.1"; s:press("Save Gameplay HUD")
    s.values.UI_Distance="1.4"; s:press("Save Menu HUD")
    return files
end
local function use(files, name) local s=layouts_session(files); s:press("Use "..name.." HUD"); return s.values.UI_Distance end

test("saving one HUD layout keeps the others, also after a restart", function()
    local files = two_layouts()
    local s = layouts_session(files); s.values.UI_Distance="4.5"; s:press("Save Dialogue HUD")
    assert(use(files,"Gameplay")=="3.1" and use(files,"Menu")=="1.4" and use(files,"Dialogue")=="4.5")
end)

test("a cut-off layout file is read from its spare copy, and kept under another name", function()
    local files = two_layouts()
    files[LAYOUTS] = files[LAYOUTS]:sub(1, #files[LAYOUTS]//2)
    local broken = files[LAYOUTS]
    local s = layouts_session(files); s:press("Save Dialogue HUD")
    assert(use(files,"Gameplay")=="3.1" and use(files,"Menu")=="1.4" and use(files,"Dialogue")=="2.1", "a layout is gone")
    assert(files["WuWaVR-layouts.damaged-1.json"]==broken, "the damaged file was not kept")
    files[LAYOUTS], files[LAYOUTS..".bak"] = "", nil
    s = layouts_session(files); s:press("Save Dialogue HUD")
    assert(files["WuWaVR-layouts.damaged-1.json"]==broken and files["WuWaVR-layouts.damaged-2.json"]=="")
end)

test("what a newer version stored stays in the file, and its layouts can be used", function()
    local files = two_layouts()
    files[LAYOUTS] = files[LAYOUTS]:gsub('"UI_X_Offset"', '"UI_Curve": 0.5, "UI_X_Offset"'):gsub('"version": 1', '"Photo": {"UI_Curve": 2}, "version": 2')
    assert(use(files,"Gameplay")=="3.1")
    local s = layouts_session(files); s.values.UI_Distance="4.5"; s:press("Save Dialogue HUD"); s:press("Save Menu HUD")
    local stored = decode(files[LAYOUTS])
    assert(stored.version==2 and stored.Photo.UI_Curve==2 and stored.Gameplay.UI_Curve==0.5 and stored.Menu.UI_Curve==0.5)
    assert(stored.Menu.UI_Distance==4.5 and stored.Gameplay.UI_Distance==3.1 and stored.Dialogue.UI_Distance==4.5)
end)

test("a layout with a value this version does not accept is not used, and not lost", function()
    local files = two_layouts()
    files[LAYOUTS] = files[LAYOUTS]:gsub('"UI_Distance": 3.1', '"UI_Distance": 12.0')
    assert(use(files,"Gameplay")=="2.1", "it was applied")
    layouts_session(files):press("Save Dialogue HUD")
    assert(decode(files[LAYOUTS]).Gameplay.UI_Distance==12)
end)

test("a layout that cannot be written is reported, and works until the game closes", function()
    local files = two_layouts(); local before = files[LAYOUTS]
    local s = layouts_session(files, false); s.values.UI_Distance="4.5"; s:press("Save Dialogue HUD")
    assert(files[LAYOUTS]==before and table.concat(s.text,"\n"):find("this Lua session only",1,true))
    s.values.UI_Distance="2"; s:press("Use Dialogue HUD"); assert(s.values.UI_Distance=="4.5")
end)

io.open=original_open
print(string.format("PASS: %d offline menu HUD scenarios; headset/menu signal acceptance remains pending", passed))
