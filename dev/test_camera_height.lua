-- L3 + Y / X camera height in first person and the fixed camera, and L3 + Y + X back to the default.
-- Pure callbacks; no game, device or native calls. Lua 5.4:
-- lua dev/test_camera_height.lua mod/lua/02_WuWaVR_PolarControls.lua
-- Reuses test_close_up_near_clip.lua's fixture (everything before its world builder).
local source=assert(arg[1], 'Pass the PolarControls script path')
local file=assert(io.open('dev/test_close_up_near_clip.lua','r')); local text=file:read('*a'); file:close()
local boundary=assert(text:find('-- Characters around a game camera',1,true))
local env=setmetatable({arg={source}},{__index=_G})
local fixture=assert(load(text:sub(1,boundary-1)..'return fixture','near clip fixture','t',env))()
local L3,X,Y=0x40,0x4000,0x8000
local passed=0
local function test(name,fn) fn(); passed=passed+1; print('PASS: '..name) end
-- A neutral sample arms the pad first (as after plugging in), as in the near clip tests.
local function hold(f,buttons,frames)
    if not f.armed then f:pad(); f.armed=true end
    for _=1,frames do f:pad(buttons); f:frame() end
end
local function height(f,key) return tonumber(f.values[key] or 'nan') end

test('fixed camera: L3 + Y raises, L3 + X lowers, L3 + Y + X puts 30 back', function()
    local f=fixture(); f.values.WuWaControls_CameraMode='1'; f.values.WuWaControls_FixedHeight='30'
    hold(f,L3|Y,20); local up=height(f,'WuWaControls_FixedHeight'); assert(up>40,'Y raised to '..up)
    hold(f,L3|X,5); assert(height(f,'WuWaControls_FixedHeight')<up,'X lowered')
    hold(f,L3|Y|X,3); assert(height(f,'WuWaControls_FixedHeight')==30,'reset to '..height(f,'WuWaControls_FixedHeight'))
end)
test('first person: the same buttons move and reset its own height (default 0)', function()
    local f=fixture(); f.values.WuWaControls_CameraMode='3'; f.values.WuWaControls_FirstUp='0'
    f.values.WuWaControls_FixedHeight='120'
    hold(f,L3|Y,20); assert(height(f,'WuWaControls_FirstUp')>0,'Y raised')
    hold(f,L3|Y|X,2); assert(height(f,'WuWaControls_FirstUp')==9,'reset')
    assert(height(f,'WuWaControls_FixedHeight')==120,'the fixed camera height is left alone')
end)
test('the reset happens once per press: Y still held afterwards moves again', function()
    local f=fixture(); f.values.WuWaControls_CameraMode='1'; f.values.WuWaControls_FixedHeight='200'
    hold(f,L3|Y|X,10); assert(height(f,'WuWaControls_FixedHeight')==30)
    hold(f,L3|Y,10); assert(height(f,'WuWaControls_FixedHeight')>30,'Y after the reset')
end)
test('the game camera and Y + X without L3 change nothing', function()
    local f=fixture(); f.values.WuWaControls_CameraMode='0'; f.values.WuWaControls_FixedHeight='200'; f.values.WuWaControls_FirstUp='50'
    hold(f,L3|Y|X,5); hold(f,L3|Y,5)
    assert(height(f,'WuWaControls_FixedHeight')==200 and height(f,'WuWaControls_FirstUp')==50)
    f.values.WuWaControls_CameraMode='1'; hold(f,Y|X,5)
    assert(height(f,'WuWaControls_FixedHeight')==200,'no L3, no reset')
end)
-- The plugin saves what set_mod_value changes within about two seconds (test_settings_file.cpp), except values set
-- through WuWaSettings_Temporary. Until 28 Dec 2026 nothing saved a shortcut's change: quitting lost it.
test('what a held shortcut changes is an ordinary setting, so it is saved', function()
    local cases={
        {'3','WuWaControls_FirstUp','9',L3|Y,0,0},{'1','WuWaControls_FixedHeight','30',L3|Y,0,0},
        {'1','WuWaControls_FixedDistance','150',0x100,255,0},{'0','UI_Distance','2.0',0,0,255,true},{'0','UI_Y_Offset','0.0',0x200,0,0,true}}
    for _,c in ipairs(cases) do
        local f=fixture(); f.values.WuWaControls_CameraMode=c[1]; f.values[c[2]]=c[3]
        if c[7] then f.values.WuWaControls_MouseAssist='true'; f.values.WuWaControls_AdjustMode='true' end
        f:pad(); for _=1,30 do f:pad(c[4],c[5],c[6]); f:frame() end
        assert(math.abs(height(f,c[2])-tonumber(c[3]))>0.1,c[2]..' did not change')
        assert(f.values.WuWaSettings_Temporary==nil,c[2]..' was set for a while only')
    end
end)
test('L3 + D-pad Down goes back to the motion chosen before, also after a restart', function()
    local KEY,BEFORE='WuWaControls_FirstMotion','WuWaControls_FirstMotionBefore'
    local function start(saved)
        local f=fixture(); f.values.WuWaControls_CameraMode='3'
        for k,v in pairs(saved) do f.values[k]=v end
        f:frame(); f:pad(); f:frame(); return f
    end
    local function press(f) f:pad(L3|2); f:frame(); f:pad(); f:frame(); f:pad(); f:frame() end
    for _,chosen in ipairs({'0','1','2'}) do
        local f=start({[KEY]=chosen,[BEFORE]='2'})
        press(f); assert(f.values[KEY]=='3','full animation')
        local again=start({[KEY]=f.values[KEY],[BEFORE]=f.values[BEFORE]}) -- the next day, as saved
        press(again); assert(again.values[KEY]==chosen,'chose '..chosen..', got '..again.values[KEY])
        press(again); press(again); assert(again.values[KEY]==chosen,'and in the same session')
    end
    local old=start({[KEY]='3'}) -- settings from before this was saved
    press(old); assert(old.values[KEY]=='2')
end)
print('Camera height tests passed: '..passed)
