-- Keeps the game from drawing the player ID (1.2.7, 31 Oct 2026; every screen since 4.0.0, 28 Dec 2026).
-- The plugin finds the texts (utility/WuWaPrivacy.hpp) and lists them in WuWaPrivacy_Texts: "h<address>" for the ID in
-- the HUD, "m<address>" for one in a menu, separated by commas. Here their alpha is set to 0, so the game never draws
-- them, in any view. That is checked every tick, as the game may set the alpha again, and the alpha a text had comes
-- back when it leaves the list (the setting was switched off, or the text no longer shows the ID). Only the alpha
-- changes: the widget stays active, so the game's own UI logic sees no difference.
local M = {}
local DEPTH = 14

local function kind(p) return p:get_class():get_fname():to_string() end
local function cut(s)
    if type(s) ~= "string" then return nil end
    local stop = s:find("\0", 1, true)
    return stop and s:sub(1, stop - 1) or s
end

-- env.log gets one line per text hidden, and per text the game shows again (three at most each): names, never the ID.
function M.new(env)
    local api, log = env.api, env.log or function() end
    local s = {items = {}, order = {}, seen = nil, confirmed = false}
    local function alive(item) return api:to_uobject(item.address) ~= nil end
    local function property(o, name, wanted)
        local p = o:get_class():find_property(name)
        if not p or kind(p) ~= wanted then return nil end
        return o[name]
    end
    -- "TxtUID in UiView_MainMenu", for the log.
    local function describe(o)
        local own, view, parent = cut(property(o, "displayName", "StrProperty")) or "?", nil, o
        for _ = 1, DEPTH do
            parent = property(parent, "AttachParent", "ObjectProperty")
            if not parent or not api:to_uobject(parent:get_address()) then break end
            local name = cut(property(parent, "displayName", "StrProperty")) or ""
            if name:find("^UiView_") or name:find("^UiItem_") then view = name end
            if name:find("^UiView_") then break end
        end
        return own .. " in " .. (view or "?")
    end
    local function can_fade(o)
        local c = o:get_class()
        return c:find_function("SetAlpha") ~= nil and c:find_function("GetAlpha") ~= nil
    end
    -- True when the text was already at alpha 0, so the game drew nothing of it since the last tick.
    local function hide(item)
        if item.fades == nil then
            item.fades = can_fade(item.object)
            local ok, name = pcall(describe, item.object)
            item.name = ok and name or "?"
            if not item.fades then log("cannot be hidden: " .. item.name) end
        end
        if not item.fades then return false end
        local alpha = tonumber(item.object:GetAlpha()) or 1
        if alpha <= 0.001 then
            if not item.hidden then item.hidden = true; log("hidden: " .. item.name) end
            return true
        end
        if item.hidden then
            item.again = (item.again or 0) + 1
            if item.again <= 3 then log("shown again by the game, hidden again: " .. item.name) end
        else
            item.hidden = true
            log("hidden: " .. item.name)
        end
        item.saved = alpha
        item.object:SetAlpha(0.0)
        return false
    end
    local function restore(item)
        if item.hidden and item.saved and alive(item) then item.object:SetAlpha(item.saved) end
    end
    local function read(list)
        local items, order = {}, {}
        for place, address in list:gmatch("(%a)(%d+)") do
            address = math.tointeger(tonumber(address))
            local item = address and s.items[address]
            if address and not item then
                local object = api:to_uobject(address)
                if object then item = {object = object, address = address} end
            end
            if item and not items[address] then item.menu = place ~= "h"; items[address] = item; order[#order + 1] = item end
        end
        for address, item in pairs(s.items) do if not items[address] then restore(item) end end
        s.items, s.order, s.seen = items, order, list
    end

    -- list: WuWaPrivacy_Texts. Sets s.confirmed: the HUD's ID is known and nothing listed was drawn since the last tick.
    function s:tick(list)
        list = list or ""
        if list ~= s.seen then read(list) end
        local hud, all = false, true
        for _, item in ipairs(s.order) do
            if not alive(item) then
                s.seen = nil -- gone since the list was made: read the next one afresh, even if it looks the same
            else
                local steady = hide(item)
                all = all and steady
                hud = hud or (steady and not item.menu)
            end
        end
        s.confirmed = hud and all
    end
    function s:restore()
        for _, item in ipairs(s.order) do restore(item) end
        s.items, s.order, s.seen, s.confirmed = {}, {}, nil, false
    end
    return s
end
return M
