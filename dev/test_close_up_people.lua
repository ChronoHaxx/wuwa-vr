-- Close-up match keeps its distance from where people really are (4.0.1): the shots of 1 Jan 2027, in which the eye
-- ended inside Rover's head because the game focused behind her.
-- Pure callbacks; no game, device or native calls. Lua 5.4:
-- lua dev/test_close_up_people.lua mod/lua/02_WuWaVR_PolarControls.lua
-- Reuses test_close_up_near_clip.lua's fixture and world.
local source=assert(arg[1], 'Pass the PolarControls script path')
local file=assert(io.open('dev/test_close_up_near_clip.lua','r')); local text=file:read('*a'); file:close()
local boundary=assert(text:find('local function shown(o)',1,true))
local env=setmetatable({arg={source}},{__index=_G})
local fixture,world=assert(load(text:sub(1,boundary-1)..'return fixture,world','near clip fixture','t',env))()
local failures,passed={},0
local function test(name,body)
    local ok,message=pcall(body)
    if ok then passed=passed+1; print('PASS: '..name)
    else failures[#failures+1]=name..': '..tostring(message); print('FAIL: '..failures[#failures]) end
end
-- A story shot: the game camera at the origin looking along +X with this lens, focusing at this distance.
local function shot(lens,focus)
    local f=world(fixture()); f.pcm.fov=lens; f.x=0
    f.pcm.GetCameraLocation=function() return {X=f.x,Y=0,Z=0} end
    f.pp.bOverride_DepthOfFieldFocalDistance=focus~=nil; f.pp.DepthOfFieldFocalDistance=focus
    return f
end
-- Someone whose head bone is t cm ahead, side cm right and up cm above the view line.
local function somebody(f,name,t,side,up,opts)
    local o=f:person(name,{{x=t,y=side or 0,z=(up or 0)-70}},opts)
    o.head={x=t,y=side or 0,z=up or 0}
    local joints={Bip001Head={0,0,0},Bip001Neck={0,0,-8},Bip001Spine2={0,0,-30},Bip001LUpperArm={0,16,-20},Bip001RUpperArm={0,-16,-20}}
    function o.mesh:GetBoneIndex(n) return joints[n] and 1 or -1 end
    function o.mesh:GetSocketLocation(n) local j=joints[n]; return {X=o.head.x+j[1],Y=o.head.y+j[2],Z=o.head.z+j[3]} end
    function o.mesh:GetNumBones() return 0 end
    return o
end
-- Where the eye goes: the centre between both eyes, along the view.
local function eye(f)
    local p,r={x=f.x,y=0,z=0},{x=0,y=0,z=0}
    f.callbacks.on_pre_calculate_stereo_view_offset(nil,nil,nil,p,r)
    return p.x-f.x
end
local function gap(f,o) return math.sqrt((o.head.x-f.x-eye(f))^2+o.head.y^2+o.head.z^2) end
local function about(got,want,slack,what) assert(math.abs(got-want)<=slack,what..': got '..got..', expected about '..want) end

test('the shots of 1 Jan 2027: never nearer than 45 cm to the head, however far behind it the game focuses',function()
    for _,s in ipairs({{27,130,85},{27,88,67},{25.4,88,69},{39.6,264,160},{25.4,98,60},{20.4,138,90}}) do
        local f=shot(s[1],s[2]); local her=somebody(f,'her',s[3],-3,2)
        f:frames(4)
        assert(gap(f,her)>=44.9,string.format('lens %g focus %g: %.0f cm from the head bone',s[1],s[2],gap(f,her)))
        assert(eye(f)>0,'it still comes nearer')
    end
end)
test('a wide lens keeps the 2D size of the person, not of the focus',function()
    local f=shot(50,400); somebody(f,'her',200,0,0); f:frames(4)
    local k=math.tan(math.rad(25))
    about(eye(f),200-200*k^0.75,1,'eye')
end)
test('nobody found: at most 35 % of the way to the focus',function()
    for _,focus in ipairs({130,88,264}) do
        local f=shot(27,focus); f:frames(4); about(eye(f),focus*.35,.5,'focus '..focus)
    end
end)
test('someone far behind the focus is not the person of the shot',function()
    local f=shot(27,130); somebody(f,'passer-by',500,10,0); f:frames(4)
    about(eye(f),130*.35,.5,'eye')
end)
test('a parked party member and a hidden body do not count',function()
    local f=shot(27,130); somebody(f,'parked',60,0,0,{parked=true})
    local ghost=somebody(f,'ghost',60,0,0); ghost.mesh.bVisible=false
    f:frames(4); about(eye(f),130*.35,.5,'eye')
end)
test('over the shoulder: the eye stays behind the one in front',function()
    local f=shot(27,235); local front=somebody(f,'front',75,18,0); somebody(f,'speaker',230,-5,0)
    f:frames(4); assert(gap(f,front)>=44.9,'gap '..gap(f,front)); assert(eye(f)>0)
end)
test('someone beside the camera does not hold it back',function()
    local f=shot(39.6,264); somebody(f,'beside',10,42,0); somebody(f,'speaker',200,0,0)
    f:frames(4); assert(eye(f)>80,'eye '..eye(f))
end)
test('a person who walks up to you moves the eye back; a nodding head does not move it',function()
    local f=shot(27,200); local her=somebody(f,'her',180,0,0); f:frames(10)
    local before=eye(f)
    for i=1,120 do her.head.x=180+3*math.sin(i/6); f:frame(); about(eye(f),before,.01,'nodding, frame '..i) end
    for i=1,120 do her.head.x=180-i; f:frame() end
    f:frames(90); assert(gap(f,her)>=41,'walked up: '..gap(f,her))
end)
test('the game camera coming nearer leaves the same room',function()
    local f=shot(27,130); local her=somebody(f,'her',120,0,0); f:frames(4)
    for _=1,60 do f.x=f.x+1; f:frame() end
    f:frames(90); assert(gap(f,her)>=44,'gap '..gap(f,her))
end)
test('a shot without a focus stays at the game camera',function()
    local f=shot(27,nil); somebody(f,'her',150,0,0); f:frames(4); assert(eye(f)==0)
end)
test('a focus that arrives just after the cut is used with the person there',function()
    local f=shot(27,nil); local her=somebody(f,'her',85,0,0); f.pp.bOverride_DepthOfFieldFocalDistance=true; f.pp.DepthOfFieldFocalDistance=300
    f:frames(2); f.pp.DepthOfFieldFocalDistance=130; f:frames(60)
    assert(gap(f,her)>=44.9,'gap '..gap(f,her))
end)
test('people who came with the cut are found within its first frames, in a crowd too',function()
    local f=shot(27,130); for i=1,300 do f:person('far'..i,{{x=500+i,y=0,z=0}}) end
    local first=somebody(f,'first',300,60,0); f:frames(20)
    f.x=-400; local her=somebody(f,'her',-400+85,0,0); f:frames(120)
    assert(gap(f,her)>=44.9,'gap '..gap(f,her)); assert(first)
end)
test('L3 + Y may come nearer, but not into the face',function()
    local f=shot(27,130); f.values.WuWaControls_StoryNudge='true'; local her=somebody(f,'her',85,0,0); f:frames(3)
    f:pad(); for _=1,300 do f:pad(0x40|0x8000); f:frame() end
    about(gap(f,her),25,1,'gap')
end)
test('with blur on the face stays as sharp as in the flat shot',function()
    local f=shot(27,130); f.values.WuWaStereo_DepthOfField='true'; local her=somebody(f,'her',85,0,0); f:frames(4)
    local face=gap(f,her); local focus=f.pp.DepthOfFieldFocalDistance
    about(1/face-1/focus,1/85-1/130,1e-4,'sharpness of the face')
end)
test('the log names who was found and how much room there was',function()
    local f=shot(27,130); somebody(f,'her',85,0,0); f:frames(3)
    local seen
    for _,line in ipairs(f.logs) do seen=seen or line:match('%[WuWaLens%] shot=1 .*subject=85 %(subject%).*heads=1 %[85/0%] free=40') end
    assert(seen,table.concat(f.logs,'\n'))
end)
test('a new object at the address of a person who left is not taken for them',function()
    local f=shot(27,130); local her=somebody(f,'her',85,0,0); f:frames(4); assert(gap(f,her)>=44.9)
    function her.mesh:GetBoneIndex() return -1 end   -- now a chair; asked for a missing bone, a mesh answers with its own place
    function her.mesh:GetSocketLocation() return {X=60,Y=0,Z=0} end
    her.head={x=900,y=0,z=0}; her.mesh.bones={{x=300,y=0,z=0}}
    f.x=-60; f:frames(60); about(eye(f),130*.35,.5,'eye')
end)
test('a wide shot in between does not cost a new search of everything',function()
    local f=shot(27,130); local reads=0; local list=f.env.uevr.types.UObjectHook.get_objects_by_class
    for i=1,300 do f:person('far'..i,{{x=500+i,y=0,z=0}}) end
    local her=somebody(f,'her',85,0,0); f:frames(4); f.pcm.fov=75; f:frames(30)
    for _,m in ipairs(list({path='Skeletal'})) do local old=getmetatable(m).__index
        getmetatable(m).__index=function(s,k) if k=='Bounds' then reads=reads+1 end return old(s,k) end end
    f.pcm.fov=27; f:frame(); assert(reads<=64*4,'bounds read in the first frame back: '..reads)
    assert(gap(f,her)>=44.9,'gap '..gap(f,her))
end)
print(string.format('Close-up people tests passed: %d', passed))
if #failures>0 then error(#failures..' failed') end
