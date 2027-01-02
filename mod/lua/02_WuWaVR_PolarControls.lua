-- Polar's Xbox layout, with frame-driven camera motion and focus-safe input.
-- No actors, view targets or saved world scale are changed. The optional head-shadow
-- mode owns bounded, non-colliding poseable components and destroys them on exit.
local api, vr, functions = uevr.api, uevr.params.vr, uevr.params.functions
local cb = uevr.sdk.callbacks
local B = {UP=1, DOWN=2, LEFT=4, RIGHT=8, MENU=16, VIEW=32, L3=64, R3=128,
    LB=256, RB=512, A=4096, B=8192, X=16384, Y=32768}
local slots, actions = {}, {}
local holds={} -- per pad: L3 held while shortcuts are on other buttons (process_pad)
local input_source=nil
local selected, selected_at, mode, prior_mode = nil, -100, 0, 0
local input, frame, base, free, owner, mesh_cache = nil, nil, nil, nil, nil, nil
local context_mouse, focused, camera_active = false, false, false
local game_menu = false
-- The controls card the held buttons call up, as last reported to the overlay.
local card_sent = ""
-- First person placing the camera, as last told to the plugin (the diorama keeps its own camera out of it).
local first_person_sent = false
local status, last_error = "Polar controls ready; game camera unchanged.", nil
local mesh_mode, camera_mode, last_pawn, mesh_revision = -1, -1, nil, -1
local camera_late=false
local height_reset_held=false -- L3 + Y + X is down (resets the camera height once)
-- Story camera nudge: the player's offset (cm), the part applied, and whether a story shot is on.
local story={offset=0,applied=0,active=false,shot=0}
local camera_motion=-1
local prior_motion=2
local mono_return=nil -- the view a held R3 entered mono theatre from ("full" or "stereo")
local stick_view_until=-100
local tick_sequence=0
local mesh_checked = -100
local acro_arm_requested=false
local kb_flying=false -- the keyboard and mouse flew the freecam this tick
local collision_cache,collision_report,collision_error=nil,"",nil
local late_anchor_report="not sampled"
local fields = {"wButtons", "bLeftTrigger", "bRightTrigger", "sThumbLX", "sThumbLY", "sThumbRX", "sThumbRY"}
local function get(k) return vr:get_mod_value(k) end
local function enabled(k) local s=get(k); return s=="true" or s=="1" end
local function number(k, fallback, lo, hi)
    local n=tonumber(get(k)); if not n or n~=n then return fallback end
    return math.max(lo, math.min(hi,n))
end
local function now() return number("WuWaControls_Clock",0,0,1e12) end
-- Scene info for recordings (wuwa_scene_log.lua, 1.2.6). Resolved here: UEVR puts this script's folder on
-- package.path only while the top-level chunk runs. Read-only, and idle unless a recording runs.
local scene={recording=false,error=nil,log={tick=function() end,take=function() return nil end,reset=function() end}}
do
    local found,module=pcall(require,"wuwa_scene_log")
    local ready,instance=false,nil
    if found and type(module)=="table" and type(module.new)=="function" then
        ready,instance=pcall(module.new,{api=uevr.api,types=uevr.types})
    end
    if ready and type(instance)=="table" then scene.log=instance
    else functions.log_warn("[WuWaScene] module unavailable: "..tostring(found and instance or module)) end
end
-- The player ID texts: the plugin lists them, wuwa_uid_hide.lua keeps the game from drawing them (1.2.7; every screen
-- since 4.0.0). WuWaPrivacy_Hidden tells the plugin whether that worked, for its note during a recording.
local uid={hide=nil,class=false,look_at=0,error=nil,sent=nil,sent_at=0}
do
    local found,module=pcall(require,"wuwa_uid_hide")
    local ready,instance=false,nil
    if found and type(module)=="table" and type(module.new)=="function" then
        ready,instance=pcall(module.new,{api=uevr.api,log=function(line) functions.log_info("[WuWaUID] "..line) end})
    end
    if ready and type(instance)=="table" then uid.hide=instance
    else functions.log_warn("[WuWaUID] module unavailable: "..tostring(found and instance or module)) end
end
local function set(k,v) vr.set_mod_value(k,tostring(v)) end
local function has(b,mask) return b & mask ~= 0 end
local function motion() return number("WuWaControls_FirstMotion",0,0,3) end
local function follow_animation() return motion()>=2 or (motion()==0 and enabled("WuWaControls_FollowHeadAnimation")) end
local function late_update() return motion()~=0 or enabled("WuWaControls_LateHeadUpdate") or number("WuWaControls_MeshMode",4,0,4)==4 end
local function axis(v) return math.abs(v)<8000 and 0 or v/32768 end
local function copy(p) local q={}; for _,k in ipairs(fields) do q[k]=p[k] end; return q end
local function neutral(p)
    return p.wButtons==0 and p.bLeftTrigger<30 and p.bRightTrigger<30 and
        axis(p.sThumbLX)==0 and axis(p.sThumbLY)==0 and axis(p.sThumbRX)==0 and axis(p.sThumbRY)==0
end
local function zero_pad(p) for _,k in ipairs(fields) do p[k]=0 end end
local function adjusting() return enabled("WuWaControls_AdjustMode") and enabled("WuWaControls_MouseAssist") end
local function utility_held(p)
    return p and enabled("WuWaControls_MouseAssist") and not adjusting() and
        has(p.wButtons,B.LB) and has(p.wButtons,B.R3) and not has(p.wButtons,B.L3)
end
local function point(p) return {x=p.x or p.X,y=p.y or p.Y,z=p.z or p.Z} end
local function valid(p)
    return p and type(p.x)=="number" and type(p.y)=="number" and type(p.z)=="number" and
        p.x==p.x and p.y==p.y and p.z==p.z and math.abs(p.x)<1e10 and math.abs(p.y)<1e10 and math.abs(p.z)<1e10
end
local function emit(p,utility,recenter,screenshot)
    functions.dispatch_custom_event("WuWaControls.Input.v1",json.dump_string({
        mouse=p~=nil and not has(p.wButtons,B.L3) and enabled("WuWaControls_MouseAssist") and
            (adjusting() or utility or (context_mouse and enabled("WuWaControls_AutoMouseMenus"))), utility=utility==true,
        buttons=p and p.wButtons or 0,x=p and p.sThumbLX or 0,y=p and p.sThumbLY or 0,
        menu=game_menu,recenter=recenter==true,screenshot=screenshot==true,status=status}))
end
local function alive(object)
    if not object then return false end
    local ok,value=pcall(function() return api:to_uobject(object:get_address()) end)
    return ok and value~=nil
end
local function has_function(object,name)
    return object and object:get_class():find_function(name)~=nil
end
local function destroy_shadow(entry)
    if entry.proxy and alive(entry.proxy) then
        pcall(function() entry.proxy:K2_DestroyComponent(entry.proxy) end)
    end
    entry.proxy=nil
    -- CastShadow belongs to the component, unlike the head-bone binding. A
    -- character can replace its asset on that same component; leaving our
    -- false flag there would make the incoming character permanently ineligible.
    if entry.shadow_cast~=nil and alive(entry.mesh) and entry.mesh.CastShadow==false then
        pcall(function() entry.mesh:SetCastShadow(entry.shadow_cast) end)
    end
    entry.shadow_cast=nil
end
local function restore_mesh()
    if not owner then return end
    local saved=owner; owner=nil
    for _,entry in ipairs(saved) do
        destroy_shadow(entry)
        if alive(entry.mesh) then
            local ok,err=pcall(function()
                -- Never unhide a replacement skeleton that reused the same component.
                if entry.bone and entry.asset and entry.mesh.SkeletalMesh~=entry.asset then return end
                if entry.bone then
                    if not entry.was_hidden then entry.mesh:UnHideBoneByName(entry.bone) end
                else
                    if entry.mesh.bHiddenInGame==true then entry.mesh:SetHiddenInGame(entry.was_hidden,false) end
                    for name,value in pairs(entry.properties or {}) do entry.mesh[name]=value end
                end
            end)
            if not ok then functions.log_warn("WuWaControls visibility restore: "..tostring(err)) end
        end
    end
end
local function shadow_caster(mesh)
    return mesh:get_class():find_property("CastShadow") and mesh.CastShadow==true and
        not mesh.bHiddenInGame and (not mesh:get_class():find_property("bVisible") or mesh.bVisible==true)
end
local function update_head_shadow(entry,pawn)
    local source=entry.mesh
    -- Character swaps often reveal/enable the new component after binding it.
    -- Re-evaluate readiness instead of freezing its transitional flags forever.
    -- With a live copy, CastShadow=false is our own replacement write.
    local visible=not source.bHiddenInGame and
        (not source:get_class():find_property("bVisible") or source.bVisible==true)
    local eligible=visible and not entry.was_hidden and
        (entry.shadow_cast==true or shadow_caster(source))
    if not eligible then
        if entry.proxy then destroy_shadow(entry) end
        entry.shadow_ready=false
        return
    end
    if not entry.shadow_ready then
        entry.shadow_ready=true; entry.shadow_retry=nil; entry.shadow_attempts=0
    end
    if entry.shadow_retry and now()<entry.shadow_retry then return end
    local ok,err=pcall(function()
        if not entry.proxy then
            local klass=api:find_uobject("Class /Script/Engine.PoseableMeshComponent")
            assert(klass and has_function(pawn,"FinishAddComponent"),"Poseable shadow components unavailable")
            local template=klass:get_class_default_object()
            -- Check destruction before allocating an owned engine component.
            for _,name in ipairs({"K2_DestroyComponent","SetSkeletalMesh","CopyPoseFromSkeletalComponent","SetHiddenInGame",
                "SetCollisionEnabled","SetGenerateOverlapEvents","SetMaterial","GetNumBones","K2_SetWorldTransform","SetCastShadow"}) do
                assert(has_function(template,name),"Shadow component missing "..name)
            end
            assert(template:get_class():find_property("bCastHiddenShadow"),"Hidden shadow unsupported")
            for _,name in ipairs({"K2_GetComponentToWorld","GetNumBones","GetNumMaterials","GetMaterial","SetCastShadow"}) do
                assert(has_function(source,name),"Shadow source missing "..name)
            end
            local proxy=api:add_component_by_class(pawn,klass,true)
            assert(proxy and alive(proxy),"Shadow component creation failed")
            entry.proxy=proxy
            for _,name in ipairs({"K2_DestroyComponent","SetSkeletalMesh","CopyPoseFromSkeletalComponent","SetHiddenInGame",
                "SetCollisionEnabled","SetGenerateOverlapEvents","SetMaterial","GetNumBones","K2_SetWorldTransform","SetCastShadow"}) do
                assert(has_function(proxy,name),"Shadow component missing "..name)
            end
            assert(proxy:get_class():find_property("bCastHiddenShadow"),"Hidden shadow unsupported")
            proxy:SetHiddenInGame(true,false)
            proxy:SetCollisionEnabled(0); proxy:SetGenerateOverlapEvents(false)
            proxy:SetSkeletalMesh(entry.asset,false)
            assert(proxy:GetNumBones()==source:GetNumBones() and source:GetNumBones()>0,"Shadow skeleton mismatch")
            local count=source:GetNumMaterials(); assert(count>=0 and count<=64,"Unsupported material count")
            for i=0,count-1 do proxy:SetMaterial(i,source:GetMaterial(i)) end
            for _,name in ipairs({"bCastDynamicShadow","bCastStaticShadow","bCastInsetShadow","bCastContactShadow","bCastFarShadow"}) do
                if source:get_class():find_property(name) and proxy:get_class():find_property(name) then proxy[name]=source[name] end
            end
            proxy.bCastHiddenShadow=true
            pawn:FinishAddComponent(proxy,true,source:K2_GetComponentToWorld())
            proxy:SetCastShadow(true)
        end
        assert(alive(entry.proxy),"Shadow component disappeared")
        entry.proxy:K2_SetWorldTransform(source:K2_GetComponentToWorld(),false,{},true)
        entry.proxy:CopyPoseFromSkeletalComponent(source)
        -- Replace this source's shadow, never turn on an unused equipment rig.
        if entry.shadow_cast==nil then entry.shadow_cast=source.CastShadow end
        source:SetCastShadow(false)
    end)
    if not ok then
        destroy_shadow(entry)
        entry.shadow_attempts=math.min((entry.shadow_attempts or 0)+1,6)
        entry.shadow_retry=now()+0.25*2^(entry.shadow_attempts-1)
        if entry.shadow_error~=tostring(err) then
            functions.log_warn("WuWaControls head shadow waiting; automatic retry: "..tostring(err))
        end
        entry.shadow_error=tostring(err)
    else
        entry.shadow_error=nil; entry.shadow_retry=nil; entry.shadow_attempts=0
    end
end
local head_names={"Head","head","Bip001 Head","Bip001_Head","Bip001Head","Bip01_Head","Head_M"}
local function head_bone(mesh,lib)
    if not has_function(mesh,"GetBoneIndex") or not has_function(mesh,"GetSocketLocation") then return end
    for _,name in ipairs(head_names) do
        local bone=lib:Conv_StringToName(name)
        if mesh:GetBoneIndex(bone)>=0 then return bone,name end
    end
    -- Namespaced rigs are discovered once, not scanned in the render/input callbacks.
    -- Deliberately exclude head-end, cloth and other similarly named helper bones.
    if has_function(mesh,"GetNumBones") and has_function(mesh,"GetBoneName") then
        for i=0,math.min(mesh:GetNumBones(),1024)-1 do
            local bone=mesh:GetBoneName(i)
            local name=bone:to_string()
            local tail=name:match("([^:|]+)$") or name
            local canonical=tail:lower():gsub("[%s_]","")
            if canonical=="head" or canonical=="headm" or canonical=="bip001head" or canonical=="bip01head" then
                return bone,name
            end
        end
    end
end
local function character_mesh(pawn)
    local mesh=pawn:get_class():find_property("Mesh") and pawn.Mesh or nil
    if not mesh or not alive(mesh) then return end
    return mesh,mesh:get_class():find_property("SkeletalMesh") and mesh.SkeletalMesh or nil
end
local function matches_rig(info,main,asset)
    return info and info.character_mesh==main and info.character_asset==asset and
        (not info.mesh or alive(info.mesh)) and
        (not info.primary or not info.primary.asset or info.mesh.SkeletalMesh==info.primary.asset)
end
local function find_mesh(pawn)
    local t=now()
    local previous=mesh_cache and mesh_cache.pawn==pawn and mesh_cache or nil
    local main,main_asset=character_mesh(pawn)
    -- Accessory discovery can be throttled. The Character's active mesh cannot:
    -- during a swap its previous component may remain a valid, live UObject.
    if matches_rig(previous,main,main_asset) and t-previous.checked<1 then return previous end
    local next_cache={pawn=pawn,checked=t,entries={},revision=(previous and previous.revision or 0)+1,
        character_mesh=main,character_asset=main_asset}
    local klass=api:find_uobject("Class /Script/Engine.SkeletalMeshComponent")
    local lib=api:find_uobject("Class /Script/Engine.KismetStringLibrary")
    if not klass or not lib then mesh_cache=next_cache; return next_cache end
    lib=lib:get_class_default_object(); local meshes,seen={},{}
    local function add(mesh)
        if mesh and alive(mesh) and not seen[mesh:get_address()] and #meshes<32 then
            seen[mesh:get_address()]=true; meshes[#meshes+1]=mesh
        end
    end
    -- Prefer the Character's main mesh over an auxiliary face/hair component.
    add(main)
    local all
    if has_function(pawn,"K2_GetComponentsByClass") then all=pawn:K2_GetComponentsByClass(klass)
    elseif has_function(pawn,"GetComponentsByClass") then all=pawn:GetComponentsByClass(klass) end
    for _,mesh in ipairs(all or {}) do add(mesh) end
    if #meshes==0 and has_function(pawn,"GetComponentByClass") then add(pawn:GetComponentByClass(klass)) end
    for _,mesh in ipairs(meshes) do
        local asset=mesh:get_class():find_property("SkeletalMesh") and mesh.SkeletalMesh or nil
        local entry
        for _,old in ipairs(previous and previous.entries or {}) do
            if old.mesh==mesh and old.asset==asset then entry=old; break end
        end
        if not entry then
            local bone,name=head_bone(mesh,lib)
            entry={mesh=mesh,asset=asset,bone=bone,name=name}
        end
        next_cache.entries[#next_cache.entries+1]=entry
        if entry.bone and not next_cache.mesh then
            next_cache.mesh=mesh; next_cache.bone=entry.bone; next_cache.name=entry.name
            next_cache.primary=entry
        end
    end
    if not next_cache.mesh then next_cache.mesh=meshes[1] end
    local same=previous and #previous.entries==#next_cache.entries
    if same then for i,entry in ipairs(next_cache.entries) do if entry~=previous.entries[i] then same=false; break end end end
    if previous and next_cache.primary and next_cache.primary==previous.primary then
        next_cache.anchor=previous.anchor; next_cache.parent_anchor=previous.parent_anchor
        next_cache.rotation_reference=previous.rotation_reference
        next_cache.look_blend=previous.look_blend
    end
    if same then
        next_cache.revision=previous.revision
    else
        restore_mesh(); mesh_mode=-1
    end
    mesh_cache=next_cache
    return mesh_cache
end
local function update_mesh(pawn,after_animation)
    local choice=number("WuWaControls_MeshMode",4,0,4)
    if mode~=3 or not camera_active or context_mouse then restore_mesh(); mesh_mode=-1; return end
    local info=find_mesh(pawn)
    if camera_late and (choice==2 or choice==4) and not info.anchor then
        -- Hiding a bone can collapse its socket. Keep it available until a
        -- post-simulation sample has established the camera/parent offset.
        restore_mesh(); mesh_mode=-1
        status="First person: waiting for a visible head pose before drawing; head not hidden yet."
        return
    end
    local changed=mesh_mode~=choice or mesh_revision~=info.revision or (choice~=0 and not owner)
    if choice~=4 and not changed and now()-mesh_checked<0.5 then return end
    mesh_checked=now()
    if changed then restore_mesh(); mesh_mode=choice; mesh_revision=info.revision end
    if choice==0 then status="First person: entire character visible. "..(info.anchor_report or "anchor=unmeasured"); return end
    if changed then
        owner={}
        for _,entry in ipairs(info.entries) do
            local mesh=entry.mesh
            if alive(mesh) then
                if (choice==1 or choice==3) and mesh:get_class():find_property("bHiddenInGame") and has_function(mesh,"SetHiddenInGame") then
                    local saved={mesh=mesh,asset=entry.asset,was_hidden=mesh.bHiddenInGame,properties={}}
                    if choice==3 then
                        -- Hiding the component leaves its head bones intact.
                        -- Bone-scale hiding cannot cast a complete head shadow.
                        -- Preserve the game's caster selection. Enabling CastShadow
                        -- on every attached rig also revives unused wing/effect rigs.
                        for name,value in pairs(shadow_caster(mesh) and
                            {bCastHiddenShadow=true,VisibilityBasedAnimTickOption=0,bEnableUpdateRateOptimizations=false} or {}) do
                            if mesh:get_class():find_property(name) then
                                saved.properties[name]=mesh[name]
                            end
                        end
                    end
                    owner[#owner+1]=saved
                elseif (choice==2 or choice==4) and entry.bone and has_function(mesh,"IsBoneHiddenByName") and
                    has_function(mesh,"HideBoneByName") and has_function(mesh,"UnHideBoneByName") then
                    owner[#owner+1]={mesh=mesh,asset=entry.asset,bone=entry.bone,was_hidden=mesh:IsBoneHiddenByName(entry.bone)}
                end
            end
        end
    end
    local verified=0
    for _,saved in ipairs(owner or {}) do
        local mesh=saved.mesh
        if alive(mesh) and (not saved.asset or mesh.SkeletalMesh==saved.asset) then
            if saved.bone then
                -- If the game reveals a previously hidden bone during a swap,
                -- only then may this mode take ownership of hiding it again.
                if saved.was_hidden and not mesh:IsBoneHiddenByName(saved.bone) then saved.was_hidden=false end
                if choice==4 and after_animation then update_head_shadow(saved,pawn) end
                if not mesh:IsBoneHiddenByName(saved.bone) then mesh:HideBoneByName(saved.bone,0) end
                if mesh:IsBoneHiddenByName(saved.bone) then verified=verified+1 end
            else
                if choice==3 then
                    for name,_ in pairs(saved.properties) do
                        mesh[name]=name=="VisibilityBasedAnimTickOption" and 0 or name~="bEnableUpdateRateOptimizations"
                    end
                end
                if not mesh.bHiddenInGame then mesh:SetHiddenInGame(true,false) end
                if mesh.bHiddenInGame then verified=verified+1 end
            end
        end
    end
    -- Function availability/a successful call is not proof the engine accepted
    -- the change. Recheck at a bounded rate without losing the original state.
    status=(choice==2 or choice==4) and string.format("First person: %d/%d supported head bones report hidden (%d components); body kept. %s",verified,#owner,#info.entries,info.anchor_report or "anchor=unmeasured")
        or string.format("First person: %d/%d skeletal components report hidden. %s",verified,#owner,info.anchor_report or "anchor=unmeasured")
    if #owner==0 then status="First person: no supported mesh/head found; character kept visible. "..(info.anchor_report or "anchor=unmeasured") end
    if choice==3 then status=status.." Full-body hidden shadow requested; visual result unverified." end
    if choice==4 then
        local proxies,errors=0,0
        for _,entry in ipairs(owner or {}) do
            if entry.proxy then proxies=proxies+1 end
            if entry.shadow_error then errors=errors+1 end
        end
        status=status..string.format(" Full-shadow copies: %d; retrying: %d (experimental).",proxies,errors)
    end
    if motion()==3 then status=status.." "..(info.rotation_report or "Animated rotation not sampled yet.") end
end
local function choose_camera(next_mode)
    if next_mode==2 or next_mode==3 then prior_mode=mode==1 and 1 or 0 end
    set("WuWaControls_CameraMode",next_mode)
end
local function toggle_camera(which) choose_camera(mode==which and prior_mode or which) end
local function pawn_yaw(pawn)
    if has_function(pawn,"K2_GetActorRotation") then
        local r=pawn:K2_GetActorRotation()
        return math.rad(r.Yaw or r.yaw or r.y or r.Y or 0)
    end
    return 0
end
local function bone_hidden(mesh,bone)
    return has_function(mesh,"IsBoneHiddenByName") and mesh:IsBoneHiddenByName(bone)
end
local function parent_calibration(info,socket)
    if not has_function(info.mesh,"GetParentBone") or not has_function(info.mesh,"GetSocketTransform") then return end
    local klass=api:find_uobject("Class /Script/Engine.KismetMathLibrary")
    local mathlib=klass and klass:get_class_default_object()
    if not has_function(mathlib,"InverseTransformLocation") or not has_function(mathlib,"TransformLocation") then return end
    local bone=info.bone
    for _=1,8 do
        bone=info.mesh:GetParentBone(bone)
        local name=bone and (type(bone)=="string" and bone or bone:to_string()) or "None"
        if name=="None" or name=="" or info.mesh:GetBoneIndex(bone)<0 then return end
        if not bone_hidden(info.mesh,bone) then
            -- RTS_World=0. Let the engine handle rotation AND scale instead of
            -- assuming a particular character's rig, height or sprint posture.
            local transform=info.mesh:GetSocketTransform(bone,0)
            local offset=transform and mathlib:InverseTransformLocation(transform,socket)
            local p=offset and point(offset)
            if valid(p) then return {bone=bone,name=name,offset=p,mathlib=mathlib} end
            return
        end
    end
end
local function animated_parent(info)
    local anchor=info.parent_anchor
    if not anchor or bone_hidden(info.mesh,anchor.bone) then return end
    if not alive(anchor.mathlib) then return end
    local transform=info.mesh:GetSocketTransform(anchor.bone,0)
    if not transform then return end
    -- Reflected FVector parameters require the full Lua binding. The API's
    -- UEVR_Vector3f wrapper is a distinct type and is rejected by set_property.
    local offset=Vector3f.new(anchor.offset.x,anchor.offset.y,anchor.offset.z)
    local result=anchor.mathlib:TransformLocation(transform,offset)
    return result and point(result)
end
local function first_person_anchor(pawn,pos,known_mesh,allow_calibration)
    local info=known_mesh or find_mesh(pawn)
    local yaw=pawn_yaw(pawn)
    local animated=follow_animation()
    local hidden=info.bone and bone_hidden(info.mesh,info.bone)
    local visibility=number("WuWaControls_MeshMode",4,0,4)
    local hiding_head=visibility==2 or visibility==4 or hidden
    -- HideBoneByName collapses bones; do not use their altered position as a camera anchor.
    if allow_calibration~=false and info.bone and not hidden and (not info.anchor or (animated and not hiding_head)) then
        local socket=info.mesh:GetSocketLocation(info.bone)
        local head=socket and point(socket)
        if valid(head) then
            local dx,dy=head.x-pos.x,head.y-pos.y
            if not info.anchor then
                info.anchor={x=math.cos(yaw)*dx+math.sin(yaw)*dy,
                    y=-math.sin(yaw)*dx+math.cos(yaw)*dy,z=head.z-pos.z}
                functions.log_info(string.format("[WuWaCameraAnchor] pawn=%s mesh=%s head=%s local_xyz=%.1f,%.1f,%.1f",
                    tostring(pawn:get_address()),tostring(info.mesh:get_address()),info.name or "unknown",
                    info.anchor.x,info.anchor.y,info.anchor.z))
                local ok,parent=pcall(parent_calibration,info,socket)
                if ok then info.parent_anchor=parent
                else functions.log_warn("WuWaControls parent calibration unavailable: "..tostring(parent)) end
            end
            if animated and not hiding_head then
                info.anchor_report=string.format("anchor=animated-head xyz=%.1f,%.1f,%.1f",dx,dy,head.z-pos.z)
                return head
            end
        end
    end
    if animated and info.parent_anchor then
        local ok,head=pcall(animated_parent,info)
        if ok and valid(head) then
            info.anchor_report=string.format("anchor=animated-parent:%s xyz=%.1f,%.1f,%.1f",
                info.parent_anchor.name:sub(1,20),head.x-pos.x,head.y-pos.y,head.z-pos.z)
            return head
        end
        if not ok and info.animation_error~=tostring(head) then
            info.animation_error=tostring(head)
            functions.log_warn("WuWaControls animated anchor unavailable: "..info.animation_error)
        end
    end
    if info.anchor then
        local a=info.anchor
        info.anchor_report=string.format("anchor=head:%s xyz=%.1f,%.1f,%.1f",(info.name or "unknown"):sub(1,24),a.x,a.y,a.z)
        if animated then info.anchor_report=info.anchor_report.." (animation unavailable)" end
        pos.x=pos.x+math.cos(yaw)*a.x-math.sin(yaw)*a.y
        pos.y=pos.y+math.sin(yaw)*a.x+math.cos(yaw)*a.y
        pos.z=pos.z+a.z
    else
        pos.z=pos.z+80
        info.anchor_report="anchor=fallback xyz=0,0,80"
        status="First person: no verified head anchor; using adjustable pawn-height fallback."
    end
    return pos
end

local function choose_input_source(source)
    if input_source~=source then
        input_source=source; slots={}; holds={}; actions={}; selected=nil; input=nil
    end
end
-- Shortcuts on other buttons (4.0.2, utility/WuWaShortcutKeys.hpp). Everything below knows each shortcut by the button it
-- shipped with. While L3 is held, the buttons that were moved are handed to it under those names, and what it leaves for
-- the game goes back under their own. With nothing moved, none of this runs.
local PLACES={{bit=B.A},{bit=B.B},{bit=B.LB},{bit=B.RB},{trigger="bLeftTrigger"},{trigger="bRightTrigger"},{bit=B.VIEW},{bit=B.MENU},{bit=B.DOWN}}
local PLACE_BITS=B.A|B.B|B.LB|B.RB|B.VIEW|B.MENU|B.DOWN
local moved={raw="",to=nil}
local function moved_buttons()
    local raw=get("WuWaControls_PadMap") or ""
    if raw==moved.raw then return moved.to end
    moved.raw=raw; moved.to=nil
    local to,count={},0
    for one in raw:gmatch("[^,]+") do
        local place=math.tointeger(tonumber(one))
        count=count+1
        if not place or place<0 or place>=#PLACES or count>#PLACES or to[place+1] then return nil end
        to[place+1]=count -- the button at this place: the shortcut that shipped on place `count`
    end
    if count==#PLACES then moved.to=to end
    return moved.to
end
local function shortcuts_off()
    return not enabled("WuWaControls_Enabled") or not enabled("WuWaControls_Focused") or
        enabled("VR_WuWaGamepadPassthrough") or functions.is_drawing_ui()
end
-- shown: the buttons as they are really held, for the controls card.
local function process_shortcuts(index,state,result,shown)
    -- New native callback provides a value copy of the result, avoiding a raw
    -- pointer read. A disconnected pad's undefined state must never be consumed.
    if result~=0 or not state then
        slots[index]=nil
        if selected==index then input=nil; selected=nil; actions={} end
        return
    end
    local p=copy(state.Gamepad)
    shown=shown or p
    if shortcuts_off() then
        slots={}; actions={}; selected=nil; input=nil; return
    end
    local t=now()
    local s=slots[index] or {previous=0,armed=false,tap_l=-100,tap_r=-100,tap_rt=-100,adjust_seen=false}
    slots[index]=s
    if not s.armed then
        s.armed=neutral(p); s.previous=p.wButtons
        s.adjust_seen=adjusting()
        if s.armed and (selected==nil or selected==index) then input={pad=p,at=t} end
        if adjusting() and not (has(p.wButtons,B.L3) and has(p.wButtons,B.R3)) then zero_pad(state.Gamepad) end
        return
    end
    if selected~=index then
        if neutral(p) then return end
        if selected~=nil and t-selected_at<1 then return end
        actions={}; selected=index
    end
    if not neutral(p) then selected_at=t end
    input={pad=p,at=t}
    local b,previous=p.wButtons,s.previous
    local rising=b & (~previous)
    local l3,r3,lb=has(b,B.L3),has(b,B.R3),has(b,B.LB)
    -- Controls cards: L3 held first, or both triggers fully held first, for half
    -- a second calls up its card, which stays while that hold lasts and lights
    -- the buttons pressed meanwhile. Only shown; no input is consumed for it.
    local lt_down,rt_down=p.bLeftTrigger>=30,p.bRightTrigger>=30
    if not l3 then s.l3_at=nil
    elseif not s.l3_at and not s.trig_at and not lt_down and not rt_down then s.l3_at=t end
    if not lt_down or not rt_down then s.trig_at=nil
    elseif not s.trig_at and not s.l3_at and not l3 and not r3 and p.bLeftTrigger>=180 and p.bRightTrigger>=180 then s.trig_at=t end
    local card=(s.l3_at and t-s.l3_at>=0.5 and "l3") or (s.trig_at and t-s.trig_at>=0.5 and "views") or nil
    -- A long hold is not a click: it never counts toward double L3.
    if card=="l3" then s.lone_l=false end
    s.card=card and string.format("%s:%d:%d:%d",card,shown.wButtons,shown.bLeftTrigger>=30 and 1 or 0,
        shown.bRightTrigger>=30 and 1 or 0) or nil
    s.card_at=t
    if l3 and r3 then
        actions.view=nil
        if s.view_chord then s.view_chord="cancelled" end
        s.mono_ready=nil
        s.tap_l=-100; s.tap_r=-100; s.lone_l=false; s.lone_r=false; s.previous=b; input=nil; return
    end
    local adjust=adjusting()
    if s.adjust_seen~=adjust then s.adjust_seen=adjust; s.adjust_wait=true end
    -- Enter/leave only after all controls are released. This also protects
    -- menu-click/game-action transitions and a checkbox changed in UEVR.
    if s.adjust_wait or actions.adjust then
        s.mono_ready=nil; actions.view=nil
        input=nil; zero_pad(state.Gamepad); s.previous=b
        if neutral(p) and not actions.adjust then s.adjust_wait=false; input={pad=p,at=t} end
        return
    end
    if l3 and lb and (previous&(B.L3|B.LB))~=(B.L3|B.LB) and enabled("WuWaControls_MouseAssist") then
        actions.adjust=true; s.adjust_wait=true; s.lone_l=false; s.lone_r=false
        input=nil; zero_pad(state.Gamepad); s.previous=b; return
    end
    -- Test 16: both triggers fully held first, then Y: hide characters at your eyes
    -- on / off. A Y already held for the game never starts it. Like the view
    -- shortcuts it keeps Y and both triggers from the game until all three are up.
    if s.y_chord or (not s.view_chord and not adjust and not l3 and not r3 and has(rising,B.Y) and
        s.trig_at and s.trig_at<t and p.bLeftTrigger>=180 and p.bRightTrigger>=180) then
        if not s.y_chord then
            s.y_chord=true
            if b==B.Y then actions.view={kind="hide_near",slot=index,at=t} end
        end
        state.Gamepad.wButtons=b & (~B.Y)
        state.Gamepad.bLeftTrigger=0; state.Gamepad.bRightTrigger=0
        if not has(b,B.Y) and p.bLeftTrigger<30 and p.bRightTrigger<30 then s.y_chord=nil end
        s.mono_ready=nil; input=nil; s.previous=b
        return
    end
    -- Mono theatre requires a prior, fresh sample with both full triggers and
    -- neither stick pressed. Simultaneous input or R3-first cannot arm it.
    local mono_ready=s.mono_ready and t>=s.mono_ready and t-s.mono_ready<=0.25
    if not s.view_chord and not adjust and b==0 and p.bLeftTrigger>=180 and p.bRightTrigger>=180 then
        s.mono_ready=t
    else s.mono_ready=nil end
    -- One shared latch owns portal, diorama, stereo-screen hold and mono-theatre
    -- click. A cancelled gesture cannot roll into a different view shortcut.
    -- Reserve its stick and both triggers until all three are released.
    if s.view_chord or (not adjust and ((l3 and (p.bLeftTrigger>=30 or p.bRightTrigger>=30)) or
        (r3 and p.bLeftTrigger>=30 and p.bRightTrigger>=30))) then
        local lt,rt=p.bLeftTrigger,p.bRightTrigger
        if not s.view_chord then
            s.view_owner=r3 and "mono" or "left"
            s.view_chord=(b==B.R3 and lt>=180 and rt>=180 and mono_ready and has(rising,B.R3)) and "mono" or
                (b==B.L3 and lt>=30 and rt<30) and "portal" or
                (b==B.L3 and rt>=30 and lt<30) and "diorama" or
                (b==B.L3 and lt>=30 and rt>=30) and "screen" or "cancelled"
        end
        s.mono_ready=nil
        -- UObject/cursor reads stay on the engine tick; it validates queued
        -- requests against the current menu state before applying them.
        local menu=game_menu or enabled("WuWaControls_NativeMenu")
        local stick=s.view_owner=="mono" and B.R3 or B.L3
        if (has(b,stick) and b~=stick) or
            (s.view_chord~="screen" and s.view_chord~="mono" and lt>=30 and rt>=30) or
            (s.view_chord=="diorama" and menu) then
            s.view_chord="cancelled"; actions.view=nil
        end
        s.lone_l=false; s.lone_r=false; s.tap_l=-100; s.tap_r=-100; actions.freecam=nil
        s.rt=false; s.tap_rt=-100; s.turbo=false
        local trigger=s.view_chord=="portal" and lt or s.view_chord=="diorama" and rt or 0
        local fire=l3 and trigger>=180
        local kind=s.view_chord
        -- Test 3i: each stick has a click and a hold. A click fires when the
        -- stick is released with both triggers still held.
        -- R3 (test 17k): click toggles full VR / stereo screen, hold 0.8 s
        -- toggles mono theatre (and back to the view before it). With both
        -- triggers still held, R3 can be clicked or held again and again.
        -- L3: click for blur on / off, hold 0.8 s for the stereo screen.
        if s.view_chord=="mono" or s.view_chord=="screen" then
            local stick_down=s.view_chord=="mono" and r3 or (s.view_chord=="screen" and l3)
            -- Continuous input is required: a polling pause, clock reversal or
            -- trigger drop cannot finish an old hold or click.
            local interrupted=lt<30 or rt<30 or (s.view_hold_at and (lt<180 or rt<180)) or
                (s.view_sample_at and (t<s.view_sample_at or t-s.view_sample_at>0.25))
            fire=false
            if interrupted then s.view_chord="cancelled"; actions.view=nil
            else
                s.view_sample_at=t
                if stick_down then
                    if lt>=180 and rt>=180 then
                        s.view_hold_at=s.view_hold_at or t
                        if t-s.view_hold_at>=0.8 then fire=true; kind=s.view_chord=="mono" and "mono_hold" or "screen" end
                    end
                elseif s.view_hold_at and not s.view_fired then
                    fire=true; kind=s.view_chord=="mono" and "toggle" or "blur"
                    -- R3 re-arms at once: the next press (triggers still held) is a new click or hold.
                    if s.view_chord=="mono" then s.view_hold_at=nil; s.view_rearm=true end
                elseif s.view_chord=="mono" and s.view_hold_at then
                    -- R3 released after its hold fired: ready for the next one.
                    s.view_hold_at=nil; s.view_fired=false
                end
            end
        end
        if fire and not s.view_fired then
            actions.view={kind=kind,slot=index,at=t}; s.view_fired=true
        end
        if s.view_rearm then s.view_fired=false; s.view_rearm=nil end
        state.Gamepad.wButtons=b & (~stick)
        state.Gamepad.bLeftTrigger=0; state.Gamepad.bRightTrigger=0
        input=nil; s.previous=b
        if (s.view_owner=="mono" and neutral(p)) or
            (s.view_owner~="mono" and not l3 and lt<30 and rt<30) then
            s.view_chord=nil; s.view_owner=nil; s.view_fired=false; s.view_hold_at=nil; s.view_sample_at=nil
        end
        return
    end
    if has(rising,B.L3) then s.lone_l=(b==B.L3) end
    if has(rising,B.R3) then s.lone_r=(b==B.R3) end
    if l3 and b~=B.L3 then s.lone_l=false end
    if r3 and b~=B.R3 then s.lone_r=false end
    local function tap(button,key,lone,action)
        if has(previous,button) and not has(b,button) and s[lone] and b==0 then
            if t-s[key]<=0.3 then actions[action]=true; s[key]=-100 else s[key]=t end
            s[lone]=false
        end
    end
    tap(B.L3,"tap_l","lone_l","screenshot"); tap(B.R3,"tap_r","lone_r","freecam")
    local consumed=0
    if l3 then
        for button,action in pairs({[B.A]="recenter",[B.B]="hud",[B.VIEW]="firstperson",[B.MENU]="sheet",[B.RB]="fixed"}) do
            if has(b,button) then consumed=consumed|B.L3|button; if has(rising,button) then actions[action]=true end end
        end
        -- Y / X move the camera up / down in first person and the fixed camera.
        -- In the game camera they do nothing, but L3 + Y / X still never reach the game.
        if (mode==1 or mode==3) and not context_mouse then consumed=consumed|(b&(B.L3|B.Y|B.X))
        -- In story shots they nudge the camera (story.input), cursor shown or not.
        elseif (not context_mouse or story.active) and has(b,B.Y|B.X) then consumed=consumed|B.L3|(b&(B.Y|B.X)) end
        if mode==3 and not context_mouse and not adjust and has(b,B.DOWN) then
            consumed=consumed|B.L3|B.DOWN
            if (previous&(B.L3|B.DOWN))~=(B.L3|B.DOWN) then actions.motion=true end
        end
    end
    local force=utility_held(p)
    if mode==2 and not adjust and not context_mouse and not force then
        if p.bRightTrigger>=30 and not s.rt then
            s.turbo=t-s.tap_rt<=0.3; s.tap_rt=t
        end
        s.rt=p.bRightTrigger>=30; if not s.rt then s.turbo=false end
        input.turbo=s.turbo
        state.Gamepad.sThumbLX=0; state.Gamepad.sThumbLY=0; state.Gamepad.sThumbRX=0; state.Gamepad.sThumbRY=0
        state.Gamepad.bLeftTrigger=0; state.Gamepad.bRightTrigger=0
        consumed=consumed|B.LB
        local style=number("WuWaControls_FreeStyle",0,0,3)
        if style==2 or style==3 then consumed=consumed|B.RB end
        if style==3 and b==B.RB and has(rising,B.RB) then actions.acro_arm=true end
    elseif mode==1 and lb and not context_mouse and not adjust and not force then
        if p.bLeftTrigger>=30 or p.bRightTrigger>=30 then
            consumed=consumed|B.LB; state.Gamepad.bLeftTrigger=0; state.Gamepad.bRightTrigger=0
        end
    end
    if adjust then
        zero_pad(state.Gamepad); consumed=0xffff
    elseif (context_mouse and enabled("WuWaControls_AutoMouseMenus") or force) and enabled("WuWaControls_MouseAssist") then
        state.Gamepad.sThumbLX=0; state.Gamepad.sThumbLY=0
        consumed=consumed|B.A|B.B|B.X|B.UP|B.DOWN|B.LEFT|B.RIGHT
        if force then consumed=consumed|B.LB|B.R3 end
    elseif enabled("WuWaControls_PolarWalk") and mode~=2 and not context_mouse and not has(b,B.RB) then
        local length=math.sqrt(p.sThumbLX^2+p.sThumbLY^2)
        if length>12000 then state.Gamepad.sThumbLX=math.floor(p.sThumbLX/length*12000); state.Gamepad.sThumbLY=math.floor(p.sThumbLY/length*12000) end
    end
    state.Gamepad.wButtons=b & (~consumed)
    s.previous=b
end

local function process_pad(index,state,result)
    local to=moved_buttons()
    local h=holds[index]
    if result~=0 or not state or (not to and not h) or shortcuts_off() then -- then every button is the game's
        holds[index]=nil; return process_shortcuts(index,state,result)
    end
    local g=state.Gamepad
    local raw,l3=copy(g),has(g.wButtons,B.L3)
    local function held(i) local one=PLACES[i]; return one.bit and has(raw.wButtons,one.bit) or one.trigger and raw[one.trigger]>=30 end
    if not h then h={l3=false,on=false,first={},over={},pulled={},was={}}; holds[index]=h end
    if l3 and not h.l3 then
        -- With both triggers down already this L3 belongs to them (blur, the stereo screen). A moved button that was down
        -- before L3 is the game's: no shortcut, and as with the shipped ones the game gets it again once L3 is up. One that
        -- was not moved goes through as ever, and one pressed together with L3 is a shortcut.
        h.on=to~=nil and not (held(5) and held(6)); h.first={}; h.pulled={}
        if h.on then
            for i=1,#PLACES do
                h.first[i]=held(i) and h.was[i] and to[i]~=i and not (PLACES[i].trigger and PLACES[to[i]].trigger) or nil
            end
        end
    elseif h.l3 and not l3 then
        -- A moved one pressed for a shortcut and still down when L3 comes up reaches nothing until it is let go.
        if h.on then
            local s=slots[index]
            for i=1,#PLACES do
                if held(i) and h.was[i] and not h.first[i] and not (to and to[i]==i) then h.over[i]=true
                elseif h.first[i] and held(i) and s and PLACES[i].bit then s.previous=s.previous|PLACES[i].bit end -- back, not pressed anew
            end
        end
        h.on=false
    end
    h.l3=l3
    local waiting=false
    for i=1,#PLACES do
        h.was[i]=held(i)
        if not h.was[i] then h.first[i]=nil; h.over[i]=nil; h.pulled[i]=nil elseif h.over[i] then waiting=true end
    end
    if not (h.on and to) and not waiting then
        if not to then holds[index]=nil end
        return process_shortcuts(index,state,result)
    end
    local buttons=raw.wButtons&~PLACE_BITS
    local triggers={bLeftTrigger=0,bRightTrigger=0}
    local as={} -- the place each held button is handed over as; none: it reaches neither the shortcuts nor the game
    for i=1,#PLACES do
        local from=PLACES[i]
        if held(i) and not h.over[i] and not h.first[i] then
            local place=h.on and to and to[i] or i
            local target=PLACES[place]
            if target.trigger then
                as[i]=place; triggers[target.trigger]=from.trigger and raw[from.trigger] or 255
            else
                -- A trigger in a button's place counts once it is pulled well in, until it is let go.
                if from.trigger and h.on and raw[from.trigger]>=180 then h.pulled[i]=true end
                if from.bit or not h.on or h.pulled[i] then as[i]=place; buttons=buttons|target.bit end
            end
        end
    end
    g.wButtons=buttons; g.bLeftTrigger=triggers.bLeftTrigger; g.bRightTrigger=triggers.bRightTrigger
    process_shortcuts(index,state,result,raw)
    -- L3 with a button kept back was no click of L3 alone.
    if h.on and slots[index] then for i=1,#PLACES do if held(i) and not as[i] then slots[index].lone_l=false end end end
    local left={wButtons=g.wButtons,bLeftTrigger=g.bLeftTrigger,bRightTrigger=g.bRightTrigger}
    buttons=left.wButtons&~PLACE_BITS; triggers.bLeftTrigger=0; triggers.bRightTrigger=0
    for i,place in pairs(as) do
        local target,from=PLACES[place],PLACES[i]
        if target.bit and has(left.wButtons,target.bit) or target.trigger and left[target.trigger]>=30 then
            if from.bit then buttons=buttons|from.bit else triggers[from.trigger]=raw[from.trigger] end
        end
    end
    g.wButtons=buttons; g.bLeftTrigger=triggers.bLeftTrigger; g.bRightTrigger=triggers.bRightTrigger
end

-- Keyboard and mouse (1.2.7, utility/WuWaKeyboard.hpp): the plugin owns the keys. With the VR key held
-- (` by default) it carries out most shortcuts itself and counts the camera ones for this script, which keeps
-- the camera to go back to; in freecam it reports the flight keys and the mouse movement it kept from the game.
local kb={gen=nil,counts=nil,mx=0,my=0,dx=0,dy=0,flags=0,keys=0,shift=false,shift_at=-100,turbo=false,throttle=0}
local KB={forward=1,left=2,back=4,right=8,up=16,down=32,fast=64}
local function read_keyboard()
    local raw=get("WuWaControls_Keyboard") or ""
    local f={raw:match("^kb1,(%d+),(%d+),(%d+),(-?%d+),(-?%d+),(%d+),(%d+),(%d+),(%d+)$")}
    kb.dx,kb.dy=0,0
    if #f~=9 then kb.flags=0; kb.keys=0; kb.gen=nil; return end
    for i=1,9 do f[i]=math.tointeger(tonumber(f[i])) or 0 end
    local counts={f[6],f[7],f[8],f[9]}
    -- A new generation (focus came back): resync without acting on what was counted before.
    if kb.gen~=f[1] or not kb.counts then
        kb.gen=f[1]; kb.counts=counts; kb.mx=f[4]; kb.my=f[5]
    else
        for i,name in ipairs({"freecam","firstperson","fixed","motion"}) do
            if counts[i]~=kb.counts[i] then actions[name]=true end
        end
        kb.counts=counts
        kb.dx,kb.dy=f[4]-kb.mx,f[5]-kb.my; kb.mx,kb.my=f[4],f[5]
    end
    kb.flags=f[2]; kb.keys=f[3]
end
-- The flight keys as a pad for this freecam style, and the mouse look in degrees; nil unless the plugin says
-- they fly the freecam now (the VR key held pauses flight, as L3 does).
local function keyboard_pad(style,t,delta)
    if kb.flags&2==0 or kb.flags&1~=0 then kb.shift=false; kb.turbo=false; return nil end
    local function on(bit) return kb.keys&bit~=0 end
    -- Shift twice within 0.3 s: turbo while held, as double RT; in acro a Shift press arms, as RB does.
    local shift=on(KB.fast)
    if shift and not kb.shift then
        kb.turbo=t-kb.shift_at<=0.3; kb.shift_at=t
        if style==3 then acro_arm_requested=true end
    end
    kb.shift=shift
    if not shift then kb.turbo=false end
    local pad={wButtons=0,bLeftTrigger=0,bRightTrigger=0,sThumbLX=0,sThumbLY=0,sThumbRX=0,sThumbRY=0,turbo=kb.turbo}
    local x=(on(KB.right) and 32767 or 0)-(on(KB.left) and 32767 or 0)
    local y=(on(KB.forward) and 32767 or 0)-(on(KB.back) and 32767 or 0)
    if style==2 then
        -- Plane: W / S speed up / down, A / D yaw, Ctrl brakes, Shift boosts; the mouse pitches and banks.
        pad.sThumbLX=x
        pad.bRightTrigger=on(KB.forward) and 255 or 0; pad.bLeftTrigger=on(KB.back) and 255 or 0
        if on(KB.down) then pad.wButtons=pad.wButtons|B.LB end
        if shift then pad.wButtons=pad.wButtons|B.RB end
    elseif style==3 then
        -- Acro: W / S raise / lower the throttle (it stays where it is left), A / D yaw, Ctrl stops (with
        -- Shift: level and stop); the mouse rolls and pitches.
        kb.throttle=math.max(0,math.min(1,kb.throttle+((on(KB.forward) and 1 or 0)-(on(KB.back) and 1 or 0))*delta*0.8))
        pad.sThumbLX=x
        pad.bRightTrigger=math.floor(kb.throttle*255+0.5)
        if number("WuWaControls_AcroThrottle",0,0,1)==1 then pad.sThumbLY=math.floor(kb.throttle*65535-32768+0.5) end
        if on(KB.down) then pad.wButtons=pad.wButtons|B.LB|(shift and B.RB or 0) end
    else
        -- Polar fly and hover drone: W A S D move, Space / E rise, Ctrl / Q descend, Shift boosts.
        pad.sThumbLX=x; pad.sThumbLY=y
        pad.bLeftTrigger=on(KB.up) and 255 or 0
        pad.bRightTrigger=shift and 255 or 0
        if on(KB.down) then pad.wButtons=pad.wButtons|B.LB end
    end
    -- Mouse up looks up; 1 = 0.05 degrees per mouse count.
    local k=0.05*number("WuWaControls_FreeMouse",1,0.1,5)
    return pad,{x=kb.dx*k,y=kb.dy*k}
end

cb.on_xinput_get_state(function(_,index,state,result)
    -- A real raw XInput poll makes the native HID snapshot unavailable before
    -- this callback. Ignore only VR-generated duplicate input while HID owns
    -- the shortcut route. Switching back requires a neutral sample.
    local ps=get("WuWaControls_PlayStationState") or ""
    if ps:sub(1,6)=="ps-v1," then return end
    if result==0 and state then choose_input_source("xinput") end
    process_pad(index,state,result)
end)

local function poll_playstation()
    local raw=get("WuWaControls_PlayStationState") or ""
    local generation,stamp,buttons,lt,rt,lx,ly,rx,ry=raw:match(
        "^ps%-v1,(%d+),(%d+),(%d+),(%d+),(%d+),(-?%d+),(-?%d+),(-?%d+),(-?%d+)$")
    local values={tonumber(buttons),tonumber(lt),tonumber(rt),tonumber(lx),tonumber(ly),tonumber(rx),tonumber(ry)}
    local valid_report=generation and tonumber(stamp) and now()*1000>=tonumber(stamp) and now()*1000-tonumber(stamp)<=250
    for i,v in ipairs(values) do
        local lo,hi=i==1 and 0 or i<=3 and 0 or -32768,i==1 and 65535 or i<=3 and 255 or 32767
        if v<lo or v>hi then valid_report=false end
    end
    if not valid_report then
        if input_source and input_source:sub(1,3)=="ps:" then
            input_source=nil; slots={}; holds={}; actions={}; selected=nil; input=nil
        end
        return
    end
    choose_input_source("ps:"..generation)
    local pad={}; for i,k in ipairs(fields) do pad[k]=values[i] end
    -- This private copy is never returned to the game. Native HID input cannot
    -- consume the game's buttons; mapped XInput remains the preferred route.
    process_pad(4,{Gamepad=pad},0)
end

-- Camera-only acro dynamics. Sticks command body angular rates; releasing them
-- stops rotation without auto-levelling. No pawn/actor physics are modified.
local function qmul(a,b)
    return {w=a.w*b.w-a.x*b.x-a.y*b.y-a.z*b.z,
        x=a.w*b.x+a.x*b.w+a.y*b.z-a.z*b.y,
        y=a.w*b.y-a.x*b.z+a.y*b.w+a.z*b.x,
        z=a.w*b.z+a.x*b.y-a.y*b.x+a.z*b.w}
end
local function qaxis(x,y,z,angle)
    local s=math.sin(angle/2)
    return {w=math.cos(angle/2),x=x*s,y=y*s,z=z*s}
end
local function attitude(rot)
    return qmul(qmul(qaxis(0,0,1,math.rad(rot.y)),qaxis(0,1,0,-math.rad(rot.x))),qaxis(1,0,0,-math.rad(rot.z)))
end
local function qrotate(q,v)
    local r=qmul(qmul(q,{w=0,x=v.x,y=v.y,z=v.z}),{w=q.w,x=-q.x,y=-q.y,z=-q.z})
    return {x=r.x,y=r.y,z=r.z}
end
local function qangles(q)
    local f=qrotate(q,{x=1,y=0,z=0}); local r=qrotate(q,{x=0,y=1,z=0}); local u=qrotate(q,{x=0,y=0,z=1})
    return {x=math.deg(math.asin(math.max(-1,math.min(1,f.z)))),y=math.deg(math.atan(f.y,f.x)),z=-math.deg(math.atan(r.z,u.z))}
end
local function qinverse(q) return {w=q.w,x=-q.x,y=-q.y,z=-q.z} end
local function qslerp(a,b,t)
    local dot=a.w*b.w+a.x*b.x+a.y*b.y+a.z*b.z
    if dot<0 then b={w=-b.w,x=-b.x,y=-b.y,z=-b.z}; dot=-dot end
    local x,y=1-t,t
    if dot<0.9995 then
        local angle=math.acos(math.min(1,dot)); local s=math.sin(angle)
        x=math.sin((1-t)*angle)/s; y=math.sin(t*angle)/s
    end
    local q={w=a.w*x+b.w*y,x=a.x*x+b.x*y,y=a.y*x+b.y*y,z=a.z*x+b.z*y}
    local len=math.sqrt(q.w*q.w+q.x*q.x+q.y*q.y+q.z*q.z)
    return {w=q.w/len,x=q.x/len,y=q.y/len,z=q.z/len}
end
local function movement_state(pawn)
    -- Reflected engine properties only; some WuWa rigs use a custom movement
    -- component, in which case stick handovers still work without this signal.
    local ok,key=pcall(function()
        if not has_function(pawn,"GetMovementComponent") then return nil end
        local component=pawn:GetMovementComponent()
        if not component or not component:get_class():find_property("MovementMode") then return nil end
        local mode_value=tonumber(component.MovementMode)
        if not mode_value then return nil end
        local custom=component:get_class():find_property("CustomMovementMode") and tonumber(component.CustomMovementMode) or 0
        return tostring(mode_value)..":"..tostring(custom or 0)
    end)
    return ok and key or nil
end
local function blend_look(info,rot,override,movement,game_rot)
    if not enabled("WuWaControls_SmoothFullFollow") then info.look_blend=nil; return rot end
    local t=now(); local target=attitude(rot); local state=info.look_blend
    if not state then state={override=override,movement=movement,output=target}; info.look_blend=state end
    if state.override~=override or (state.movement and movement and state.movement~=movement) then
        -- A finished game-view override uses the later stereo input directly.
        -- Its last displayed angle is now in game_rot, newer than the angle
        -- cached by this draw callback. Start the return from that actual view.
        local previous=state.override and not state.from and attitude(game_rot) or state.output
        state.override=override; state.start=t; state.from=previous
        state.duration=number("WuWaControls_FullFollowBlendTime",0.2,0.05,0.75)
    end
    state.movement=movement
    if state.from then
        local progress=math.max(0,math.min(1,(t-state.start)/state.duration))
        state.output=qslerp(state.from,target,progress*progress*(3-2*progress))
        if progress>=1 then state.from=nil end
    else state.output=target end
    -- Only handovers (stick or movement-state transitions) are blended. Do not low-pass ordinary aiming, animation
    -- or headset tracking, and never integrate twice for the two eyes.
    return state.from and qangles(state.output) or rot
end
local function rotator(r)
    local out={x=r.Pitch or r.pitch or r.x or r.X or 0,
        y=r.Yaw or r.yaw or r.y or r.Y or 0,z=r.Roll or r.roll or r.z or r.Z or 0}
    return valid(out) and out or nil
end
local function first_person_rotation(pawn,info,game_rot)
    local style=motion()
    local rot=point(game_rot)
    if style==1 or (style==0 and enabled("WuWaControls_LevelFirstPerson")) then rot.x=0; rot.z=0 end
    if style~=3 then return rot end
    -- Stock headset/controller aim consumes HMD yaw into the game camera and
    -- forces decoupled pitch. An independent actor-based view would then lose
    -- head turning or have its animation flattened. Leave the user's global
    -- settings intact and use the game view until that conflict is resolved.
    if number("VR_AimMethod",0,0,5)~=0 or enabled("VR_DecoupledPitch") then
        if info then
            info.look_blend=nil
            info.rotation_report="Full animation paused: select Game aim and turn Decoupled Pitch off. Using game view."
        end
        return rot,true
    end
    if not info or not info.bone or not has_function(info.mesh,"GetSocketRotation") then
        if info then info.rotation_report="Bone rotation unavailable; keeping game-camera rotation." end
        return rot,true
    end
    -- Bone axes differ between rigs. Calibrate their local orientation once;
    -- apply the animation delta to the character's world orientation. This
    -- includes combat body turns, not just neck motion. The animated-position
    -- preset is the separate choice for ordinary right-stick camera steering.
    local actor=has_function(pawn,"K2_GetActorRotation") and rotator(pawn:K2_GetActorRotation())
    if not actor then return rot,true end
    local actor_inverse=qinverse(attitude(actor))
    local function sample(bone)
        local r=rotator(info.mesh:GetSocketRotation(bone))
        return r and qmul(actor_inverse,attitude(r))
    end
    info.rotation_reference=info.rotation_reference or {}
    local reference=info.rotation_reference
    local head_hidden=bone_hidden(info.mesh,info.bone)
    local head=not head_hidden and sample(info.bone) or nil
    local parent=info.parent_anchor and sample(info.parent_anchor.bone) or nil
    if head and not reference.head then reference.head=head end
    if parent and not reference.parent then reference.parent=parent end
    local current,origin=head or parent,head and reference.head or reference.parent
    local follow_game=not (current and origin)
    if current and origin then
        rot=qangles(qmul(attitude(actor),qmul(current,qinverse(origin))))
        info.rotation_report=head and "Rotation: animated head delta." or "Rotation: visible-parent approximation."
    else
        info.rotation_report="Bone rotation unavailable; keeping game-camera rotation."
    end
    local look=number("WuWaControls_FullFollowLook",2,0,2)
    if look==1 then rot.x=game_rot.x end
    if look==2 then
        local override=now()<stick_view_until
        if override then rot=point(game_rot); follow_game=true end
        info.movement_state=movement_state(pawn)
        rot=blend_look(info,rot,override,info.movement_state,game_rot)
    else info.look_blend=nil end
    return rot,follow_game and not (info.look_blend and info.look_blend.from)
end
local function first_person_offset_yaw(pawn,game_yaw,view_yaw,follow_game)
    if follow_game then return math.rad(game_yaw) end
    -- In game-view override the actor may turn 180 degrees to walk backwards.
    -- Its eye offset must follow the rendered view (including the handover),
    -- otherwise the view looks forward from behind the animated head.
    if motion()==3 and number("WuWaControls_FullFollowLook",2,0,2)==2 then
        return math.rad(view_yaw or game_yaw)
    end
    -- Exact-animation view follows the body. Rotating its eye offsets with
    -- the independent third-person camera makes them orbit during strafing.
    -- Leave the accepted animated-position preset byte-for-byte equivalent.
    if motion()==3 and has_function(pawn,"K2_GetActorRotation") then
        local actor=rotator(pawn:K2_GetActorRotation())
        if actor then return math.rad(actor.y) end
    end
    return math.rad(game_yaw)
end
local function flight_axis(value)
    -- Continuous deadzone for rate control, unlike the original walk deadzone.
    local v=math.max(-1,math.min(1,value/32767)); local a=math.abs(v)
    return a<=0.08 and 0 or (v<0 and -1 or 1)*(a-0.08)/0.92
end
local function throttle(p)
    if number("WuWaControls_AcroThrottle",0,0,1)==1 then return math.max(0,math.min(1,(p.sThumbLY+32768)/65535)) end
    return p.bRightTrigger<6 and 0 or p.bRightTrigger/255
end
local function vector(p) return Vector3f.new(p.x,p.y,p.z) end
local trace_names={"WorldContextObject","Start","End","Radius","TraceChannel","bTraceComplex","ActorsToIgnore","DrawDebugType","OutHit","bIgnoreSelf","TraceColor","TraceHitColor","DrawTime","ReturnValue"}
local function trace_library()
    if collision_cache and alive(collision_cache.lib) then return collision_cache.lib end
    local klass=api:find_uobject("Class /Script/Engine.KismetSystemLibrary")
    local lib=klass and klass:get_class_default_object()
    local fn=lib and lib:get_class():find_function("SphereTraceSingle")
    assert(fn,"SphereTraceSingle is unavailable")
    -- Validate the reflected parameter order before invoking it; no raw object
    -- addresses, fixed offsets, guessed ABI, or spawned collision proxy actor.
    local field=fn:get_child_properties(); local count=0
    for _=1,32 do
        if not field then break end
        -- get_child_properties returns FField, whose Lua binding has no
        -- property flags method. Check the entire ordered chain, return last.
        count=count+1
        assert(field:get_fname():to_string()==trace_names[count],"Unsupported SphereTraceSingle parameter layout")
        field=field:get_next()
    end
    assert(count==#trace_names and not field,"Incomplete SphereTraceSingle contract")
    collision_cache={lib=lib}
    return lib
end
local function sweep_once(pawn,from,to)
    local out={}; local lib=trace_library()
    local color={R=0,G=0,B=0,A=0}
    local hit=lib:SphereTraceSingle(pawn,vector(from),vector(to),number("WuWaControls_CollisionRadius",10,1,50),
        0,enabled("WuWaControls_CollisionComplex"),{pawn},0,out,true,color,color,0)
    assert(type(hit)=="boolean","Unexpected sphere trace return type")
    if not hit then return {pos=to,hit=false} end
    local h=out.result
    assert(h,"Sphere trace did not return HitResult")
    local t=h.Time; local n=h.Normal and point(h.Normal)
    assert(type(t)=="number" and t==t and t>=0 and t<=1 and valid(n),"Invalid collision result")
    local len=math.sqrt(n.x*n.x+n.y*n.y+n.z*n.z)
    assert(len>0.5 and len<1.5,"Invalid collision normal")
    n={x=n.x/len,y=n.y/len,z=n.z/len}
    if h.bStartPenetrating then return {pos=from,hit=true,inside=true,normal=n} end
    local d={x=to.x-from.x,y=to.y-from.y,z=to.z-from.z}
    local distance=math.sqrt(d.x*d.x+d.y*d.y+d.z*d.z)
    local safe=math.max(0,t-0.2/math.max(distance,0.2))
    return {pos={x=from.x+d.x*safe,y=from.y+d.y*safe,z=from.z+d.z*safe},hit=true,normal=n}
end
local function sweep_camera(pawn,from,to)
    if not enabled("WuWaControls_FreeCollision") then collision_report=""; return to end
    local ok,result=pcall(function()
        local hit=sweep_once(pawn,from,to)
        if not hit.hit then collision_report="collision=clear"; return hit.pos end
        if hit.inside then free.velocity={x=0,y=0,z=0}; collision_report="collision=inside; move/reset with collision off"; return from end
        local n=hit.normal; local v=free.velocity
        local inward=v.x*n.x+v.y*n.y+v.z*n.z
        if inward<0 then for _,k in ipairs({"x","y","z"}) do v[k]=v[k]-inward*n[k] end end
        -- One extra sweep along the contact plane allows ground/wall sliding.
        -- Each physics substep is bounded to two sweeps, never an unbounded loop.
        local d={x=to.x-hit.pos.x,y=to.y-hit.pos.y,z=to.z-hit.pos.z}
        local into=d.x*n.x+d.y*n.y+d.z*n.z
        if into<0 then for _,k in ipairs({"x","y","z"}) do d[k]=d[k]-into*n[k] end end
        local slide={x=hit.pos.x+d.x,y=hit.pos.y+d.y,z=hit.pos.z+d.z}
        local second=sweep_once(pawn,hit.pos,slide)
        if second.hit then free.velocity={x=0,y=0,z=0} end
        collision_report="collision=blocked / sliding"
        return second.pos
    end)
    if ok then return result end
    free.velocity={x=0,y=0,z=0}; free.armed=false
    collision_report="collision unavailable; movement held"
    if collision_error~=tostring(result) then
        functions.log_warn("WuWaControls collision unavailable: "..tostring(result))
    end
    collision_error=tostring(result); collision_cache=nil
    return from
end
local function update_acro_view()
    -- Apply the same camera tilt while disarmed, paused, resetting or flying.
    -- It is attached to the drone body and does not tilt its thrust.
    free.rot=qangles(qmul(free.q,qaxis(0,1,0,-math.rad(number("WuWaControls_AcroTilt",15,0,60)))))
end
local function move_acro(p,delta,pawn,look)
    local throttle_mode=number("WuWaControls_AcroThrottle",0,0,1)
    if free.throttle_mode~=throttle_mode then free.throttle_mode=throttle_mode; free.armed=false end
    local stop=has(p.wButtons,B.LB)
    if stop then
        free.armed=false; free.velocity={x=0,y=0,z=0}
        if has(p.wButtons,B.RB) then free.q=attitude({x=0,y=qangles(free.q).y,z=0}) end
        return
    end
    if acro_arm_requested then
        if free.armed then free.armed=false
        elseif throttle(p)<=0.05 then free.armed=true; free.arm_denied=false
        else free.arm_denied=true end
    end
    if not free.armed then free.velocity={x=0,y=0,z=0}; return end
    if look and (look.x~=0 or look.y~=0) then
        -- Mouse right rolls right, mouse up raises the nose (the body's own axes, as the sticks' rates are).
        free.q=qmul(qmul(free.q,qaxis(1,0,0,-math.rad(look.x))),qaxis(0,1,0,math.rad(look.y)))
    end
    local expo=number("WuWaControls_AcroExpo",0.35,0,0.9)
    local function rate(v,max_rate) local a=flight_axis(v); return math.rad(max_rate*((1-expo)*a+expo*a^3)) end
    local max_rate=number("WuWaControls_AcroRate",360,30,1000)
    local x=-rate(p.sThumbRX,max_rate)
    local y=rate(p.sThumbRY,max_rate)*(enabled("WuWaControls_AcroInvertPitch") and -1 or 1)
    local z=rate(p.sThumbLX,number("WuWaControls_AcroYawRate",180,30,720))
    local omega=math.sqrt(x*x+y*y+z*z)
    local steps=math.max(1,math.ceil(delta*240)); local dt=delta/steps
    local drag=number("WuWaControls_AcroDrag",0.2,0,3)
    local thrust=981*number("WuWaControls_AcroThrust",4,1.1,10)*throttle(p)
    for _=1,steps do
        if omega>0 then free.q=qmul(free.q,qaxis(x/omega,y/omega,z/omega,omega*dt)) end
        local norm=math.sqrt(free.q.w^2+free.q.x^2+free.q.y^2+free.q.z^2)
        for _,k in ipairs({"w","x","y","z"}) do free.q[k]=free.q[k]/norm end
        local up=qrotate(free.q,{x=0,y=0,z=1})
        local acceleration={x=up.x*thrust,y=up.y*thrust,z=up.z*thrust-981}
        local from=point(free.pos); local target={}
        local decay=math.exp(-drag*dt); local integral=drag>0.00001 and (1-decay)/drag or dt
        for _,k in ipairs({"x","y","z"}) do
            local v,a=free.velocity[k],acceleration[k]
            target[k]=from[k]+v*integral+a*(drag>0.00001 and (dt-integral)/drag or dt*dt/2)
            free.velocity[k]=math.max(-30000,math.min(30000,v*decay+a*integral))
        end
        free.pos=sweep_camera(pawn,from,target)
        if not free.armed then break end
    end
end
local function move_freecam(p,delta,pawn,look)
    local style=number("WuWaControls_FreeStyle",0,0,3)
    if not enabled("WuWaControls_FreeCollision") then collision_report="" end
    if free.style~=style then
        free.style=style; free.velocity={x=0,y=0,z=0}; free.bank=0; free.rot.z=0
        free.q=attitude(style==3 and {x=0,y=free.rot.y,z=0} or free.rot)
        free.armed=false; free.arm_denied=false; collision_report=""
    end
    -- A retained view may outlive focus or the physical pad. No inertial drift
    -- or cruise movement is allowed without a fresh, focused input sample.
    if not p or has(p.wButtons,B.L3) or has(p.wButtons,B.R3) or has(p.wButtons,B.MENU) then
        free.velocity={x=0,y=0,z=0}; free.armed=false
        if style==3 then update_acro_view() end
        return
    end
    if style==3 then move_acro(p,delta,pawn,look); update_acro_view(); return end
    local from=point(free.pos)
    local turn=number("WuWaControls_FreeTurn",90,10,300)
    local lx,ly,rx,ry=axis(p.sThumbLX),axis(p.sThumbLY),axis(p.sThumbRX),axis(p.sThumbRY)
    local mx,my=look and look.x or 0,look and look.y or 0
    free.rot.x=math.max(-85,math.min(85,free.rot.x+ry*turn*delta-my))
    if style==2 then
        free.bank=((free.bank+rx*turn*delta+mx+180)%360)-180
        free.rot.y=(free.rot.y+(lx+math.sin(math.rad(free.bank))*0.8)*turn*delta)%360
        free.rot.z=enabled("WuWaControls_FlightRoll") and free.bank or 0
        local speed=number("WuWaControls_PlaneSpeed",300,0,3000)
        local throttle=((p.bRightTrigger>=30 and p.bRightTrigger or 0)-(p.bLeftTrigger>=30 and p.bLeftTrigger or 0))/255
        if throttle~=0 then speed=math.max(0,math.min(3000,speed+throttle*300*delta)); set("WuWaControls_PlaneSpeed",speed) end
        if has(p.wButtons,B.LB) then return end -- brake without discarding position or cruise setting
        if has(p.wButtons,B.RB) then speed=speed*3 end
        local yaw,pitch=math.rad(free.rot.y),math.rad(free.rot.x)
        free.pos.x=free.pos.x+math.cos(yaw)*math.cos(pitch)*speed*delta
        free.pos.y=free.pos.y+math.sin(yaw)*math.cos(pitch)*speed*delta
        free.pos.z=free.pos.z+math.sin(pitch)*speed*delta
    else
        free.rot.y=(free.rot.y+rx*turn*delta+mx)%360
        local speed=number("WuWaControls_FreeSpeed",600,10,3000)
        local turbo=p.turbo
        if turbo==nil then turbo=input~=nil and input.turbo end
        if p.bRightTrigger>=30 then speed=speed*(turbo and 9 or 3) end
        local yaw,pitch=math.rad(free.rot.y),math.rad(free.rot.x)
        local vertical=p.bLeftTrigger/255-(has(p.wButtons,B.LB) and 1 or 0)
        if style==0 then
            free.pos.x=free.pos.x+(math.cos(yaw)*math.cos(pitch)*ly-math.sin(yaw)*lx)*speed*delta
            free.pos.y=free.pos.y+(math.sin(yaw)*math.cos(pitch)*ly+math.cos(yaw)*lx)*speed*delta
            free.pos.z=free.pos.z+(math.sin(pitch)*ly+vertical)*speed*delta
        else
            local target={x=(math.cos(yaw)*ly-math.sin(yaw)*lx)*speed,
                y=(math.sin(yaw)*ly+math.cos(yaw)*lx)*speed,z=vertical*speed}
            local response=number("WuWaControls_DroneResponse",6,0.5,20)
            local decay=math.exp(-response*delta)
            -- Integrate exponential velocity exactly for a constant target, so
            -- inertia and distance do not depend on frame/polling rate.
            for _,k in ipairs({"x","y","z"}) do
                local previous=free.velocity[k]
                free.pos[k]=free.pos[k]+target[k]*delta+(previous-target[k])*(1-decay)/response
                free.velocity[k]=target[k]+(previous-target[k])*decay
            end
            free.bank=free.bank+(-lx*20-free.bank)*(1-decay)
            free.rot.z=enabled("WuWaControls_FlightRoll") and free.bank or 0
        end
    end
    free.pos=sweep_camera(pawn,from,free.pos)
end

local function tick(_,delta)
    poll_playstation()
    tick_sequence=tick_sequence+1
    local t=now(); delta=math.max(0,math.min(delta,0.05))
    -- Observe the real menu/cursor signal even when camera/input controls are
    -- disabled. Manual mouse adjustment and the utility chord are not menus.
    local pc=api:get_player_controller(0)
    game_menu=(pc~=nil and pc.bShowMouseCursor==true) or enabled("WuWaControls_NativeMenu")
    local controls_enabled=enabled("WuWaControls_Enabled")
    if not controls_enabled or not enabled("WuWaControls_MouseAssist") then set("WuWaControls_AdjustMode",false) end
    focused=controls_enabled and enabled("WuWaControls_Focused") and not functions.is_drawing_ui()
    camera_active=controls_enabled and (focused or enabled("WuWaControls_KeepCameraOnFocusLoss"))
    local p=input and t-input.at<=0.25 and input.pad or nil
    if not focused or enabled("VR_WuWaGamepadPassthrough") then
        -- Camera placement/visibility is independent of owning Windows input.
        -- Discard stale axes/chords and require a neutral sample on return.
        slots={}; actions={}; input=nil; selected=nil; p=nil
    end
    read_keyboard()
    local held=selected and slots[selected]
    local card_now=(held and held.card and held.card_at and t-held.card_at<=0.25) and held.card or ""
    if card_now~=card_sent then set("WuWaControls_Card",card_now); card_sent=card_now end
    local first_person_now=camera_active and number("WuWaControls_CameraMode",0,0,3)==3
    if first_person_now~=first_person_sent then set("WuWaControls_FirstPersonCamera",first_person_now); first_person_sent=first_person_now end
    if not camera_active then
        frame=nil; free=nil; context_mouse=false
        if mesh_cache then mesh_cache.look_blend=nil end
        restore_mesh(); mesh_mode=-1
        status="Controls paused (disabled, unfocused or UEVR open); camera and owned visibility released."
        emit(nil,false); return
    end
    mode=number("WuWaControls_CameraMode",0,0,3)
    local pawn=api:get_local_pawn(0)
    -- WuWa shows the cursor for dialogue choices with keyboard and mouse. That is not a menu:
    -- the chosen camera stays through story and NPC dialogue, as it does on a pad (18 Oct).
    context_mouse=game_menu and (enabled("WuWaControls_NativeMenu") or not enabled("WuWaControls_StoryScene"))
    if actions.adjust then set("WuWaControls_AdjustMode",not adjusting()); p=nil end
    local adjust=adjusting()
    if not context_mouse and not adjust then
        if actions.freecam then toggle_camera(2) end
        if actions.firstperson then toggle_camera(3) end
        if actions.fixed then choose_camera(mode==1 and 0 or 1) end
        if actions.motion and mode==3 then
            -- The motion to go back to is a saved setting: it was forgotten at every start of the game.
            if motion()==3 then set("WuWaControls_FirstMotion",math.floor(number("WuWaControls_FirstMotionBefore",prior_motion,0,2)))
            else prior_motion=motion(); set("WuWaControls_FirstMotionBefore",prior_motion); set("WuWaControls_FirstMotion",3) end
        end
    end
    if actions.hud then set("VR_EnableGUI",not enabled("VR_EnableGUI")) end
    -- WindowMode detects the enabled edge and recenters the aperture.
    local view=actions.view
    if view and selected==view.slot and slots[view.slot] and t>=view.at and t-view.at<=0.25 and not adjust then
        if view.kind=="portal" then set("WindowMode_Enabled",not enabled("WindowMode_Enabled"))
        elseif view.kind=="diorama" and not game_menu then
            set("WuWaDiorama_Enabled",not enabled("WuWaDiorama_Enabled"))
        elseif view.kind=="screen" or view.kind=="toggle" or view.kind=="mono_hold" then
            -- Mono theatre is drawn over the screen setting, so a plain screen
            -- toggle did nothing from mono (test 3h). Go to an explicit view.
            local mono_now=enabled("WuWaControls_EffectiveMonoTheatre")
            local screen_now=enabled("WuWaControls_EffectiveScreen") and not mono_now
            local target
            if view.kind=="mono_hold" then
                -- Mono and back to the view it was entered from (full VR if unknown).
                if mono_now then target=mono_return or "full"
                else mono_return=screen_now and "stereo" or "full"; target="mono" end
            elseif view.kind=="toggle" then target=(mono_now or screen_now) and "full" or "stereo"
            else target=screen_now and "full" or "stereo" end
            if target~="mono" then mono_return=nil end
            if get("WuWaControls_ToggleStereoScreen")=="effective-v2" then
                if target=="full" then set("WuWaControls_ToggleStereoScreen","off")
                elseif target=="stereo" then set("WuWaControls_ToggleMonoTheatre","off"); set("WuWaControls_ToggleStereoScreen","on")
                else set("WuWaControls_ToggleMonoTheatre","on") end
            else
                if target~="mono" then set("VR_MonoTheatreMode",false) end
                if target=="full" then set("VR_2DScreenMode",false)
                elseif target=="stereo" then set("VR_2DScreenMode",true)
                else set("VR_MonoTheatreMode",true) end
            end
            functions.log_info("[WuWaView] shortcut "..view.kind.." -> "..target)
        elseif view.kind=="blur" then
            set("WuWaStereo_DepthOfField",not enabled("WuWaStereo_DepthOfField"))
            functions.log_info("[WuWaView] shortcut blur -> "..tostring(enabled("WuWaStereo_DepthOfField")))
        elseif view.kind=="hide_near" then
            set("WuWaControls_HideNearCharacters",not enabled("WuWaControls_HideNearCharacters"))
            functions.log_info("[WuWaView] shortcut hide near -> "..tostring(enabled("WuWaControls_HideNearCharacters")))
        elseif view.kind=="mono" then
            if get("WuWaControls_ToggleMonoTheatre")=="effective-v1" then
                set("WuWaControls_ToggleMonoTheatre","toggle")
            else set("VR_MonoTheatreMode",not enabled("VR_MonoTheatreMode")) end
        end
    end
    if game_menu or adjust then
        for _,s in pairs(slots) do
            if s.view_chord and (adjust or s.view_chord=="diorama") then s.view_chord="cancelled" end
            if adjust then s.mono_ready=nil end
        end
    end
    if actions.sheet then set("WuWaControls_PinCard",not enabled("WuWaControls_PinCard")) end
    acro_arm_requested=actions.acro_arm==true
    local recenter,screenshot=actions.recenter,actions.screenshot; actions={}
    mode=number("WuWaControls_CameraMode",0,0,3)
    local want_late=late_update()
    local motion_style=motion()
    if focused and not context_mouse and not adjust and p and
        (axis(p.sThumbLX)~=0 or axis(p.sThumbLY)~=0 or axis(p.sThumbRX)~=0 or axis(p.sThumbRY)~=0) then
        stick_view_until=t+0.4
    end
    if camera_mode~=mode or (mode==3 and (want_late and not camera_late or camera_motion~=motion_style)) then
        camera_mode=mode; free=nil; restore_mesh(); mesh_mode=-1
        if mesh_cache then mesh_cache.anchor=nil; mesh_cache.parent_anchor=nil; mesh_cache.rotation_reference=nil; mesh_cache.look_blend=nil end
        late_anchor_report="awaiting draw"
        status=({"Game camera.","Fixed third person.","Freecam.","First person; character visibility follows the selected option."})[mode+1]
    end
    -- Turning late sampling OFF keeps the established calibration. A socket
    -- just unhidden here may still contain the previous collapsed transform.
    camera_late=want_late
    camera_motion=motion_style
    if pawn~=last_pawn then restore_mesh(); last_pawn=pawn; mesh_mode=-1; mesh_cache=nil; free=nil; collision_cache=nil end
    local force=utility_held(p)
    local menu=context_mouse or force
    if p and adjust and not has(p.wButtons,B.L3) then
        if p.bLeftTrigger>=30 or p.bRightTrigger>=30 then
            set("UI_Distance",math.max(0.5,math.min(10,number("UI_Distance",2,0.5,10)+(p.bRightTrigger-p.bLeftTrigger)/255*delta)))
        end
        if has(p.wButtons,B.LB)~=has(p.wButtons,B.RB) then
            set("UI_Y_Offset",math.max(-10,math.min(10,number("UI_Y_Offset",0,-10,10)+(has(p.wButtons,B.RB) and 1 or -1)*delta*0.5)))
        end
    elseif p and not menu and not adjust and (mode==1 or mode==3) then
        local key=mode==3 and "WuWaControls_FirstUp" or "WuWaControls_FixedHeight"
        -- The shipped heights (test_camera_height.lua; the menu reads them from wuwa-profile-defaults.txt).
        local default=mode==3 and 9 or 30
        if has(p.wButtons,B.L3) and has(p.wButtons,B.Y)~=has(p.wButtons,B.X) then
            local maximum=mode==3 and 100 or 400
            local speed=mode==3 and 15 or 60
            set(key,math.max(-100,math.min(maximum,number(key,default,-100,maximum)+(has(p.wButtons,B.Y) and 1 or -1)*delta*speed)))
        end
        -- L3 + Y + X together: this camera's height back to its default, once per press.
        local both=has(p.wButtons,B.L3) and has(p.wButtons,B.Y) and has(p.wButtons,B.X)
        if both and not height_reset_held then set(key,default) end
        height_reset_held=both
        if mode==1 and has(p.wButtons,B.LB) and (p.bLeftTrigger>=30 or p.bRightTrigger>=30) then
            set("WuWaControls_FixedDistance",math.max(-100,math.min(1500,number("WuWaControls_FixedDistance",150,-100,1500)+(p.bLeftTrigger-p.bRightTrigger)/255*delta*120)))
        end
    elseif mode==0 then
        if adjust then story.held_since=nil else story.input(p,delta) end
    end
    frame=nil
    if pawn and pc and not menu and mode~=0 and base then
        local pos=point(pawn:K2_GetActorLocation()); local rot={x=base.rot.x,y=base.rot.y,z=base.rot.z}
        if mode==2 then
            if not free then free={pos=point(base.pos),rot=rot} end
            -- The keys fly when the pad is idle (or absent); a pad in use keeps the freecam.
            local keys,look=keyboard_pad(number("WuWaControls_FreeStyle",0,0,3),t,delta)
            local fly=not adjust and p or nil
            kb_flying=keys~=nil and not adjust
            if kb_flying and (not fly or neutral(fly)) then fly=keys else look=nil end
            move_freecam(fly,delta,pawn,look)
            frame={pos=point(free.pos),rot=point(free.rot)}
        elseif valid(pos) then
            local yaw=math.rad(rot.y)
            if mode==1 then
                local distance=number("WuWaControls_FixedDistance",150,-100,1500)
                pos.x=pos.x-math.cos(yaw)*distance; pos.y=pos.y-math.sin(yaw)*distance
                pos.z=pos.z+number("WuWaControls_FixedHeight",30,-100,400)
            else
                pos=first_person_anchor(pawn,pos,nil,not camera_late)
                -- Late full-animation orientation is sampled once before draw.
                -- This provisional position is replaced there before either eye.
                if not camera_late or motion()~=3 then rot=first_person_rotation(pawn,mesh_cache,rot) end
                yaw=first_person_offset_yaw(pawn,base.rot.y,rot.y)
                local f=number("WuWaControls_FirstForward",5,-100,100); local r=number("WuWaControls_FirstRight",0,-100,100)
                pos.x=pos.x+math.cos(yaw)*f-math.sin(yaw)*r; pos.y=pos.y+math.sin(yaw)*f+math.cos(yaw)*r
                pos.z=pos.z+number("WuWaControls_FirstUp",9,-100,100)
                -- When late sampling is selected, preserve the unmodified game
                -- rotation for the draw callback; do not integrate animation twice.
            end
            frame={pos=pos,rot=rot,game_rot=point(base.rot)}
        end
    end
    if pawn and frame then
        update_mesh(pawn)
        if mode==1 then status="Fixed third person." elseif mode==2 then
            local style=number("WuWaControls_FreeStyle",0,0,3)
            status=({"Freecam: Polar fly.","Freecam: hover drone.","Freecam: plane FPV.","Freecam: acro drone."})[style+1]
            if style==3 then
                status=status..(free.armed and " ARMED." or free.arm_denied and " Lower throttle before arming with RB." or " Paused/disarmed; low throttle + RB arms.")
            end
            if collision_report~="" then status=status.." "..collision_report end
            if not p and not kb_flying then status=status.." Movement paused (no focused, fresh controller sample)." end
            if kb_flying then status=status.." Keyboard and mouse fly it." end
        end
    else
        if free then free.armed=false; free.velocity={x=0,y=0,z=0} end
        if mesh_cache then mesh_cache.look_blend=nil end
        restore_mesh(); mesh_mode=-1
        status=menu and "Game menu: camera override paused and owned visibility restored."
            or mode==0 and "Game camera."
            or "Waiting for player/camera data; owned visibility restored."
    end
    if mode==3 and camera_late then status=status.."; late="..late_anchor_report end
    if adjust then status="HUD / mouse adjustment ON; L3 + LB exits. "..status end
    local was=context_mouse; context_mouse=menu
    emit(p,force,recenter,screenshot); context_mouse=was
end
cb.on_pre_engine_tick(function(engine,delta)
    local ok,err=pcall(tick,engine,delta)
    if not ok then
        frame=nil; actions={}; input=nil; game_menu=false; restore_mesh()
        status="Controls paused: "..tostring(err):sub(1,170)
        if status~=last_error then functions.log_error(status); last_error=status end
        emit(nil,false)
    end
end)
-- Close-up match. Dialogue and story shots use long lenses (about 20-40 degrees
-- across) that VR's wide view (about 90 per eye) cannot show: from the game
-- camera's own spot the subject looks several times smaller than in 2D. Per
-- shot, move the eye along the game camera's view toward its subject so the
-- subject keeps a share of its 2D size. The game's own focus distance names the
-- subject when it sets one; a trace along the view stops the eye short of
-- anything in between. Normal lenses (above 60 degrees, i.e. gameplay) are left
-- alone, as are the other camera modes and the screen views.
local lens={dolly=0,shot=0,report=""}
function lens.forward(r)
    local p,y=math.rad(r.x),math.rad(r.y)
    return {x=math.cos(p)*math.cos(y),y=math.cos(p)*math.sin(y),z=math.sin(p)}
end
-- The menu translates the status (WuWaStatusText.hpp): each part is an English format whose
-- values are %s, then the values, joined by \30; parts are joined by \31. A new format needs
-- an N_ entry in lens_formats there.
function lens.part(format,...)
    local t={format}
    for i=1,select("#",...) do t[#t+1]=tostring((select(i,...))) end
    return table.concat(t,"\30")
end
function lens.publish(...)
    local parts={}
    for i=1,select("#",...) do local v=select(i,...); if v and v~="" then parts[#parts+1]=v end end
    local text=table.concat(parts,"\31")
    if text~=lens.report then lens.report=text; set("WuWaControls_LensStatus",text) end
end
function lens.focus(pcm)
    local ok,value=pcall(function()
        local pp=pcm.CameraCachePrivate.POV.PostProcessSettings
        if pp.bOverride_DepthOfFieldFocalDistance and type(pp.DepthOfFieldFocalDistance)=="number" then
            return pp.DepthOfFieldFocalDistance
        end
    end)
    if ok and type(value)=="number" and value>30 and value<5000 then return value end
end
-- People inside the game camera's 2D frame (tests 3g-3h). Over-the-shoulder
-- shots put one person at the frame's edge in front of the speaker; the
-- centre trace misses them (it does not hit characters at all), so in test 3f
-- the eye passed straight through her. In test 3g all 20 Engine.Character
-- actors were outside every story shot (the performers are other actors), so
-- visible skeletal meshes placed by their world Bounds, one per owning actor, are
-- the second source (people.scan). Bodies are tested against the 2D frustum (16:9 at the game's FOV).
local people={}
function people.frame(pos,rot,fov)
    local yaw,pitch=math.rad(rot.y),math.rad(rot.x)
    local th=math.tan(math.rad(fov)/2)
    return {pos=pos,f=lens.forward(rot),right={x=-math.sin(yaw),y=math.cos(yaw)},
        up={x=-math.sin(pitch)*math.cos(yaw),y=-math.sin(pitch)*math.sin(yaw),z=math.cos(pitch)},th=th,tv=th/(16/9)}
end
-- A body (centre, radius, half height) against the frame: its depth, or nil and a reason.
function people.place(fr,c,r,h)
    local v={x=c.x-fr.pos.x,y=c.y-fr.pos.y,z=c.z-fr.pos.z}
    local t=v.x*fr.f.x+v.y*fr.f.y+v.z*fr.f.z
    if t<=0 then return nil,"behind" end
    if t>3000 then return nil,"far" end
    local x=v.x*fr.right.x+v.y*fr.right.y
    local z=v.x*fr.up.x+v.y*fr.up.y+v.z*fr.up.z
    if math.abs(x)-r>t*fr.th or z-h>t*fr.tv or z+h<-t*fr.tv then return nil,"outside" end
    return {t=t,near=t-r,r=r,angle=math.abs(x)/t+math.abs(z)/(t*3)}
end
function people.objects(path)
    local hook=uevr.types and uevr.types.UObjectHook
    if not hook or not hook.get_objects_by_class then return nil end
    people.classes=people.classes or {}
    local class=people.classes[path]
    if class==nil then class=api:find_uobject(path) or false; people.classes[path]=class end
    if not class then return nil end
    local list=hook.get_objects_by_class(class,false)
    return type(list)=="table" and list or nil
end
local bounds_names={"Component","Origin","BoxExtent","SphereRadius"}
function people.bounds_lib()
    if people.lib~=nil then return people.lib or nil end
    people.lib=false
    local klass=api:find_uobject("Class /Script/Engine.KismetSystemLibrary")
    local lib=klass and klass:get_class_default_object()
    local fn=lib and lib:get_class():find_function("GetComponentBounds")
    if not fn then return nil end
    -- Same contract check as the trace: the exact reflected parameter order.
    local field=fn:get_child_properties(); local count=0
    while field and count<8 do
        count=count+1
        if field:get_fname():to_string()~=bounds_names[count] then return nil end
        field=field:get_next()
    end
    if count~=#bounds_names then return nil end
    people.lib=lib
    return lib
end
-- Where a tracked body is now: centre, radius, half height.
function people.body(entry)
    local o=entry.object
    if not alive(o) then return nil end
    if entry.source=="character" then
        local loc=point(o:K2_GetActorLocation())
        if not valid(loc) then return nil end
        return loc,entry.r,entry.h
    end
    local lib=people.bounds_lib()
    if lib then
        local origin,extent,radius={},{},{}
        lib:GetComponentBounds(o,origin,extent,radius)
        local c=origin.result and point(origin.result); local e=extent.result and point(extent.result)
        if valid(c) and valid(e) then return c,math.max(10,math.min(80,math.max(e.x,e.y))),math.max(5,e.z) end
    end
    local loc=point(o:K2_GetComponentLocation())
    if not valid(loc) then return nil end
    loc.z=loc.z+85
    return loc,34,85
end
local function tally(stats,reason) stats[reason]=(stats[reason] or 0)+1 end
-- heads_known: faces.read found people by their bones; the slow search over every mesh is left out.
function people.scan(pos,rot,fov,heads_known)
    local fr=people.frame(pos,rot,fov)
    local found,stats={},{}
    local list=people.objects("Class /Script/Engine.Character")
    stats.characters=list and #list or 0
    for i,c in ipairs(list or {}) do
        if i>400 then break end
        local ok,info,reason=pcall(function()
            if c.bHidden==true then return nil,"hidden" end
            local r,h=34,88
            local cap=c.CapsuleComponent
            if cap then
                local okr,rr=pcall(function() return cap:GetScaledCapsuleRadius() end)
                if okr and type(rr)=="number" and rr>5 and rr<200 then r=rr end
                local okh,hh=pcall(function() return cap:GetScaledCapsuleHalfHeight() end)
                if okh and type(hh)=="number" and hh>10 and hh<400 then h=hh end
            end
            local entry={object=c,source="character",r=r,h=h}
            local centre=people.body(entry)
            if not centre then return nil,"no location" end
            local placed,why=people.place(fr,centre,r,h)
            if not placed then return nil,why end
            for k,v in pairs(entry) do placed[k]=v end
            return placed
        end)
        if not ok then tally(stats,"c_error") elseif info then found[#found+1]=info else tally(stats,"c_"..tostring(reason)) end
    end
    if #found==0 and not heads_known then
        local meshes=people.objects("Class /Script/Engine.SkeletalMeshComponent")
        stats.meshes=meshes and #meshes or 0
        local by_owner={}
        for i,m in ipairs(meshes or {}) do
            if i>1500 then tally(stats,"m_capped"); break end
            -- WasRecentlyRendered was false for 425 of 428 meshes in a dialogue (15 Oct),
            -- people on screen included, so this source found nobody and the close-up
            -- move went into performers. The component's world Bounds (a property)
            -- place it; hidden components and hidden actors (party members off the
            -- field, parked at the player) are skipped; templates have zero bounds.
            local ok,info,reason=pcall(function()
                local b=m.Bounds
                local centre=b and b.Origin and point(b.Origin)
                local e=b and b.BoxExtent and point(b.BoxExtent)
                if not valid(centre) or not valid(e) or not (b.SphereRadius>0) then return nil,"no bounds" end
                local r,h=math.max(10,math.min(80,math.max(e.x,e.y))),math.max(5,e.z)
                if h<30 or h>300 then return nil,"not body sized" end
                local placed,why=people.place(fr,centre,r,h)
                if not placed then return nil,why end
                if m.bVisible==false or m.bHiddenInGame==true then return nil,"hidden" end
                local owner=m:get_outer()
                if owner and owner.bHidden==true then return nil,"hidden actor" end
                local entry={object=m,source="mesh",r=r,h=h}
                for k,v in pairs(entry) do placed[k]=v end
                placed.owner=owner and owner:get_address() or m:get_address()
                return placed
            end)
            if not ok then tally(stats,"m_error")
            elseif info then
                -- Hair, clothes and weapons are separate meshes: keep the owner's largest.
                local had=by_owner[info.owner]
                if not had or info.h>had.h then by_owner[info.owner]=info end
            else tally(stats,"m_"..tostring(reason)) end
        end
        for _,info in pairs(by_owner) do found[#found+1]=info end
    end
    local parts={}
    for k,v in pairs(stats) do parts[#parts+1]=k.."="..tostring(v) end
    table.sort(parts)
    return found,table.concat(parts," ")
end
function lens.blocked(context,pawn,from,dir)
    local ok,value=pcall(function()
        local lib=trace_library(); local out={}; local reach=5000
        local to={x=from.x+dir.x*reach,y=from.y+dir.y*reach,z=from.z+dir.z*reach}
        local color={R=0,G=0,B=0,A=0}
        local hit=lib:SphereTraceSingle(context,vector(from),vector(to),5,0,true,pawn and {pawn} or {},0,out,true,color,color,0)
        if hit~=true or not out.result then return nil end
        local t=out.result.Time
        if type(t)=="number" and t==t and t>=0 and t<=1 then return t*reach end
    end)
    if ok then return value end
    return nil,tostring(value):sub(1,80)
end
-- Depth of field in VR (experiment). The engine leaves depth of field out of
-- most stereo views; ShowFlag.DepthOfField=1 asks for it anyway. With the blur
-- switched off it is 0 in full VR and on the stereo screen: 2, the game's
-- choice, still blurred story scenes seen from the free camera (31 Dec 2026).
-- Mono theatre is a single view and keeps the game's choice. Blur size follows the lens: at the headset's wide
-- view a dialogue close-up's blur would almost vanish, so in full VR the f-stop
-- is scaled by the zoom ratio squared, and the focus distance follows the
-- close-up move. The game rewrites its camera every tick, so both are written
-- again each frame from the game's own values.
local dof={on=false,want=nil,flag="",wrote_f=nil,wrote_d=nil,base_f=nil,base_d=nil}
function dof.set_flag(to)
    local ok,value=pcall(function()
        local cvar=api:get_console_manager():find_variable("ShowFlag.DepthOfField")
        if not cvar then return "missing" end
        cvar:set_int(to)
        return tostring(cvar:get_int())
    end)
    local result=ok and value or ("error: "..tostring(value):sub(1,80))
    functions.log_info("[WuWaDoF] ShowFlag.DepthOfField "..to.." -> "..result)
    return result
end
-- person: how far the person the shot is about really stands from the game camera, when known. The game often focuses
-- well behind a face that its own small lens opening still shows sharp. Nearer, the same focus would blur the face, so
-- the focus is put where the face stays as sharp as in the flat shot (1/face - 1/focus is unchanged by the move).
function dof.update(pcm,fov,dolly,person)
    local on=enabled("WuWaStereo_DepthOfField")
    local to=on and 1 or enabled("WuWaControls_EffectiveMonoTheatre") and 2 or 0
    dof.on=on
    if to~=dof.want then dof.want=to; dof.flag=dof.set_flag(to); dof.wrote_f=nil; dof.wrote_d=nil end
    if not on or not pcm or mode~=0 then return end
    -- Screens use the game's own lens (test 3f), so only full VR needs the lens
    -- compensation; the strength multiplier applies everywhere.
    local screen=enabled("WuWaControls_EffectiveScreen") or enabled("WuWaControls_EffectiveMonoTheatre")
    local strength=screen and number("WuWaStereo_DepthOfFieldStrength",1,0.25,4) or number("WuWaStereo_DepthOfFieldStrengthFullVR",1,0.25,4)
    pcall(function()
        local pp=pcm.CameraCachePrivate.POV.PostProcessSettings
        local f,d=pp.DepthOfFieldFstop,pp.DepthOfFieldFocalDistance
        -- A value equal to last frame's write means the game did not refresh it.
        if dof.wrote_f and math.abs(f-dof.wrote_f)<1e-4 then f=dof.base_f else dof.base_f=f end
        if dof.wrote_d and math.abs(d-dof.wrote_d)<1e-3 then d=dof.base_d else dof.base_d=d end
        local kk=1
        if not screen and type(fov)=="number" and fov<60 then
            local k=math.tan(math.rad(fov)/2)/math.tan(math.rad(90)/2); kk=k*k
        end
        if pp.bOverride_DepthOfFieldFstop and type(f)=="number" and f>0 and (kk~=1 or strength~=1) then
            dof.wrote_f=math.max(0.05,f*kk/strength); pp.DepthOfFieldFstop=dof.wrote_f
        end
        if pp.bOverride_DepthOfFieldFocalDistance and type(d)=="number" and dolly>0 then
            local to=d-dolly
            if person and person-dolly>=10 then
                local near=1/(person-dolly)-1/person+1/d
                if near>1e-5 then to=1/near end
            end
            dof.wrote_d=math.max(10,to); pp.DepthOfFieldFocalDistance=dof.wrote_d
        end
    end)
end
function dof.text()
    if not dof.on then return "" end
    if dof.flag=="missing" then return lens.part("depth of field: not in this game build") end
    if dof.flag:sub(1,5)=="error" then return lens.part("depth of field: %s",dof.flag) end
    return lens.part("depth of field forced on")
end
-- The game's focus, when it really focuses (test 3j). Full VR rewrites the
-- camera's focus and f-stop every frame (dof.update), so a value equal to the
-- last write means the game did not refresh it: use the game's own value. At
-- f/10 and above nothing in the shot is blurred, so the focus names no subject
-- (3i: 348 cm at f/14 put the eye against Rover's legs; 116 cm at f/35).
function lens.real_focus(pcm)
    local ok,d,f=pcall(function()
        local pp=pcm.CameraCachePrivate.POV.PostProcessSettings
        if not pp.bOverride_DepthOfFieldFocalDistance then return nil end
        local d,f=pp.DepthOfFieldFocalDistance,pp.DepthOfFieldFstop
        if dof.wrote_d and type(d)=="number" and math.abs(d-dof.wrote_d)<1e-3 then d=dof.base_d end
        if dof.wrote_f and type(f)=="number" and math.abs(f-dof.wrote_f)<1e-4 then f=dof.base_f end
        return d,f
    end)
    if not ok or type(d)~="number" or d~=d or d<=30 or d>=5000 then return nil end
    if type(f)=="number" and f>=10 then return nil end
    return d
end
-- Close-up near clip (test 15, utility/WuWaNearClip.hpp). Story close-ups can
-- put the game camera right behind someone's head: outside the narrow 2D frame,
-- inside the headset's wide view, so it fills one eye. In close-ups nothing
-- nearer than WuWaControls_CloseUpNearClip is drawn, kept 10 cm short of the
-- game's focus, the centre trace and anyone found in the 2D frame (distances
-- from the eye, after the close-up move); 10 cm is the game's own plane. The
-- request is sent every frame and lapses by itself if the script stops.
local nearclip={sent=-1}
function nearclip.setting() return number("WuWaControls_CloseUpNearClip",10,10,50) end
function nearclip.wanted(dolly)
    local want=nearclip.setting()
    if want<=10 then return 0 end
    local room=want
    local function keep(d) if type(d)=="number" and d==d then room=math.min(room,d-dolly-10) end end
    keep(lens.subject); keep(lens.live_focus); keep(lens.subject_trace); keep(lens.frame_nearest)
    if room<=10 then return 0 end
    return math.floor(room)
end
function nearclip.publish(cm)
    if cm>0 or nearclip.sent~=0 then set("WuWaControls_NearClipNow",tostring(cm)) end
    nearclip.sent=cm
end
function nearclip.text(cm)
    return cm>0 and lens.part("hiding anything nearer than %s cm",string.format("%d",cm)) or ""
end
-- The nearest near side of anyone in the 2D frame, from the game camera.
function nearclip.nearest(found)
    local n=nil
    for _,c in ipairs(found or {}) do if not n or c.near<n then n=c.near end end
    return n
end
function nearclip.rescan(pos,rot,fov)
    local ok,found=pcall(people.scan,pos,rot,fov)
    if ok then lens.frame_nearest=nearclip.nearest(found) end
end
-- Hide characters at your eyes (test 16). The near clip slices characters open
-- (recorded 15 Oct: Rover's head cut, the inside of the face showing), so a
-- character is hidden whole instead: one whose bones come within REACH of an
-- eye while none of its bones is inside the 2D frame (the game camera's 16:9
-- frustum, what the flat shot shows; hider.inside). Its primitives leave the main pass, so
-- its shadow stays. It comes back when it enters the frame, at a cut that no
-- longer qualifies it, when the close-up ends or when the option goes off.
-- With the option off (the default), finding one asks the VR menu for a short
-- note naming the shortcut (WuWaControls_NearSeen).
--
-- Which meshes: WasRecentlyRendered was false for 425 of 428 skeletal meshes in
-- a dialogue (15 Oct sim), on-screen people included, so it is not used. The
-- component's world Bounds (a plain property) finds those near the camera;
-- hidden actors (the party members not on the field are parked hidden at the
-- player) and hidden components are skipped. Bounds of blueprint templates are
-- zero. Reading all ~400 meshes at once cost 14-18 ms, so a background pass reads
-- 64 a frame and keeps those within 8 m; each judgement then reads only those.
local hider={owners={},next=0,reach=30,was_on=nil,names={}}
local nearby={set={},running=false,again=0,passes=0}
local function hdist(a,b) return math.sqrt((a.x-b.x)^2+(a.y-b.y)^2+(a.z-b.z)^2) end
local function hcount(set_) local n=0; for _ in pairs(set_) do n=n+1 end; return n end
local function hclock() return os and os.clock and os.clock() or 0 end
-- World bounds: centre and sphere radius, or nil (unreadable, or a template's zero bounds).
function nearby.bounds(m)
    local b=m.Bounds
    if not b then return nil end
    local c=b.Origin and point(b.Origin)
    local r=b.SphereRadius
    if not valid(c) or type(r)~="number" or not (r>0) then return nil end
    return c,r
end
function nearby.start()
    nearby.list=people.objects("Class /Script/Engine.SkeletalMeshComponent") or {}
    nearby.i=1; nearby.found={}; nearby.running=true; nearby.pass_ms=0
end
-- Who was near stays known through a wide shot (where they are is read fresh each time); faces.pass forgets them.
function nearby.rest() nearby.list=nil; nearby.running=false; nearby.again=0 end
-- Continue the pass by up to BUDGET meshes; true when it completes now.
function nearby.step(pos,budget)
    if not nearby.running then return false end
    local t0=hclock()
    local list,n=nearby.list,0
    while nearby.i<=#list and n<budget do
        local m=list[nearby.i]; nearby.i=nearby.i+1; n=n+1
        pcall(function()
            if not alive(m) then return end
            local c,r=nearby.bounds(m)
            if c and hdist(c,pos)-r<=800 then nearby.found[#nearby.found+1]=m end
        end)
    end
    nearby.pass_ms=nearby.pass_ms+(hclock()-t0)*1000
    if nearby.i<=#list then return false end
    nearby.set,nearby.list,nearby.running=nearby.found,nil,false
    nearby.listed=#list; nearby.passes=nearby.passes+1
    return true
end
function hider.fname(name)
    if type(name)~="string" then return name end
    if hider.strlib==nil then
        local k=api:find_uobject("Class /Script/Engine.KismetStringLibrary")
        hider.strlib=k and k:get_class_default_object() or false
    end
    return hider.strlib and hider.strlib:Conv_StringToName(name) or name
end
function hider.components(owner,path)
    if not owner then return nil end
    hider.classes=hider.classes or {}
    local class=hider.classes[path]
    if class==nil then class=api:find_uobject(path) or false; hider.classes[path]=class end
    if not class then return nil end
    local ok,list=pcall(function() return owner:K2_GetComponentsByClass(class) end)
    return ok and type(list)=="table" and #list>0 and list or nil
end
-- WuWa's character rigs (15 Oct, 254 bones): ~25 biped joints named Bip001...,
-- fingers, and ~150 hair and cloth bones (Bone_Hair..., Bone_Piao...), so bones
-- sampled by index were mostly hair and missed hands. Body joints by name, finger
-- tips included; then a few sampled bones for hair and cloth. Rigs without them
-- (the companion) are sampled. Read once per mesh.
local joint_names={"Bip001Pelvis","Bip001Spine","Bip001Spine1","Bip001Spine2","Bip001Neck","Bip001Head"}
for _,side in ipairs({"L","R"}) do
    for _,part in ipairs({"Clavicle","UpperArm","Forearm","Hand","Finger02","Finger12","Finger22","Finger32","Finger42",
        "Thigh","Calf","Foot","Toe0"}) do joint_names[#joint_names+1]="Bip001"..side..part end
end
function hider.bones(m)
    local key=m:get_address()
    local names=hider.names[key]
    if names then return names end
    names={}
    for _,joint in ipairs(joint_names) do
        local name=hider.fname(joint)
        if m:GetBoneIndex(name)>=0 then names[#names+1]=name end
    end
    local n=m:GetNumBones()
    if type(n)=="number" and n>0 then
        local extra=#names>=8 and 8 or 24
        for i=0,n-1,math.max(1,math.floor(n/extra)) do names[#names+1]=m:GetBoneName(i) end
    end
    hider.cached=(hider.cached or 0)+1
    if hider.cached>256 then hider.names={}; hider.cached=1 end
    hider.names[key]=names
    return names
end
-- In the flat shot: inside the game camera's 16:9 frustum with a 1.7 degree
-- margin, and at least 10 cm deep (the game's own near clip draws nothing
-- nearer). A fixed 10 cm margin (test 16) counted a neck 5 cm under the
-- camera as in the shot, so a head filling one eye was kept (15 Oct, shot 9).
function hider.inside(fr,p)
    local v={x=p.x-fr.pos.x,y=p.y-fr.pos.y,z=p.z-fr.pos.z}
    local d=v.x*fr.f.x+v.y*fr.f.y+v.z*fr.f.z
    if d<10 or d>3000 then return false end
    local x=v.x*fr.right.x+v.y*fr.right.y
    local z=v.x*fr.up.x+v.y*fr.up.y+v.z*fr.up.z
    return math.abs(x)<=d*(fr.th+0.03) and math.abs(z)<=d*(fr.tv+0.03)
end
-- The two eyes: the game camera, moved by Close-up match, 3.2 cm to each side.
function hider.eyes(ctx,fr)
    local f=fr.f
    local b={x=ctx.pos.x+f.x*ctx.dolly,y=ctx.pos.y+f.y*ctx.dolly,z=ctx.pos.z+f.z*ctx.dolly}
    return {{x=b.x-fr.right.x*3.2,y=b.y-fr.right.y*3.2,z=b.z},{x=b.x+fr.right.x*3.2,y=b.y+fr.right.y*3.2,z=b.z}}
end
-- Near an eye, and inside the 2D frame, over the character's visible skeletal
-- meshes (face, body and props can be separate meshes; at most 4).
function hider.judge(e,fr,eyes)
    local list=hider.components(e.owner,"Class /Script/Engine.SkeletalMeshComponent") or e.meshes
    local near,count,used=false,0,0
    for _,m in ipairs(list) do
        if used>=4 then break end
        local okv,shown=pcall(function() return m.bVisible~=false and m.bHiddenInGame~=true end)
        if okv and shown then
            used=used+1
            local okn,names=pcall(hider.bones,m)
            for _,name in ipairs(okn and names or {}) do
                local ok,pt=pcall(function() local p=point(m:GetSocketLocation(name)); return valid(p) and p or nil end)
                if ok and pt then
                    count=count+1
                    if hdist(pt,eyes[1])<hider.reach or hdist(pt,eyes[2])<hider.reach then near=true end
                    if hider.inside(fr,pt) then return near,true,count end
                end
            end
        end
    end
    return near,false,count
end
function hider.find(ctx)
    local fr=people.frame(ctx.pos,ctx.rot,ctx.fov)
    local eyes=hider.eyes(ctx,fr)
    local owners,meshes={},0
    for _,m in ipairs(nearby.set) do
        pcall(function()
            if not alive(m) then return end
            local c,r=nearby.bounds(m)
            if not c or math.min(hdist(c,eyes[1]),hdist(c,eyes[2]))-r>hider.reach then return end
            if m.bVisible==false or m.bHiddenInGame==true then return end
            local owner=m:get_outer()
            if owner and owner.bHidden==true then return end
            meshes=meshes+1
            local key=owner and owner:get_address() or m:get_address()
            owners[key]=owners[key] or {owner=owner,meshes={}}
            table.insert(owners[key].meshes,m)
        end)
    end
    -- Hidden characters are judged again from what was kept.
    for key,e in pairs(hider.owners) do if not owners[key] then owners[key]={owner=e.owner,meshes=e.meshes} end end
    local hide,framed,bones={},{},0
    for key,e in pairs(owners) do
        local near,inside,n=hider.judge(e,fr,eyes)
        bones=bones+n
        if inside then framed[key]=true elseif near then hide[key]=e end
    end
    return hide,framed,bones,meshes
end
function hider.hide(key,e)
    local done={}
    for _,c in ipairs(hider.components(e.owner,"Class /Script/Engine.PrimitiveComponent") or e.meshes) do
        pcall(function()
            if c.bRenderInMainPass~=false then c:SetRenderInMainPass(false); done[#done+1]=c end
        end)
    end
    hider.owners[key]={owner=e.owner,meshes=e.meshes,comps=done}
end
function hider.show(key)
    local e=hider.owners[key]
    if not e then return end
    for _,c in ipairs(e.comps) do pcall(function() if alive(c) then c:SetRenderInMainPass(true) end end) end
    hider.owners[key]=nil
end
function hider.restore(why)
    if next(hider.owners)==nil then return end
    for key in pairs(hider.owners) do hider.show(key) end
    functions.log_info("[WuWaHide] shown again ("..why..")")
end
-- ctx: this frame's close-up (lens.update), or nil outside one.
function hider.tick(ctx)
    local on=enabled("WuWaControls_HideNearCharacters")
    if on~=hider.was_on then hider.was_on=on; hider.next=0 end
    if not on then hider.restore("off") end
    if not ctx then
        hider.restore("close-up ended"); hider.next=0
        if nearby.running then nearby.rest() end
        return
    end
    if not (on or enabled("WuWaControls_NearHint")) then return end
    -- lens.update reads everyone anew at each cut and about every 2 s (faces.pass); judged again when a pass ends.
    if ctx.cut then hider.next=0 end
    if lens.pass_done then
        if hider.pending then hider.pending=false; hider.next=0 end
    end
    if ctx.frames<hider.next then return end
    -- At each cut and the pass after it; within a shot about every 1.5 s while hiding is on.
    hider.next=on and ctx.frames+48 or math.huge
    hider.pending=nearby.running
    local t0=hclock()
    local hide,framed,bones,meshes=hider.find(ctx)
    if on then
        for key in pairs(hider.owners) do
            if framed[key] or (ctx.cut and not hide[key]) then hider.show(key) end
        end
        for key,e in pairs(hide) do if not hider.owners[key] then hider.hide(key,e) end end
    elseif next(hide)~=nil then
        set("WuWaControls_NearSeen","1")
    end
    if ctx.cut or next(hide)~=nil or next(hider.owners)~=nil then
        functions.log_info(string.format(
            "[WuWaHide] shot=%d %s%s at_eyes=%d in_frame=%d hidden=%d meshes=%d/%d bones=%d %.1f ms (pass %d of %s meshes, %.1f ms)",
            lens.shot,on and "hiding" or "note",ctx.cut and " cut" or "",hcount(hide),hcount(framed),hcount(hider.owners),
            meshes,#nearby.set,bones,(hclock()-t0)*1000,nearby.passes,tostring(nearby.listed or "-"),nearby.pass_ms or 0))
    end
end
-- Where people really are (4.0.1). On 1 Jan 2027 the eye ended inside Rover's head: the game focused at 130 cm,
-- her face was 75 cm from the camera (measured from both eyes of the recording; 50 to 75 % of the focus distance in
-- five shots of six), and people.scan missed her: story performers are no Engine.Character, and one character far
-- behind was enough for it to stop looking. So the body joints of everyone within 8 m are read (the same background
-- pass as hider's), and the eye keeps HEAD cm from every head bone ahead (the face is about 10 cm in front of it) and
-- BODY cm from other joints and from heads beside it, all along its way from the game camera.
local faces={HEAD=45,BODY=30,ALONE=0.35,near=25,rigs={},fresh={},close={},rigged=0}
faces.joints={"Bip001Head","Bip001Neck","Bip001Spine2","Bip001LUpperArm","Bip001RUpperArm","Bip001LForearm","Bip001RForearm",
    "Bip001LHand","Bip001RHand"}
function faces.key(i)
    faces.keys=faces.keys or {}
    local name=faces.keys[i]
    if not name then name=hider.fname(faces.joints[i]); faces.keys[i]=name end
    return name
end
-- The joints a mesh has, the head first; false without a head (weapons, hair, animals). Read once per mesh and pass:
-- the game puts new objects at the addresses of old ones, so what a pass finds is looked up anew (into: its own list).
function faces.rig(m,into)
    local rigs=into or faces.rigs
    local address=m:get_address()
    local rig=rigs[address]
    if rig~=nil then return rig end
    rig=false
    if m:GetBoneIndex(faces.key(1))>=0 then
        rig={faces.key(1)}
        for i=2,#faces.joints do if m:GetBoneIndex(faces.key(i))>=0 then rig[#rig+1]=faces.key(i) end end
    end
    rigs[address]=rig
    return rig
end
-- How far along the view the eye may go before it is nearer than reach to a point; nil: never nearer.
function faces.stop(t,off,reach)
    if t<=0 or off>=reach then return nil end
    return math.max(0,t-math.sqrt(reach*reach-off*off))
end
-- Everyone near the game camera: the head's depth, whether the flat shot shows it, and the way free before them.
function faces.read(pos,rot,fov,meshes)
    local fr=people.frame(pos,rot,fov)
    local list,room,skipped,seen={},nil,0,{}
    for _,m in ipairs(meshes) do
        pcall(function()
            if not alive(m) then return end
            local rig=faces.rig(m)
            if not rig then return end
            local owner=m:get_outer()
            local key=owner and owner:get_address() or m:get_address()
            if seen[key] then return end   -- body, face and hair can be separate meshes on the same bones
            if m.bVisible==false or m.bHiddenInGame==true or owner and owner.bHidden==true then skipped=skipped+1; return end
            local one
            for i,name in ipairs(rig) do
                local p=point(m:GetSocketLocation(name))
                if valid(p) then
                    local v={x=p.x-pos.x,y=p.y-pos.y,z=p.z-pos.z}
                    local t=v.x*fr.f.x+v.y*fr.f.y+v.z*fr.f.z
                    local off=math.sqrt(math.max(0,v.x^2+v.y^2+v.z^2-t*t))
                    local stop=faces.stop(t,off,i==1 and off<t and faces.HEAD or faces.BODY)
                    if stop and (not room or stop<room) then room=stop end
                    if i==1 then
                        seen[key]=true
                        local x=math.abs(v.x*fr.right.x+v.y*fr.right.y)
                        local z=math.abs(v.x*fr.up.x+v.y*fr.up.y+v.z*fr.up.z)
                        -- A head bone sits low in the head: 12 cm of margin around the flat picture.
                        one={mesh=m,t=t,off=off,angle=off/math.max(t,1),inside=t>10 and x<=t*fr.th+12 and z<=t*fr.tv+12}
                        if t<-100 or off>200 then break end   -- nothing of them is in the way
                    end
                elseif i==1 then return end
            end
            if one then list[#list+1]=one end
        end)
    end
    return list,room,skipped
end
-- The person a shot is about: the head in the picture nearest its middle, not behind what the game focuses on.
function faces.subject(list,focus)
    local best
    for _,h in ipairs(list) do
        if h.inside and h.t<=focus+30 and (not best or h.angle<best.angle) then best=h end
    end
    return best
end
function faces.text(list,room,skipped)
    local near={}
    for _,h in ipairs(list) do if h.t>0 and h.t<600 then near[#near+1]=h end end
    table.sort(near,function(a,b) return a.t<b.t end)
    local out={}
    for i=1,math.min(4,#near) do out[i]=string.format("%.0f/%.0f%s",near[i].t,near[i].off,near[i].inside and "" or " out") end
    return string.format("heads=%d [%s] free=%s hidden_rigs=%d",#list,table.concat(out,", "),room and string.format("%.0f",room) or "all",skipped or 0)
end
-- At a cut, and again when the background pass after it has read everyone: who the shot is about and how far the eye
-- may go. Within a shot only someone coming nearer changes it (4 cm of slack, so that a nodding head does not rock
-- the view); the game camera's own move counts as in lens.follow.
function faces.pick(pos,rot,fov)
    local list,room,skipped=faces.read(pos,rot,fov,nearby.set)
    lens.heads=faces.text(list,room,skipped)
    faces.close={}
    for _,h in ipairs(list) do if h.t>-100 and h.t<500 and h.off<200 then faces.close[#faces.close+1]=h.mesh end end
    lens.room,lens.room_pos,lens.room_f=room,pos,lens.forward(rot)
    local who=lens.subject_focus and faces.subject(list,lens.subject_focus)
    if who then
        lens.subject,lens.cut_subject,lens.subject_kind=who.t,who.t,"subject"
        lens.cut_pos,lens.cut_f=pos,lens.room_f
    elseif lens.subject_kind=="subject" then
        lens.subject,lens.cut_subject,lens.subject_kind=lens.subject_focus,lens.subject_focus,"game focus"
        lens.cut_pos,lens.cut_f=pos,lens.room_f
    end
    return #list>0
end
function faces.room(pos)
    if not lens.room then return nil end
    local a,f=lens.room_pos,lens.room_f
    return math.max(0,lens.room-((pos.x-a.x)*f.x+(pos.y-a.y)*f.y+(pos.z-a.z)*f.z))
end
function faces.watch(pos,rot,fov)
    local _,room=faces.read(pos,rot,fov,faces.close)
    local had=faces.room(pos)
    if room and (not had or room<had-4) then lens.room,lens.room_pos,lens.room_f=room,pos,lens.forward(rot) end
end
-- The background pass over every mesh: at each cut, then every 2 s while characters at your eyes are hidden, else
-- every 6 s; true in the frame it completes. With nobody known (a scene's first close-up, or none for half a minute) it
-- runs through at once, hidden in the cut.
function faces.pass(pos,cut,frames,hiding)
    if cut and now()-(faces.read_at or 0)>30 then nearby.set={} end
    if cut or (not nearby.running and frames>=nearby.again) then nearby.start(); faces.rigged=0; faces.fresh={} end
    local all=cut and #nearby.set==0 and frames>=(faces.empty_until or 0)
    local done=nearby.step(pos,all and 4096 or 64)
    -- Their bones are looked up as they are found, a few a frame.
    local found=done and nearby.set or nearby.found or {}
    while faces.rigged<#found do faces.rigged=faces.rigged+1; pcall(faces.rig,found[faces.rigged],faces.fresh) end
    if done then faces.rigs=faces.fresh; faces.read_at=now(); nearby.again=frames+(hiding and 64 or 192); faces.empty_until=#nearby.set==0 and frames+64 or 0 end
    return done
end
-- At a cut: the subject is the game's real focus, or nothing (the eye stays at
-- the game camera). No guesses: the centre trace passes through characters and
-- a far wall moved the eye through Shorekeeper in 3i; the people search picked
-- someone 18 m away. People are only used to stay behind anyone in front.
function lens.pick(pcm,pos,rot,fov)
    local pawn=api:get_local_pawn(0); local pc=api:get_player_controller(0)
    lens.subject_focus=lens.real_focus(pcm)
    lens.live_focus=lens.subject_focus
    lens.subject_trace,lens.trace_error=lens.blocked(pawn or pc,pawn,pos,lens.forward(rot))
    lens.subject_entry,lens.foreground_entry,lens.foreground,lens.people_stats,lens.people_seen=nil,nil,nil,nil,nil
    lens.frame_nearest=nil
    lens.subject=lens.subject_focus
    lens.subject_kind=lens.subject and "game focus" or nil
    local ok_faces,heads_known=pcall(faces.pick,pos,rot,fov)
    if not ok_faces then lens.heads="heads: error "..tostring(heads_known):sub(1,80); lens.room=nil; heads_known=false end
    local behind=lens.subject and number("WuWaControls_LensSubject",0,0,1)==0
    -- The near clip needs anyone in the 2D frame, with or without a focus.
    if behind or nearclip.setting()>10 then
        local ok,found,stats=pcall(people.scan,pos,rot,fov,heads_known)
        if ok then lens.people_stats=stats else lens.people_stats="error "..tostring(found):sub(1,80); found=nil end
        lens.people_seen=found and #found or nil
        lens.frame_nearest=nearclip.nearest(found)
        for _,c in ipairs(behind and found or {}) do
            if c.t<lens.subject-40 and c.near<lens.subject-30 and (not lens.foreground or c.near<lens.foreground) then lens.foreground=c.near end
        end
    end
end
-- Within a shot. Track the camera (default): during the shot's first second a
-- focus that arrives or changes is adopted (the game often sets it a few frames
-- after the cut); after that only the game camera's own move along the cut's
-- view changes the distance, so focus pulls cannot move you. The live focus
-- is still read: the eye never goes past what the game focuses on.
function lens.follow(pcm,pos,rot,fov,how)
    local pawn=api:get_local_pawn(0); local pc=api:get_player_controller(0)
    lens.subject_trace=lens.blocked(pawn or pc,pawn,pos,lens.forward(rot))
    lens.live_focus=lens.real_focus(pcm)
    pcall(faces.watch,pos,rot,fov)
    if how==0 then
        local settling=lens.cut_time and now()-lens.cut_time<1.0
        if settling and lens.live_focus and math.abs(lens.live_focus-(lens.subject_focus or 0))>1 then
            lens.subject_focus=lens.live_focus
            lens.subject,lens.cut_subject,lens.subject_kind=lens.live_focus,lens.live_focus,"game focus"
            lens.cut_pos,lens.cut_f=pos,lens.forward(rot)
            pcall(faces.pick,pos,rot,fov)
            return
        end
        if lens.cut_pos and lens.cut_subject then
            local moved=(pos.x-lens.cut_pos.x)*lens.cut_f.x+(pos.y-lens.cut_pos.y)*lens.cut_f.y+(pos.z-lens.cut_pos.z)*lens.cut_f.z
            lens.subject=math.max(10,lens.cut_subject-moved)
        end
        return
    end
    -- Follow the focus (3h behaviour): the subject is the live focus.
    if lens.live_focus and lens.subject_kind~="subject" then lens.subject=lens.live_focus end
end
function lens.update()
    local pc=api:get_player_controller(0)
    local pcm=pc and pc.PlayerCameraManager
    local strength=number("WuWaControls_LensMatch",75,0,150)/100
    -- How close the eye may come to the subject. The old fixed 60 cm capped
    -- the effect at about 40% for the game's usual 1-2 m focus distances; in
    -- the headset 10 cm suited best (test 3d).
    local nearest=number("WuWaControls_LensNearest",10,5,150)
    -- The diorama multiplies eye separation, so a cm move would cross the eyes there;
    -- it has its own camera offsets instead (VR_WuWaDiorama*Offset).
    local paused=mode~=0 or enabled("WuWaControls_EffectiveScreen") or enabled("WuWaControls_EffectiveMonoTheatre") or
        enabled("WuWaDiorama_Enabled")
    local clipping=nearclip.setting()>10
    local hiding=enabled("WuWaControls_HideNearCharacters") or enabled("WuWaControls_NearHint")
    lens.ctx=nil
    if (strength<=0 and not clipping and not hiding) or paused or not pcm then
        lens.dolly=0; lens.pos=nil; nearclip.publish(0)
        if pcm then dof.update(pcm,pcm:GetFOVAngle(),0) end
        if strength<=0 then lens.publish(lens.part("Off"),dof.text())
        elseif paused then lens.publish(lens.part(enabled("WuWaDiorama_Enabled") and "Paused in the diorama" or
            "Paused: game camera in full VR only"),dof.text()) end
        return
    end
    local fov=pcm:GetFOVAngle()
    local pos,rot=point(pcm:GetCameraLocation()),rotator(pcm:GetCameraRotation())
    if type(fov)~="number" or fov~=fov or not valid(pos) or not rot then lens.dolly=0; lens.pos=nil; nearclip.publish(0); return end
    if fov>60 or fov<5 then
        lens.dolly=0; lens.pos=nil; nearclip.publish(0); dof.update(pcm,fov,0)
        lens.publish(lens.part("Waiting for a close-up (lens now %s degrees)",string.format("%.0f",fov)),dof.text()); return
    end
    -- A cut is a jump of the game camera: the subject is picked again and the
    -- eye moves at once. Within a shot it is followed and the eye eases.
    local cut=not lens.pos
    if not cut then
        local d=math.sqrt((pos.x-lens.pos.x)^2+(pos.y-lens.pos.y)^2+(pos.z-lens.pos.z)^2)
        local a=lens.forward(rot); local b=lens.forward(lens.rot)
        cut=d>50 or a.x*b.x+a.y*b.y+a.z*b.z<math.cos(math.rad(10))
    end
    lens.pos,lens.rot=pos,rot
    lens.frames=(lens.frames or 0)+1
    local how=number("WuWaControls_LensFollow",0,0,2)
    local ok_pass,everyone=pcall(faces.pass,pos,cut,lens.frames,hiding)
    lens.pass_done=ok_pass and everyone
    if cut then
        lens.shot=lens.shot+1
        lens.pick(pcm,pos,rot,fov)
        lens.cut_pos,lens.cut_f,lens.cut_subject,lens.cut_time=pos,lens.forward(rot),lens.subject,now()
        lens.next_follow=lens.frames+8
        lens.next_people=lens.frames+16
        lens.look_again=not lens.pass_done
    elseif lens.pass_done and lens.look_again then
        -- The first pass since the cut has read everyone: people who came with it count now.
        lens.look_again=false
        local before=lens.heads
        pcall(faces.pick,pos,rot,fov)
        if lens.heads~=before then functions.log_info(string.format("[WuWaLens] shot=%d people read: %s subject=%s",lens.shot,lens.heads,
            lens.subject and string.format("%.0f (%s)",lens.subject,lens.subject_kind) or "none")) end
    elseif how~=1 and lens.frames>=(lens.next_follow or 0) then
        lens.next_follow=lens.frames+8
        local ok=pcall(lens.follow,pcm,pos,rot,fov,how)
        if not ok then lens.subject_entry,lens.foreground_entry=nil,nil end
    end
    -- People move within a shot: look again about twice a second while the near clip is on.
    if not cut and clipping and lens.frames>=(lens.next_people or 0) then
        lens.next_people=lens.frames+16
        nearclip.rescan(pos,rot,fov)
    end
    if not lens.subject then
        lens.dolly=0; lens.eased_at=nil; dof.update(pcm,fov,0)
        lens.ctx={pos=pos,rot=rot,fov=fov,cut=cut,dolly=0,frames=lens.frames}
        local clip=nearclip.wanted(0)
        nearclip.publish(clip)
        if cut then
            functions.log_info(string.format("[WuWaLens] shot=%d fov=%.1f subject=none people=%s [%s] trace=%s near_clip=%d %s",
                lens.shot,fov,tostring(lens.people_seen or "-"),tostring(lens.people_stats or ""),
                tostring(lens.subject_trace and math.floor(lens.subject_trace) or "none"),clip,tostring(lens.heads)))
        end
        lens.publish(lens.part("Close-up at %s degrees: the game sets no focus in this shot, view at the game camera",
            string.format("%.0f",fov)),nearclip.text(clip),dof.text()); return
    end
    -- The subject keeps strength^1 of its 2D size: distance d becomes d*k^strength.
    local k=math.tan(math.rad(fov)/2)/math.tan(math.rad(90)/2)
    local d=lens.subject
    -- The closest distance counts from the face, and never less than faces.HEAD from the head bone.
    local person=lens.subject_kind=="subject"
    if person then nearest=math.max(nearest+10,faces.HEAD) end
    local target=math.max(0,d-math.max(nearest,d*k^strength))
    -- Nobody found: the focus is no proof of where a person stands (see faces), so only a part of the way.
    if not person then target=math.min(target,d*faces.ALONE) end
    if lens.subject_trace then target=math.min(target,math.max(0,lens.subject_trace-nearest)) end
    -- Never past what the game focuses on (3i: pushed past the focused person,
    -- the blur's focus ended 10 cm away and smeared everything).
    if lens.live_focus then target=math.min(target,math.max(0,lens.live_focus-nearest)) end
    -- Someone in front of the subject (over-the-shoulder): stay at least 30 cm behind them.
    local held=false
    if lens.foreground then
        local limit=math.max(0,lens.foreground-math.max(nearest,30))
        if limit<target then target=limit; held=true end
    end
    local room=faces.room(pos)
    if room and room<target then target=room end
    -- Without the game's focus or a person the trace is only a guess (often a far wall): at most 1 m.
    if lens.subject_kind=="trace" then target=math.min(target,100) end
    -- Ease toward the target within a shot (0.35 s, at most 1.5 m/s); jump at a cut.
    local t=now()
    if cut or not lens.eased_at or type(lens.dolly)~="number" then
        lens.dolly=target
    else
        local dt=t-lens.eased_at
        if not (dt>0) then dt=1/45 end
        dt=math.min(dt,0.1)
        local step=(target-lens.dolly)*(1-math.exp(-dt/0.35))
        local cap=150*dt
        lens.dolly=lens.dolly+math.max(-cap,math.min(cap,step))
    end
    lens.eased_at=t
    local dolly=lens.dolly
    dof.update(pcm,fov,dolly,person and d or nil)
    lens.ctx={pos=pos,rot=rot,fov=fov,cut=cut,dolly=dolly,frames=lens.frames}
    local clip=nearclip.wanted(dolly)
    nearclip.publish(clip)
    local text=lens.part("Close-up at %s degrees: %s %s m away, moved %s m nearer",string.format("%.0f",fov),
        lens.subject_kind or "subject",string.format("%.1f",d/100),string.format("%.1f",dolly/100))
    local stop=""
    if held then stop=lens.part("held behind the person in front (%s m)",string.format("%.1f",lens.foreground/100))
    elseif dolly>0 and d-dolly<=nearest+1 then stop=lens.part("stopped at the closest %s cm",string.format("%.0f",nearest)) end
    if cut then
        functions.log_info(string.format("[WuWaLens] shot=%d fov=%.1f subject=%.0f (%s) people=%s [%s] foreground=%s focus=%s trace=%s dolly=%.0f strength=%.2f nearest=%.0f near_clip=%d %s%s",
            lens.shot,fov,d,tostring(lens.subject_kind),tostring(lens.people_seen or "-"),tostring(lens.people_stats or ""),
            tostring(lens.foreground and math.floor(lens.foreground) or "none"),
            tostring(lens.subject_focus and math.floor(lens.subject_focus) or "none"),
            tostring(lens.subject_trace and math.floor(lens.subject_trace) or "none"),dolly,strength,nearest,clip,tostring(lens.heads),
            lens.trace_error and (" trace_error="..lens.trace_error) or ""))
    end
    lens.publish(text,stop,nearclip.text(clip),dof.text())
end
-- Story camera nudge (1.2.4). In full VR no single distance suits every story shot, so the
-- player moves the eye along the game camera's own view for the shot: L3 + Y nearer, L3 + X
-- back, L3 + Y + X back to zero (keyboard Page Up / Page Down / Home). It rides on the game
-- camera and Close-up match like the close-up move does, so it keeps following the shot's own
-- camera work (freecam does not), and goes back to zero at the next cut unless the player keeps
-- it for the whole scene. A story shot: the plot is running (wuwa_auto_cinema.lua, through
-- WuWaControls_StoryScene) or the game uses a close-up lens (60 degrees or less).
function story.input(p,delta)
    local keys=number("WuWaControls_StoryNudgeKeys",0,-1,2)
    local l3=p and has(p.wButtons,B.L3)
    local y,x=l3 and has(p.wButtons,B.Y),l3 and has(p.wButtons,B.X)
    local reset=(y and x) or keys==2
    local dir=0
    if y~=x then dir=y and 1 or -1 elseif keys==1 or keys==-1 then dir=keys end
    if not story.active then story.held_since=nil; story.reset_held=reset; return end
    if reset and not story.reset_held and story.offset~=0 then
        functions.log_info(string.format("[WuWaStory] nudge reset by the player (was %+.0f cm)",story.applied))
        story.offset=0
    end
    story.reset_held=reset
    if reset or dir==0 then
        if story.held_since then
            story.held_since=nil
            functions.log_info(string.format("[WuWaStory] nudge %+.0f cm (shot %d, lens %.0f degrees)",story.applied,story.shot,story.fov or 0))
        end
        return
    end
    local t=now(); story.held_since=story.held_since or t
    -- Fine for the first half second (a tap is a couple of cm), then quicker.
    local speed=t-story.held_since<0.5 and 15 or 45
    story.offset=math.max(-150,math.min(story.reach or 100,story.offset+dir*speed*delta))
end
function story.update()
    story.active=false
    local paused=mode~=0 or enabled("WuWaControls_EffectiveScreen") or enabled("WuWaControls_EffectiveMonoTheatre") or
        enabled("WuWaDiorama_Enabled")
    local pc=api:get_player_controller(0)
    local pcm=pc and pc.PlayerCameraManager
    local fov,pos,rot
    if enabled("WuWaControls_StoryNudge") and not paused and pcm then
        fov=pcm:GetFOVAngle()
        pos,rot=point(pcm:GetCameraLocation()),rotator(pcm:GetCameraRotation())
    end
    if type(fov)~="number" or fov~=fov or not valid(pos) or not rot then
        story.offset=0; story.applied=0; story.pos=nil
    else
        local scene=enabled("WuWaControls_StoryScene") or (fov>=5 and fov<=60)
        -- A cut is a jump of the game camera (the same test as Close-up match).
        local cut=not story.pos
        if not cut then
            local d=math.sqrt((pos.x-story.pos.x)^2+(pos.y-story.pos.y)^2+(pos.z-story.pos.z)^2)
            local a,b=lens.forward(rot),lens.forward(story.rot)
            cut=d>50 or a.x*b.x+a.y*b.y+a.z*b.z<math.cos(math.rad(10))
        end
        story.pos,story.rot,story.fov=pos,rot,fov
        if cut then story.shot=story.shot+1 end
        local t=now()
        if scene then story.left_at=nil elseif not story.left_at then story.left_at=t end
        -- Half a second outside story shots ends the scene (a wide shot for a moment does not).
        if story.left_at and t-story.left_at>=0.5 then
            if story.offset~=0 then functions.log_info(string.format("[WuWaStory] story shots ended: nudge %+.0f cm back to 0",story.applied)) end
            story.offset=0
        else
            if cut and story.offset~=0 and number("WuWaControls_StoryNudgeKeep",0,0,1)==0 then
                functions.log_info(string.format("[WuWaStory] cut (shot %d): nudge %+.0f cm back to 0",story.shot,story.applied))
                story.offset=0
            end
            story.active=scene
        end
        -- Never through the person Close-up match aims at.
        story.reach=100
        if lens.ctx and lens.subject then
            -- Your own nudge may come nearer than Close-up match does, but not into a head found by its bones.
            local stop=number("WuWaControls_LensNearest",10,5,150)
            if lens.subject_kind=="subject" then stop=math.max(stop+10,faces.near) end
            story.reach=math.max(0,math.min(100,lens.subject-lens.dolly-stop))
        end
        story.applied=math.max(-150,math.min(story.reach,story.offset))
        -- The hider places the eyes from the close-up move: include the nudge.
        if lens.ctx then lens.ctx.dolly=lens.ctx.dolly+story.applied end
    end
    local text=story.active and string.format("%+.0f",story.applied) or ""
    if text~=story.sent then story.sent=text; set("WuWaControls_StoryNudgeNow",text) end
end
local function update_camera_before_draw()
    -- UGameViewportClient::Draw runs on the game thread after world simulation,
    -- before either eye. Calibrate BEFORE hiding a new head, then refresh its
    -- position here. Never integrate flight twice, replay input, or inspect
    -- UObjects in the stereo callback. Option changes are applied at the tick.
    if not camera_active or mode~=3 or not frame then late_anchor_report="inactive"; return end
    local ok,err=pcall(function()
        local pc=api:get_player_controller(0)
        if not pc or pc.bShowMouseCursor==true or enabled("WuWaControls_NativeMenu") then
            if mesh_cache then mesh_cache.look_blend=nil end
            frame=nil; restore_mesh(); mesh_mode=-1; late_anchor_report="menu"; return
        end
        if not camera_late or not late_update() then return end
        local pawn=api:get_local_pawn(0)
        local main,asset
        if pawn then main,asset=character_mesh(pawn) end
        if not pawn or pawn~=last_pawn or not matches_rig(mesh_cache,main,asset) or not alive(mesh_cache.mesh) then
            frame=nil; restore_mesh(); mesh_mode=-1; late_anchor_report="rig changed; waiting for next tick"; return
        end
        local pos=point(pawn:K2_GetActorLocation())
        if not valid(pos) then
            frame=nil; restore_mesh(); mesh_mode=-1; late_anchor_report="invalid pose"; return
        end
        pos=first_person_anchor(pawn,pos,mesh_cache)
        local rot,follow_game=first_person_rotation(pawn,mesh_cache,frame.game_rot)
        local yaw=first_person_offset_yaw(pawn,frame.game_rot.y,rot.y,follow_game)
        local f=number("WuWaControls_FirstForward",5,-100,100); local r=number("WuWaControls_FirstRight",0,-100,100)
        pos.x=pos.x+math.cos(yaw)*f-math.sin(yaw)*r
        pos.y=pos.y+math.sin(yaw)*f+math.cos(yaw)*r
        pos.z=pos.z+number("WuWaControls_FirstUp",9,-100,100)
        if valid(pos) then
            frame.pos=pos
            frame.rot=rot
            -- A completed game-view handover must use the current rotation
            -- arriving at the stereo callback. Cache the offset recipe too,
            -- otherwise the eye position would still follow last frame's yaw.
            frame.follow_game=follow_game and {yaw=yaw,forward=f,right=r} or nil
            late_anchor_report=mesh_cache.anchor and "before draw" or "waiting for head pose"
            update_mesh(pawn,true)
        end
    end)
    if not ok then
        frame=nil; restore_mesh(); mesh_mode=-1; late_anchor_report="unavailable"
        if last_error~=tostring(err) then functions.log_warn("WuWaControls late anchor: "..tostring(err)); last_error=tostring(err) end
    end
end
cb.on_pre_viewport_client_draw(function()
    update_camera_before_draw()
    -- The game camera is final for this frame here, so a cut is seen before either eye.
    local lens_ok,lens_err=pcall(lens.update)
    if not lens_ok then
        lens.dolly=0; lens.pos=nil; lens.ctx=nil; pcall(nearclip.publish,0); lens.publish(lens.part("Unavailable: %s",tostring(lens_err):sub(1,120)))
    end
    local story_ok,story_err=pcall(story.update)
    if not story_ok then
        story.active=false; story.offset=0; story.applied=0
        if story.error~=tostring(story_err) then story.error=tostring(story_err); functions.log_warn("[WuWaStory] "..story.error:sub(1,200)) end
    end
    local hide_ok,hide_err=pcall(hider.tick,lens.ctx)
    if not hide_ok then
        pcall(hider.restore,"error")
        if hider.error~=tostring(hide_err) then hider.error=tostring(hide_err); functions.log_warn("[WuWaHide] "..hider.error:sub(1,200)) end
    end
    -- The list is empty while Hide player IDs is off. It applies at any time, not only while recording: a hidden ID
    -- costs the player nothing.
    if uid.hide then
        local t=now()
        if not uid.class and t>=uid.look_at then
            -- LGUI's text class, found once: from then on the plugin sees every text the game makes.
            uid.look_at=t+2
            local class_ok,class=pcall(function() return uevr.api:find_uobject("Class /Script/LGUI.UIText") end)
            if class_ok and class then uid.class=true; set("WuWaPrivacy_TextClass",class:get_address()) end
        end
        local uid_ok,uid_err=pcall(uid.hide.tick,uid.hide,get("WuWaPrivacy_Texts"))
        if not uid_ok then
            pcall(uid.hide.restore,uid.hide)
            if uid.error~=tostring(uid_err) then uid.error=tostring(uid_err); functions.log_warn("[WuWaUID] "..uid.error:sub(1,200)) end
        end
        local confirmed=uid_ok and uid.hide.confirmed==true
        if confirmed~=uid.sent or t<uid.sent_at or t-uid.sent_at>=1 then
            set("WuWaPrivacy_Hidden",confirmed and "1" or "0"); uid.sent,uid.sent_at=confirmed,t
        end
    end
    if not enabled("WuWaControls_Recording") then
        if scene.recording then scene.recording=false; pcall(scene.log.reset,scene.log) end
        return
    end
    -- Scene info (1.2.6): what the game shows (quest, dialogue, banners, map, character) rides on the
    -- recording rows; wuwa_scene_log repeats each change on a few rows because the recorder drops some.
    local scene_info=nil
    if get("WuWaRecording_SceneInfo")~="false" then
        scene.recording=true
        local t=now()
        local ticked,tick_err=pcall(scene.log.tick,scene.log,t)
        if not ticked and scene.error~=tostring(tick_err) then scene.error=tostring(tick_err); functions.log_warn("[WuWaScene] "..scene.error:sub(1,200)) end
        local took,taken=pcall(scene.log.take,scene.log,t)
        if took then scene_info=taken end
    end
    local ok,err=pcall(function()
        local pawn=api:get_local_pawn(0)
        local pc=api:get_player_controller(0)
        local control_rotation
        if pc and has_function(pc,"GetControlRotation") then
            local sampled,r=pcall(function() return rotator(pc:GetControlRotation()) end)
            if sampled then control_rotation=r end
        end
        local sample={tick=tick_sequence,clock=now(),mode=mode,motion=motion(),
            stick_override=number("WuWaControls_FullFollowLook",2,0,2),mesh_mode=number("WuWaControls_MeshMode",4,0,4),
            smooth_handover=enabled("WuWaControls_SmoothFullFollow"),
            handover_active=mesh_cache and mesh_cache.look_blend and mesh_cache.look_blend.from~=nil or false,
            game_view_active=mode==3 and motion()==3 and number("WuWaControls_FullFollowLook",2,0,2)==2 and now()<stick_view_until,
            movement_state=mesh_cache and mesh_cache.movement_state or nil,
            control_rotation=control_rotation,
            camera_active=camera_active,focused=focused,game_menu=game_menu,uevr_menu=functions.is_drawing_ui(),
            camera=frame,game=base,slot=selected,input=input and input.pad or nil,input_age=input and now()-input.at or nil,
            pawn=pawn and point(pawn:K2_GetActorLocation()) or nil,
            actor_yaw=pawn and math.deg(pawn_yaw(pawn)) or nil,
            anchor=mesh_cache and mesh_cache.anchor_report or nil,status=status,scene=scene_info,
            -- what the headset shows, so videos can label modes without guessing from the picture
            view=enabled("WuWaControls_EffectiveMonoTheatre") and "mono theatre"
                or enabled("WuWaControls_EffectiveScreen") and "stereo screen" or "full VR",
            diorama=enabled("WuWaDiorama_Enabled")}
        functions.dispatch_custom_event("WuWaControls.Input.v1",json.dump_string({motion_only=true,motion=sample}))
    end)
    if not ok then functions.log_warn("WuWaControls recording sample unavailable: "..tostring(err)) end
end)
cb.on_pre_calculate_stereo_view_offset(function(_,_,_,position,rotation)
    -- Only plain cached numbers here. UObjects are inspected on the engine tick.
    local p,r=point(position),point(rotation)
    if valid(p) and valid(r) then base={pos=p,rot=r} end
    if camera_active and frame and valid(frame.pos) and valid(frame.rot) then
        position.x=frame.pos.x; position.y=frame.pos.y; position.z=frame.pos.z
        local current_game=frame.follow_game
        if current_game and valid(r) then
            -- Pure cached math only; do not alter frame or advance a handover
            -- here. Both eyes start from the same animated head anchor.
            local old,new=current_game.yaw,math.rad(r.y)
            local dc,ds=math.cos(new)-math.cos(old),math.sin(new)-math.sin(old)
            position.x=position.x+dc*current_game.forward-ds*current_game.right
            position.y=position.y+ds*current_game.forward+dc*current_game.right
        else
            rotation.x=frame.rot.x; rotation.y=frame.rot.y; rotation.z=frame.rot.z
        end
    elseif mode==0 and (lens.dolly>0 or story.applied~=0) and valid(r) then
        -- Close-up match and the story nudge: along this frame's game camera view, same for both eyes.
        local f=lens.forward(r)
        local move=lens.dolly+story.applied
        position.x=position.x+f.x*move; position.y=position.y+f.y*move; position.z=position.z+f.z*move
    end
end)
cb.on_script_reset(function()
    set("WuWaControls_AdjustMode",false)
    game_menu=false
    if mesh_cache then mesh_cache.look_blend=nil end
    restore_mesh(); frame=nil; input=nil; slots={}; actions={}; focused=false; camera_active=false; camera_late=false
    set("WuWaControls_FirstPersonCamera",false); first_person_sent=false
    story.offset=0; story.applied=0; story.active=false; set("WuWaControls_StoryNudgeNow","")
    status="Polar controls stopped; camera and owned visibility released."; emit(nil,false)
end)
