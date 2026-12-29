-- Mocked game objects only. lua test_uid_hide.lua mod/lua/wuwa_uid_hide.lua
local M = assert(loadfile(assert(arg[1])))()
local function named(name) return {to_string = function() return name end} end
local KINDS = {displayName = "StrProperty", AttachParent = "ObjectProperty"}
local registry, next_address = {}, 0x7ff600001000
local function item(name, parent, alpha, fades, at)
    next_address = next_address + 0x10
    local address = at or next_address
    local class = {
        find_property = function(_, n)
            local k = KINDS[n]
            return k and {get_class = function() return {get_fname = function() return named(k) end} end} or nil
        end,
        find_function = function(_, n) if fades ~= false and (n == "SetAlpha" or n == "GetAlpha") then return {} end end,
    }
    local o = {displayName = name .. "\0", AttachParent = parent, alpha = alpha or 1, sets = 0}
    o.get_address = function() return address end
    o.get_class = function() return class end
    o.GetAlpha = function(self) return self.alpha end
    o.SetAlpha = function(self, a) self.alpha = a; self.sets = self.sets + 1 end
    registry[address] = o
    return o
end
local api = {to_uobject = function(_, address) assert(math.type(address) == "integer"); return registry[address] end}
local said = {}
local passed, failed = 0, 0
local function check(cond, what)
    if cond then passed = passed + 1 else failed = failed + 1; print("FAIL: " .. what) end
end
local function h(o) return "h" .. o:get_address() end
local function m(o) return "m" .. o:get_address() end

local uid = item("UID", item("UIC", item("UiView_UID_Prefab", item("BattleViewUnitNode"))), 0.9)
local everything = {}
local s = M.new({api = api, log = function(line) said[#said + 1] = line; everything[#everything + 1] = line end})

-- nothing listed yet, or the value is missing: nothing to do, and nothing is confirmed
s:tick(""); s:tick(nil)
check(s.confirmed == false, "an empty list confirms nothing")

-- the HUD's ID: hidden at once, confirmed from the next tick on, and left alone while it stays hidden
s:tick(h(uid))
check(uid.alpha == 0, "the HUD's ID is at alpha 0 after one tick")
check(s.confirmed == false, "not confirmed yet: the game may have drawn it before this tick")
s:tick(h(uid))
check(s.confirmed == true, "confirmed once it stayed hidden for a tick")
s:tick(h(uid)); s:tick(h(uid))
check(uid.sets == 1, "the alpha is set once, not every tick: " .. uid.sets)
check(said[1] == "hidden: UID in UiView_UID_Prefab", "the log names the text and its screen: " .. tostring(said[1]))

-- the game sets the alpha again: hidden again in the same tick, noted, and confirmed again after it
uid.alpha = 1
s:tick(h(uid))
check(uid.alpha == 0 and s.confirmed == false, "hidden again after the game showed it")
s:tick(h(uid))
check(s.confirmed == true, "confirmed again")

-- the ESC menu opens: its row is hidden in the tick it is listed; a menu alone never confirms the HUD's ID
local row = item("TxtUID", item("BtnUID", item("RoleInfo", item("UiView_MainMenu"))))
s:tick(h(uid) .. "," .. m(row))
check(row.alpha == 0 and s.confirmed == false, "the ESC menu's row is hidden at once")
s:tick(h(uid) .. "," .. m(row))
check(s.confirmed == true, "both hidden: confirmed")
check(said[#said] == "hidden: TxtUID in UiView_MainMenu", "the log names the menu: " .. said[#said])
local only_menu = M.new({api = api})
only_menu:tick(m(row)); only_menu:tick(m(row))
check(only_menu.confirmed == false, "a menu's ID alone confirms nothing")

-- the menu closes: the text is gone, then leaves the list; nothing is touched
registry[row:get_address()] = nil
s:tick(h(uid) .. "," .. m(row))
check(s.confirmed == true, "a text that is gone was not drawn")
local sets = row.sets
s:tick(h(uid))
check(row.sets == sets, "a text that is gone is not touched")

-- a new text at the same place in memory is hidden like any other, and gets its own alpha back
local again = item("TxtUID", item("UiView_RoleArchives"), 0.5, true, row:get_address())
s:tick(h(uid) .. "," .. m(again))
check(again.alpha == 0, "a new text at an old address is hidden")
s:tick(h(uid))
check(math.abs(again.alpha - 0.5) < 1e-6, "a text that no longer shows the ID gets its alpha back: " .. again.alpha)

-- the setting goes off: the list is empty, and the HUD's ID is as the game last had it
s:tick("")
check(uid.alpha == 1 and s.confirmed == false, "off: shown as the game had it: " .. uid.alpha)
s:tick(h(uid)); s:tick(h(uid))
check(uid.alpha == 0 and s.confirmed == true, "on again: hidden")

-- a text the game itself keeps invisible is not made visible when it leaves the list
local unseen = item("TxtUid", item("UiView_Friends"), 0)
s:tick(h(uid) .. "," .. m(unseen))
s:tick(h(uid))
check(unseen.alpha == 0 and unseen.sets == 0, "a text the game had at alpha 0 stays so")

-- a text that cannot be faded: said once, never confirmed, no error
local stuck = item("TxtUID", item("UiView_ShopTab"), 1, false)
for _ = 1, 5 do s:tick(h(uid) .. "," .. m(stuck)) end
check(s.confirmed == false, "a text that cannot be hidden is not confirmed")
local count = 0
for _, line in ipairs(said) do if line:find("cannot be hidden", 1, true) then count = count + 1 end end
check(count == 1, "said once: " .. count)

-- shown again and again: three lines at most
s:tick(h(uid)); said = {}
for _ = 1, 10 do uid.alpha = 1; s:tick(h(uid)) end
count = 0
for _, line in ipairs(said) do if line:find("shown again", 1, true) then count = count + 1 end end
check(count == 3, "three lines at most for one text: " .. count)

-- the script stops: everything is as the game had it
s:restore()
check(uid.alpha == 1, "restored")
for _, line in ipairs(everything) do check(not line:find("%d%d%d%d%d%d%d"), "no ID in the log: " .. line) end
print(string.format("player ID hiding: %d passed, %d failed", passed, failed))
os.exit(failed == 0)
