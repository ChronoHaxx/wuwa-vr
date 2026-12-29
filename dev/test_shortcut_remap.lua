-- Offline Lua 5.4 callbacks; no game, native device, profile or runtime access.
-- lua dev/test_shortcut_remap.lua mod/lua/02_WuWaVR_PolarControls.lua
-- Shortcuts on other buttons (4.0.0): L3 + a button carries out the shortcut that is on it now, the game gets nothing of
-- it, and everything without L3 (and the LT + RT gestures) is as it always was.
local source=assert(arg[1],'Pass the PolarControls script path')
local L3,R3,Y=64,128,32768
-- A, B, LB, RB, LT, RT, View, Menu, D-pad Down: the places in utility/WuWaShortcutKeys.hpp.
local BUTTONS={4096,8192,256,512,'lt','rt',32,16,2}
local SHORTCUTS={'recenter','ui','mouse','fixed','portal','diorama','first','pin','animation'}
local AS_SHIPPED={0,1,2,3,4,5,6,7,8}
local passed,failures=0,{}

local function fixture(places)
    local f={callbacks={},clock=1,done={},errors={},cards={}}
    f.values={WuWaControls_Enabled='true',WuWaControls_Focused='true',WuWaControls_MouseAssist='true',WuWaControls_CameraMode='0',
        WuWaControls_FirstMotion='0',WuWaControls_AdjustMode='false',VR_EnableGUI='true',VR_WorldScale='1.0',WindowMode_Enabled='false',WuWaDiorama_Enabled='false',
        WuWaControls_ToggleMonoTheatre='effective-v2',WuWaControls_ToggleStereoScreen='effective-v2',WuWaControls_Cards='true'}
    f.values.WuWaControls_PadMap=type(places)=='table' and table.concat(places,',') or places or ''
    local names={VR_EnableGUI='ui',WuWaControls_AdjustMode='mouse',WindowMode_Enabled='portal',WuWaDiorama_Enabled='diorama',
        WuWaControls_PinCard='pin',WuWaControls_FirstMotion='animation',WuWaControls_ToggleStereoScreen='screen',
        WuWaControls_ToggleMonoTheatre='mono',WuWaStereo_DepthOfField='blur',WuWaControls_HideNearCharacters='near'}
    local env=setmetatable({uevr={api={get_player_controller=function() return {bShowMouseCursor=false,get_class=function() return {find_function=function() end} end} end,
        get_local_pawn=function() end},params={vr={
            get_mod_value=function(_,key) return f.values[key] or 'false' end,
            set_mod_value=function(key,value)
                if key=='WuWaControls_Card' or key:find('Card$') and key~='WuWaControls_PinCard' then f.card=value end
                local name=names[key]
                if key=='WuWaControls_CameraMode' and value~=f.values[key] then name=(value=='3' or f.values[key]=='3') and 'first' or (value=='2' or f.values[key]=='2') and 'freecam' or 'fixed' end
                if name and value~=f.values[key] then f.done[#f.done+1]=name end
                if value~='on' and value~='off' and value~='toggle' then f.values[key]=value end
            end},
        functions={is_drawing_ui=function() return false end,dispatch_custom_event=function(_,data)
                if type(data)=='table' and data.recenter then f.done[#f.done+1]='recenter' end
                if type(data)=='table' and data.screenshot then f.done[#f.done+1]='screenshot' end
            end,
            log_info=function() end,log_warn=function(e) if not e:find('module unavailable') then f.errors[#f.errors+1]=e end end,
            log_error=function(e) f.errors[#f.errors+1]=e end}},
        sdk={callbacks=setmetatable({},{__index=function(_,key) return function(fn) f.callbacks[key]=fn end end})}},
        json={dump_string=function(t) return t end}},{__index=_G})
    assert(loadfile(source,'t',env))()
    -- held: a set of places (1 to 9) and extra XInput bits; force: how far the triggers are pulled.
    function f:sample(held,extra,force)
        self.clock=self.clock+.016; self.values.WuWaControls_Clock=tostring(self.clock)
        local pad={wButtons=extra or 0,bLeftTrigger=0,bRightTrigger=0,sThumbLX=0,sThumbLY=0,sThumbRX=0,sThumbRY=0}
        for place in pairs(held or {}) do
            local one=BUTTONS[place]
            if one=='lt' then pad.bLeftTrigger=force or 255 elseif one=='rt' then pad.bRightTrigger=force or 255 else pad.wButtons=pad.wButtons|one end
        end
        self.callbacks.on_xinput_get_state(nil,0,{Gamepad=pad},0)
        self.callbacks.on_pre_engine_tick(nil,.016)
        assert(#self.errors==0,self.errors[1])
        return pad
    end
    function f:take() local d=table.concat(self.done,' '); self.done={}; return d end
    f:sample(); f:sample(); f:take()
    return f
end
local function on(pad,place)
    local one=BUTTONS[place]
    if one=='lt' then return pad.bLeftTrigger>0 elseif one=='rt' then return pad.bRightTrigger>0 end
    return pad.wButtons&one~=0
end
local function test(name,fn)
    local ok,e=pcall(fn)
    if ok then passed=passed+1; print('PASS: '..name) else failures[#failures+1]=name; print('FAIL: '..name..': '..tostring(e)) end
end
local function shuffled()
    local p={table.unpack(AS_SHIPPED)}
    for i=9,2,-1 do local j=math.random(i); p[i],p[j]=p[j],p[i] end
    return p
end
-- The animation shortcut works in first person only.
local function ready_for(f,shortcut) f.values.WuWaControls_CameraMode=shortcut==9 and '3' or '0'; f:sample(); f:take() end

local LAYOUTS={{1,0,2,3,4,5,6,7,8},{4,1,2,3,0,5,6,7,8},{0,1,2,3,5,4,6,7,8},{8,7,6,5,4,3,2,1,0},{3,4,5,6,7,8,0,1,2}}
math.randomseed(40)
for _=1,25 do LAYOUTS[#LAYOUTS+1]=shuffled() end

test('as shipped, every shortcut is where it always was, and the game gets nothing of it',function()
    for shortcut=1,9 do
        local f=fixture(''); ready_for(f,shortcut)
        f:sample({},L3); local pad=f:sample({[shortcut]=true},L3); f:sample({[shortcut]=true},L3); f:sample({},L3); f:sample(); f:sample()
        local done=f:take()
        assert(done==SHORTCUTS[shortcut],SHORTCUTS[shortcut]..' gave "'..done..'"'); assert(not on(pad,shortcut),'leaked')
    end
end)
test('moved, each shortcut works on its new button, once, and only there; the game gets nothing of it',function()
    for _,places in ipairs(LAYOUTS) do
        for shortcut=1,9 do
            local f=fixture(places); ready_for(f,shortcut)
            local button=places[shortcut]+1
            f:sample({},L3)
            for _=1,3 do assert(not on(f:sample({[button]=true},L3),button),SHORTCUTS[shortcut]..' leaked') end
            f:sample({},L3); f:sample(); f:sample()
            local done=f:take()
            assert(done==SHORTCUTS[shortcut],SHORTCUTS[shortcut]..' on '..button..' gave "'..done..'"')
        end
    end
end)
test('without L3 the game gets every button exactly as pressed',function()
    for _,places in ipairs(LAYOUTS) do
        local f=fixture(places)
        for button=1,9 do
            for _,force in ipairs({40,255}) do
                local pad=f:sample({[button]=true},0,force)
                for other=1,9 do assert(on(pad,other)==(other==button),'button '..button..' came as '..other) end
                assert(pad.bLeftTrigger==(button==5 and force or 0) and pad.bRightTrigger==(button==6 and force or 0),'trigger value')
                f:sample()
            end
        end
        assert(f:take()=='','something fired')
    end
end)
test('L3 let go first: a moved button still held reaches the game only when pressed again',function()
    for _,places in ipairs(LAYOUTS) do
        for shortcut=1,8 do if places[shortcut]~=shortcut-1 then
            local f=fixture(places); local button=places[shortcut]+1
            f:sample({},L3); f:sample({[button]=true},L3)
            for _=1,4 do assert(not on(f:sample({[button]=true}),button),SHORTCUTS[shortcut]..' leaked after L3') end
            f:sample(); assert(f:take()==SHORTCUTS[shortcut])
            if SHORTCUTS[shortcut]=='mouse' then f.values.WuWaControls_AdjustMode='false'; f:sample(); f:sample() end
            assert(on(f:sample({[button]=true}),button),'button '..button..' stayed dead'); f:sample()
        end end
    end
end)
test('another button pressed for the game while that one is still held goes through',function()
    local f=fixture({1,0,2,3,4,5,6,7,8})
    f:sample({},L3); f:sample({[2]=true},L3); local pad=f:sample({[2]=true,[4]=true})
    assert(not on(pad,2),'leaked'); assert(on(pad,4),'swallowed: '..pad.wButtons..' '..f:take())
end)
test('a moved button the game already has when L3 goes down starts nothing and comes back afterwards',function()
    for _,places in ipairs(LAYOUTS) do
        for button=1,9 do
            if BUTTONS[button]~='lt' and BUTTONS[button]~='rt' and places[button]~=button-1 then
                local f=fixture(places)
                f:sample({[button]=true}); f:sample({[button]=true},L3); f:sample({[button]=true},L3)
                assert(on(f:sample({[button]=true}),button),'did not come back'); f:sample(); f:sample()
                assert(f:take()=='','button '..button..' fired')
            end
        end
    end
end)
test('a trigger in a button\'s place needs a real pull, and a light one is kept from the game',function()
    local f=fixture({4,1,2,3,0,5,6,7,8}) -- recenter on LT, the portal on A
    f:sample({},L3); assert(not on(f:sample({[5]=true},L3,90),5)); f:sample({},L3); f:sample(); f:sample()
    assert(f:take()=='')
    f:sample({},L3); f:sample({[5]=true},L3,200); f:sample({[5]=true},L3,90); f:sample({[5]=true},L3,200); f:sample({},L3); f:sample()
    assert(f:take()=='recenter','a wavering pull counted twice')
end)
test('LT + RT, then L3 or R3 or Y, are the views\' as shipped whatever is on the triggers',function()
    local function chords(places)
        local f=fixture(places); local both={[5]=true,[6]=true}; local out={}
        for _,one in ipairs({{L3,2},{L3,60},{R3,2},{R3,60},{Y,2}}) do
            f:sample(both); f:sample(both)
            for _=1,one[2] do local pad=f:sample(both,one[1]); assert(pad.wButtons&one[1]==0 and pad.bLeftTrigger==0 and pad.bRightTrigger==0,'leaked') end
            f:sample(both); f:sample(); f:sample(); out[#out+1]=f:take()
        end
        return table.concat(out,', ')
    end
    local shipped=chords('')
    assert(shipped=='blur, mono screen, mono screen, mono, near',shipped)
    for _,places in ipairs(LAYOUTS) do local now=chords(places); assert(now==shipped,now..' instead of '..shipped) end
end)
test('L3 + R3 still reaches the WuWa VR menu, and L3 + Y / X are not moved',function()
    for _,places in ipairs(LAYOUTS) do
        local f=fixture(places); f:sample({},L3)
        assert(f:sample({},L3|R3).wButtons==L3|R3); f:sample(); f:sample(); assert(f:take()=='')
    end
end)
test('double L3 is a screenshot, but not with another button in play',function()
    local f=fixture({4,1,2,3,0,5,6,7,8})
    for _=1,2 do f:sample({},L3); f:sample() end; f:sample(); assert(f:take()=='screenshot')
    for _=1,40 do f:sample() end
    for _=1,2 do f:sample({},L3); f:sample({[5]=true},L3,90); f:sample({},L3); f:sample() end; f:sample(); assert(f:take()=='')
end)
test('L3 and a button in one and the same sample are a shortcut, moved or not',function()
    for _,places in ipairs(LAYOUTS) do
        for shortcut=1,9 do
            local f=fixture(places); ready_for(f,shortcut); local button=places[shortcut]+1
            f:sample({[button]=true},L3); f:sample({[button]=true},L3); f:sample({},L3); f:sample(); f:sample()
            local done=f:take(); assert(done==SHORTCUTS[shortcut],SHORTCUTS[shortcut]..' on '..button..' gave "'..done..'"')
        end
    end
end)
test('switched off, out of focus or handed through, the game gets every button, moved or not',function()
    for _,off in ipairs({{'WuWaControls_Enabled','false'},{'WuWaControls_Focused','false'},{'VR_WuWaGamepadPassthrough','true'}}) do
        for _,places in ipairs({LAYOUTS[1],LAYOUTS[4],LAYOUTS[9]}) do
            local f=fixture(places); f.values[off[1]]=off[2]; f:sample()
            for button=1,9 do
                for _,force in ipairs({60,255}) do
                    f:sample({[button]=true},0,force); assert(on(f:sample({[button]=true},L3,force),button),off[1]..': '..button..' withheld'); f:sample()
                    f:sample({},L3); f:sample({[button]=true},L3,force); assert(on(f:sample({[button]=true},0,force),button),off[1]..': '..button..' dead after L3'); f:sample()
                end
            end
            local done=f:take(); assert(done=='',off[1]..' fired '..done)
        end
    end
end)
test('a button that was not moved is as shipped in any order',function()
    local differs=0
    for round=1,40 do
        local places=LAYOUTS[round%3+1]; local a,b=fixture(places),fixture('')
        for _=1,30 do
            local button; repeat button=math.random(9) until places[button]==button-1
            local held,l3=false,false
            for _=1,math.random(3,9) do
                if math.random()<.5 then held=not held else l3=not l3 end
                local x,y=a:sample(held and {[button]=true} or {},l3 and L3 or 0),b:sample(held and {[button]=true} or {},l3 and L3 or 0)
                if on(x,button)~=on(y,button) then differs=differs+1; print(string.format('  button %d, held %s, L3 %s: %s, shipped %s',button,tostring(held),tostring(l3),tostring(on(x,button)),tostring(on(y,button)))) end
            end
            a:sample(); b:sample(); a:sample(); b:sample(); for _=1,40 do a:sample(); b:sample() end
            local da,db=a:take(),b:take(); assert(da==db,button..': "'..da..'" against "'..db..'"')
        end
    end
    assert(differs==0,differs..' samples differ')
end)
test('put back to default, or off, in the middle of a press: no error, and nothing stays stuck',function()
    for _,places in ipairs(LAYOUTS) do for button=1,9 do
        local f=fixture(places); f:sample({},L3); f:sample({[button]=true},L3); f.values.WuWaControls_PadMap=''
        f:sample({[button]=true},L3); f:sample({[button]=true}); f:sample(); f:sample()
        f.values.WuWaControls_AdjustMode='false'; f:sample(); f:sample() -- in case it was the mouse mode's
        for other=1,9 do assert(on(f:sample({[other]=true}),other),'button '..other..' stuck'); f:sample() end
    end end
end)
test('put back to default while L3 is held again and an earlier button is still down: no error',function()
    for _,places in ipairs(LAYOUTS) do for button=1,9 do for other=1,9 do if other~=button then
        local f=fixture(places); f:sample({},L3); f:sample({[button]=true},L3); f:sample({[button]=true})
        f:sample({[button]=true},L3); f.values.WuWaControls_PadMap=''
        f:sample({[button]=true,[other]=true},L3); f:sample({[button]=true},L3); f:sample(); f:sample()
        assert(#f.errors==0,f.errors[1])
    end end end end
end)
test('a damaged setting leaves the buttons as shipped',function()
    for _,bad in ipairs({'false','0,1,2','0,0,2,3,4,5,6,7,8','0,1,2,3,4,5,6,7,9','0,1,2,3,4,5,6,7,8,8','a,b,c,d,e,f,g,h,i','-1,1,2,3,4,5,6,7,8',',,,'}) do
        local f=fixture(bad); f:sample({},L3); f:sample({[1]=true},L3); f:sample({},L3); f:sample(); f:sample()
        assert(f:take()=='recenter',bad)
    end
end)
test('the same play, moved and as shipped, does and lets through the same',function()
    -- One pad with moved shortcuts; beside it one as shipped whose player presses the shipped buttons instead.
    local compared=0
    for round=1,60 do
        local places=shuffled(); local a,b=fixture(places),fixture('')
        local shipped={}; for shortcut=1,9 do shipped[places[shortcut]+1]=shortcut end
        for _=1,25 do
            local with_l3=math.random()<.6; local held={}
            local extra=with_l3 and L3 or 0
            a:sample({},extra); b:sample({},extra)
            for _=1,math.random(12) do
                local button=math.random(9)
                if held[button] then held[button]=nil elseif next(held)==nil or math.random()<.3 then held[button]=true end
                local other={}; for one in pairs(held) do other[with_l3 and shipped[one] or one]=true end
                local x,y=a:sample(held,extra),b:sample(other,extra)
                for one=1,9 do assert(on(x,one)==on(y,with_l3 and shipped[one] or one),'round '..round..': button '..one..' differs') end
                assert(x.wButtons&L3==y.wButtons&L3,'L3 differs'); compared=compared+1
            end
            a:sample({},extra); b:sample({},extra); a:sample(); b:sample(); a:sample(); b:sample()
            local da,db=a:take(),b:take(); assert(da==db,'round '..round..': "'..da..'" against "'..db..'"')
        end
    end
    print('  '..compared..' samples compared')
end)
print(string.format('%d passed, %d failed',passed,#failures))
if #failures>0 then error(table.concat(failures,'; ')) end
