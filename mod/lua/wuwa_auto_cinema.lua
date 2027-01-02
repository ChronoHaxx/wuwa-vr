-- Optional read-only detection. Native owns the expiring display lease; this
-- module never writes MonoTheatreMode, 2DScreenMode, portal or world scale.
-- Runs for automatic cinema and for the HUD page's "Story scenes in 16:9" and
-- "Character screen in the taller layout" (native says so in
-- WuWaControls_StoryLayoutDetect / WuWaControls_CharacterLayoutDetect; older backends lack them).
local M = {}
local MOVIE = "MediaPlayer /Game/Aki/UI/UIResources/UiPlot/VideoPlayer/CommonVideoPlayer.CommonVideoPlayer"
-- A film cut into a 3D story scene (4.0's prologue, 30 Dec 2026): the scene's sequence plays it over the whole view
-- with a player of its own, and in full VR that picture hangs on the head. The scene stays in 3D before and after it.
local SEQUENCE_MOVIE = "MediaPlayer /Game/Aki/Sequence/Common_Seq/Video/MP_SequenceV2.MP_SequenceV2"
local STORY = "Class /Script/LGUI.UIExtendToggleSpriteTransition"
-- The plot system's own state (test 17d): true for the whole dialogue whatever the
-- input device, also with the game UI hidden. Only for a lease-v2 or later backend, which
-- keeps it to the 16:9 story layout; automatic cinema still follows the plot-skip widget.
local PLOT = "TypeScriptGeneratedClass /Game/Aki/TypeScript/Game/Module/Sequence/PlotBlueprintFunctionLibrary.PlotBlueprintFunctionLibrary_C"
-- A story picture (test 17f): the plot view's full-screen UITexture "SprPhoto", shown
-- with alpha above zero and a real texture (T_CommonDefault_UI when empty). The view is
-- rebuilt for every dialogue, so the widget is found again while the plot runs, a few
-- widgets per tick. lease-v3 only, for automatic cinema.
local PICTURE = "Class /Script/LGUI.UITexture"
local PICTURE_SCAN, PICTURE_RETRY = 150, 2
-- The character screen (test 17g): its 3D scene is a streamed UI level far outside the
-- world, and while the screen is open the camera sits a few metres from the showroom's
-- floor reflection (2.4 m measured; 2.6 km after closing, while the level stays loaded
-- for minutes). lease-v4 only, for the taller layout on that screen.
local SHOWROOM = "Class /Script/Engine.PlanarReflectionComponent"
local SHOWROOM_OWNER, SHOWROOM_RANGE = "BP_UIShowRoom_C", 3000
-- The game's camera mode (5 Nov 2026, simulator): GetCameraMode(__WorldContext) on the camera
-- library's default object is 0 in normal play and 1 from an ultimate's key press until its shot
-- ends. lease-v5 only, for decoupled pitch and the diorama (WuWaControls_CameraDetect).
local CAMERA = "TypeScriptGeneratedClass /Game/Aki/TypeScript/Game/Camera/CameraBlueprintFunctionLibrary.CameraBlueprintFunctionLibrary_C"
local SKILL_CAMERA = 1
local function finite(v) return type(v) == "number" and v == v and math.abs(v) < math.huge end
local function kind(p) return p:get_class():get_fname():to_string() end
local function bool_getter(o, name)
    local fn = o:get_class():find_function(name)
    if not fn then return nil end
    local field = fn:get_child_properties()
    local p = fn:find_property("ReturnValue")
    if not field or field:get_fname():to_string() ~= "ReturnValue" or kind(field) ~= "BoolProperty"
        or field:get_next() or not p or kind(p) ~= "BoolProperty" or not p:is_param()
        or not p:is_return_param() or not p:is_out_param() or p:is_reference_param() then return nil end
    local result = fn(o)
    if type(result) == "boolean" then return result end
    return nil
end

function M.new(env)
    local s = {status = "Automatic mono off", token = nil, last_poll = nil, classes = nil}
    local function wanted()
        return env.get("VR_AutoCinema") == "true" or env.get("WuWaControls_StoryLayoutDetect") == "true"
            or env.get("WuWaControls_CharacterLayoutDetect") == "true" or env.get("WuWaControls_CameraDetect") == "true"
    end
    local api, hook = env.api, env.types and env.types.UObjectHook
    local function valid(o) return o ~= nil and api:to_uobject(o:get_address()) ~= nil end
    local function property(o, desc, name, wanted)
        local p = desc:find_property(name)
        if not p or kind(p) ~= wanted then return nil end
        return o[name]
    end
    local function world()
        local engine = api:get_engine()
        if not valid(engine) then return nil end
        local viewport = property(engine, engine:get_class(), "GameViewport", "ObjectProperty")
        if not valid(viewport) then return nil end
        local value = property(viewport, viewport:get_class(), "World", "ObjectProperty")
        return valid(value) and value or nil
    end
    local function in_world(o, current)
        for _ = 1, 16 do
            if not valid(o) then return false end
            if o:get_address() == current:get_address() then return true end
            o = o:get_outer()
        end
        return false
    end
    local function objects(class, cap, expected)
        if not valid(class) or class:get_full_name() ~= expected or not hook or not hook.get_objects_by_class then return nil end
        local values = hook.get_objects_by_class(class, false)
        if type(values) ~= "table" or #values > cap then return nil end
        return values
    end
    -- Indath, 28 Dec 2026 (Discord): on 4.0 some cutscenes stay fixed to the head. This list showed which player the
    -- prologue's first film has (SEQUENCE_MOVIE). Every start and stop of any other player is written to the log, so a
    -- recording tells which one a film used that was not switched for.
    local noted, notes = {}, 0
    local function note_other(o)
        if notes >= 60 or not env.log then return end
        local name, playing = o:get_full_name(), bool_getter(o, "IsPlaying")
        if playing == nil or (playing == true) == (noted[name] == true) then return end
        noted[name], notes = playing or nil, notes + 1
        env.log("WuWaCinema: a video of another player " .. (playing and "is playing, the view is not switched for it: "
            or "has stopped: ") .. name)
    end
    -- plot: this sample's plot state. The sequence player only counts inside a running plot, so a player the game leaves
    -- on "playing" cannot hold the screen after the story. It never holds paused: a sequence opens its next film paused,
    -- long before it is shown.
    local function movie_signal(plot)
        local list = objects(s.classes.movie, 16, "Class /Script/MediaAssets.MediaPlayer")
        if not list then return "unknown", "movie schema/index unavailable" end
        local target, film
        for _, o in ipairs(list) do
            if valid(o) and o:get_class():get_full_name() == "Class /Script/MediaAssets.MediaPlayer"
                and o:get_full_name() == MOVIE then
                if target then return "unknown", "ambiguous movie asset" end
                target = o
            elseif valid(o) and plot == "active" and o:get_full_name() == SEQUENCE_MOVIE then
                film = o
            elseif valid(o) then
                pcall(note_other, o)
            end
        end
        local film_playing
        if film then film_playing = bool_getter(film, "IsPlaying") end
        if film_playing == true then return "active", "story scene film playing" end
        if not target then
            if film_playing == false then return "clear", "story scene film stopped" end
            return "unknown", "movie asset not loaded"
        end
        local playing = bool_getter(target, "IsPlaying")
        if playing == true then return "active", "CommonVideoPlayer playing" end
        if playing == nil then return "unknown", "movie IsPlaying signature unavailable" end
        local paused, preparing = bool_getter(target, "IsPaused"), bool_getter(target, "IsPreparing")
        if paused == true or preparing == true then return "hold", "movie paused/preparing" end
        if paused == nil or preparing == nil then return "unknown", "movie stop signature unavailable" end
        return "clear", "movie stopped"
    end
    local function story_signal(current)
        local list = objects(s.classes.story, 64, STORY)
        if not list then return "unknown", "dialogue class/index unavailable" end
        local unknown, matched = false, false
        for _, o in ipairs(list) do
            if valid(o) and o:get_class():get_full_name() == STORY and in_world(o, current) then
                -- StructObject:get_struct is the exposed reflection descriptor;
                -- validate each nested field before reading it. No raw offsets.
                local transition = property(o, o:get_class(), "TransitionState", "StructProperty")
                local hover = transition and property(transition, transition:get_struct(), "CheckedHoverState", "StructProperty")
                local sprite = hover and property(hover, hover:get_struct(), "Sprite", "ObjectProperty")
                if not transition or not hover or not valid(sprite) then unknown = true
                elseif sprite:get_fname():to_string() == "SP_PlotSkipBgIcon1" then
                    matched = true
                    local active = bool_getter(o, "GetIsActiveAndEnable")
                    if active == true then return "active", "active plot-skip widget" end
                    if active == nil then unknown = true end
                end
            end
        end
        if unknown then return "unknown", "dialogue schema unavailable" end
        return "clear", matched and "plot-skip widget inactive" or "no active plot-skip widget"
    end
    -- IsInPerformingPlot(__WorldContext) -> bool on the library's default object; the
    -- signature is checked before the call, as for the getters above.
    local function plot_signal(current)
        local class = s.classes.plot
        if not valid(class) or class:get_full_name() ~= PLOT then return "unknown", "plot library unavailable" end
        local fn = class:find_function("IsInPerformingPlot")
        local context = fn and fn:get_child_properties()
        local ret = context and context:get_next()
        if not context or context:get_fname():to_string() ~= "__WorldContext" or kind(context) ~= "ObjectProperty"
            or not ret or ret:get_fname():to_string() ~= "ReturnValue" or kind(ret) ~= "BoolProperty" or ret:get_next() then
            return "unknown", "plot query signature unavailable"
        end
        local cdo = class:get_class_default_object()
        if not valid(cdo) then return "unknown", "plot library default unavailable" end
        local performing = cdo:IsInPerformingPlot(current)
        if performing == true then return "active", "plot performing" end
        if performing == false then return "clear", "no plot" end
        return "unknown", "plot query returned no value"
    end
    -- GetCameraMode(__WorldContext) -> byte, checked like the plot query; the player's camera
    -- manager is the world context.
    local function camera_signal()
        local class = s.classes.camera
        if not valid(class) or class:get_full_name() ~= CAMERA then return "unknown", "camera library unavailable" end
        local fn = class:find_function("GetCameraMode")
        local context = fn and fn:get_child_properties()
        local ret = context and context:get_next()
        if not context or context:get_fname():to_string() ~= "__WorldContext" or kind(context) ~= "ObjectProperty"
            or not ret or ret:get_fname():to_string() ~= "ReturnValue" or kind(ret) ~= "ByteProperty" or ret:get_next() then
            return "unknown", "camera mode signature unavailable"
        end
        local cdo = class:get_class_default_object()
        local pc = api:get_player_controller(0)
        local pcm = valid(pc) and property(pc, pc:get_class(), "PlayerCameraManager", "ObjectProperty") or nil
        if not valid(cdo) or not valid(pcm) then return "unknown", "camera manager unavailable" end
        local mode = cdo:GetCameraMode(pcm)
        if type(mode) ~= "number" then return "unknown", "camera mode returned no value" end
        if mode == SKILL_CAMERA then return "active", "skill camera" end
        return "clear", "camera mode " .. tostring(mode)
    end
    -- UEVR returns an FString with its terminating NUL ("SprPhoto\0"; test 17h never
    -- matched), so the name ends at the first NUL.
    local function display_name(o)
        local name = property(o, o:get_class(), "displayName", "StrProperty")
        if type(name) ~= "string" then return nil end
        local stop = name:find("\0", 1, true)
        return stop and name:sub(1, stop - 1) or name
    end
    -- SprPhoto -> PnlAdjust -> PnlSafeZone -> UiView_Plot; other views may use the same name.
    local function in_plot_view(o)
        local parent = property(o, o:get_class(), "AttachParent", "ObjectProperty")
        for _ = 1, 10 do
            if not valid(parent) then return false end
            if display_name(parent) == "UiView_Plot" then return true end
            parent = property(parent, parent:get_class(), "AttachParent", "ObjectProperty")
        end
        return false
    end
    local function forget_picture()
        s.photo, s.photo_scan, s.photo_found, s.photo_index, s.photo_retry, s.photo_recheck = nil, nil, nil, nil, nil, nil
    end
    -- What one SprPhoto shows: "active" (a real texture, faded in), "clear", or "unknown" (schema).
    local function picture_state(photo)
        local desc = photo:get_class()
        local texture_field = desc:find_property("texture")
        local alpha = property(photo, desc, "Alpha", "FloatProperty")
        if not finite(alpha) or not texture_field or kind(texture_field) ~= "ObjectProperty" then
            return "unknown", "story picture schema unavailable"
        end
        local texture = photo.texture
        if alpha > 0.01 and valid(texture) and texture:get_fname():to_string() ~= "T_CommonDefault_UI" then
            return "active", "story picture on screen"
        end
        return "clear", "no story picture"
    end
    local function picture_signal(current, plot, now)
        -- Pictures belong to the plot view: no plot is a verified "no picture".
        if plot == "clear" then forget_picture(); return "clear", "no story picture" end
        if plot ~= "active" then forget_picture(); return "unknown", "story picture needs the plot state" end
        local photo = s.photo
        if photo and not (valid(photo) and in_world(photo, current)) then photo, s.photo = nil, nil end
        if not photo then
            if not s.photo_scan then
                if now < (s.photo_retry or 0) then return "clear", "no story picture view" end
                local list = objects(s.classes.picture, 5000, PICTURE)
                if not list then return "unknown", "picture class/index unavailable" end
                s.photo_scan, s.photo_index, s.photo_found = list, 0, {}
            end
            local list, found = s.photo_scan, s.photo_found
            local last = math.min(#list, s.photo_index + PICTURE_SCAN)
            for i = s.photo_index + 1, last do
                local o = list[i]
                if valid(o) and display_name(o) == "SprPhoto" and in_world(o, current) and in_plot_view(o) then
                    found[#found + 1] = o
                end
            end
            s.photo_index = last
            if last < #list then return "unknown", "looking for the story picture" end
            s.photo_scan, s.photo_found = nil, nil
            -- A closed view can linger until garbage collection; prefer the active one, then
            -- the one showing a picture (an old view can still be active beside the rebuilt one).
            if #found > 1 then
                local live = {}
                for _, o in ipairs(found) do
                    if valid(o) and property(o, o:get_class(), "bIsUIActive", "BoolProperty") == true then live[#live + 1] = o end
                end
                found = live
            end
            if #found > 1 then
                local showing = {}
                for _, o in ipairs(found) do
                    if picture_state(o) == "active" then showing[#showing + 1] = o end
                end
                if #showing == 1 then found = showing end
            end
            if #found ~= 1 then
                s.photo_retry = now + PICTURE_RETRY
                if #found > 1 then return "unknown", "ambiguous story picture" end
                return "clear", "no story picture view"
            end
            photo, s.photo, s.photo_retry, s.photo_recheck = found[1], found[1], nil, now + PICTURE_RETRY
        end
        local state, detail = picture_state(photo)
        if state == "active" then
            s.photo_recheck = now + PICTURE_RETRY
        elseif state == "clear" and now >= (s.photo_recheck or 0) then
            -- The game can build a new plot view while the old one stays in memory and active, so an
            -- empty remembered widget is searched for again every PICTURE_RETRY seconds (test 17m: the
            -- Shorekeeper quest's sunset showed for 40 s while the remembered SprPhoto stayed empty,
            -- until the next line removed the old view).
            s.photo, s.photo_recheck = nil, nil
        end
        return state, detail
    end
    local function location(v)
        if v == nil then return nil end
        local x, y, z = v.x or v.X, v.y or v.Y, v.z or v.Z
        if finite(x) and finite(y) and finite(z) then return {x, y, z} end
        return nil
    end
    -- The showroom's level is a streamed UI level: its own World is the outer, so the
    -- level's OwningWorld (not the outer chain) says it belongs to the current world.
    local function showroom_signal(current)
        local list = objects(s.classes.showroom, 64, SHOWROOM)
        if not list then return "unknown", "showroom class/index unavailable" end
        local camera, nearest
        for _, o in ipairs(list) do
            local owner = valid(o) and o:get_outer() or nil
            local level = valid(owner) and owner:get_outer() or nil
            if valid(level) and owner:get_class():get_fname():to_string() == SHOWROOM_OWNER then
                local owning = property(level, level:get_class(), "OwningWorld", "ObjectProperty")
                if valid(owning) and owning:get_address() == current:get_address() then
                    if not camera then
                        local pc = api:get_player_controller(0)
                        local pcm = valid(pc) and property(pc, pc:get_class(), "PlayerCameraManager", "ObjectProperty") or nil
                        camera = valid(pcm) and location(pcm:GetCameraLocation()) or nil
                        if not camera then return "unknown", "camera location unavailable" end
                    end
                    local at = location(o:K2_GetComponentLocation())
                    if not at then return "unknown", "showroom location unavailable" end
                    local dx, dy, dz = at[1] - camera[1], at[2] - camera[2], at[3] - camera[3]
                    local d2 = dx * dx + dy * dy + dz * dz
                    if d2 < SHOWROOM_RANGE * SHOWROOM_RANGE then
                        return "active", string.format("camera at the character screen (%.1f m)", math.sqrt(d2) / 100)
                    end
                    if not nearest or d2 < nearest then nearest = d2 end
                end
            end
        end
        -- The distance says whether a screen tab (owner, 15 Oct: Weapon, Echoes, Forte and Chain froze
        -- the reflection) moved the camera out of range, or to another scene.
        return "clear", nearest and string.format("no character screen (showroom %.0f m away)", math.sqrt(nearest) / 100)
            or "no character screen"
    end
    local function collect(now)
        local current = world()
        if not current then return {world = "0", active = 0, hold = 0, known = 0, detail = "Current world unavailable"} end
        local start_world = current:get_address()
        local story_ok, story, story_detail = pcall(story_signal, current)
        local plot, plot_detail = nil, nil
        if s.plot then
            local plot_ok
            plot_ok, plot, plot_detail = pcall(plot_signal, current)
            if not plot_ok then plot, plot_detail = "unknown", "plot query failed" end
        end
        local movie_ok, movie, movie_detail = pcall(movie_signal, plot)
        local picture, picture_detail = nil, nil
        if s.picture then
            local picture_ok
            picture_ok, picture, picture_detail = pcall(picture_signal, current, plot, now)
            if not picture_ok then forget_picture(); picture, picture_detail = "unknown", "story picture reflection unavailable" end
        end
        local camera, camera_detail = nil, nil
        if s.camera then
            local camera_ok
            camera_ok, camera, camera_detail = pcall(camera_signal)
            if not camera_ok then camera, camera_detail = "unknown", "camera mode query failed" end
        end
        local showroom, showroom_detail = nil, nil
        if s.showroom then
            local showroom_ok
            showroom_ok, showroom, showroom_detail = pcall(showroom_signal, current)
            if not showroom_ok then showroom, showroom_detail = "unknown", "character screen reflection unavailable" end
        end
        if not movie_ok then movie, movie_detail = "unknown", "movie reflection unavailable" end
        if not story_ok then story, story_detail = "unknown", "dialogue reflection unavailable" end
        local again = world()
        if not again or again:get_address() ~= start_world then
            return {world = "0", active = 0, hold = 0, known = 0, detail = "World changed during detection"}
        end
        local sample = {world = string.format("%.0f", start_world), active = 0, hold = 0, known = 0}
        for bit, state in pairs({[1] = movie, [2] = story, [4] = plot, [8] = picture, [16] = showroom, [32] = camera}) do
            if state ~= "unknown" then sample.known = sample.known + bit end
            if state == "active" then sample.active = sample.active + bit end
            if state == "hold" then sample.hold = sample.hold + bit end
        end
        sample.detail = movie_detail .. "; " .. story_detail .. (plot_detail and ("; " .. plot_detail) or "")
            .. (picture_detail and ("; " .. picture_detail) or "") .. (showroom_detail and ("; " .. showroom_detail) or "")
            .. (camera_detail and ("; " .. camera_detail) or "")
        return sample
    end
    local function report(status, now)
        s.status = status
        local signature = status:gsub(" %[%s*detection %d+ ms%]", "")
        if signature ~= s.logged and (not s.log_at or now - s.log_at >= 2) then
            s.logged, s.log_at = signature, now
            if env.log then env.log("WuWaCinema: " .. status) end
        end
    end
    function s:reset(reason)
        if self.token then
            if reason then pcall(function()
                env.set("WuWaControls_AutoCinemaSample", env.encode({version = 1, generation = self.token,
                    world = "0", active = 0, hold = 0, known = 0, detail = reason}))
            end) end
            pcall(env.set, "WuWaControls_AutoCinemaProducer", "stop:" .. self.token)
        end
        self.token, self.classes, self.last_poll, self.class_attempts, self.class_retry = nil, nil, nil, nil, nil
        self.class_world = nil
        forget_picture()
    end
    local function tick()
        if not wanted() then s:reset(); s.status = "Automatic cinema off"; return end
        if s.faulted then return end
        local now = tonumber(env.get("WuWaControls_Clock"))
        if not finite(now) or now < 0 then s:reset(); s.status = "Automatic mono clock unavailable"; return end
        if s.last_poll and now < s.last_poll then s:reset() end
        if s.last_poll and now - s.last_poll < 0.1 - 1e-6 then return end
        s.last_poll = now
        local protocol = env.get("WuWaControls_AutoCinemaSample")
        local version = ({["lease-v1"] = 1, ["lease-v2"] = 2, ["lease-v3"] = 3, ["lease-v4"] = 4, ["lease-v5"] = 5})[protocol]
        if not version then report("Automatic mono needs a compatible backend", now); return end
        s.plot = version >= 2
        -- Story pictures only change the view, so only automatic cinema looks for them.
        s.picture = version >= 3 and env.get("VR_AutoCinema") == "true"
        s.showroom = version >= 4 and env.get("WuWaControls_CharacterLayoutDetect") == "true"
        s.camera = version >= 5 and env.get("WuWaControls_CameraDetect") == "true"
        if not s.picture then forget_picture() end
        if s.token and env.get("WuWaControls_AutoCinemaProducer") ~= s.token then
            -- A newer script or native reset owns the producer now. A live
            -- old script must not repeatedly steal the lease back.
            s.token, s.classes, s.superseded = nil, nil, true
        end
        if s.superseded then report("Automatic mono detector reset; toggle automatic mode off and on", now); return end
        if not s.token then
            env.set("WuWaControls_AutoCinemaProducer", "start")
            s.token = env.get("WuWaControls_AutoCinemaProducer")
            if not tonumber(s.token) or tonumber(s.token) <= 0 then error("producer unavailable") end
            s.classes, s.class_attempts, s.class_retry = {}, {}, {}
        end
        -- Exact class descriptors (the plot library and story pictures by protocol),
        -- never an asset/global-instance scan.
        -- Lazy classes may load later: at most three attempts each per world, five
        -- seconds apart; successful descriptors use the index. The plot library is a
        -- TypeScript class that loads with the game world, after the detector may have
        -- started on the login screen (test 17g starts it at launch), so a new world
        -- (login, teleport) allows three more attempts.
        local here = world()
        local here_id = here and here:get_address() or 0
        if here_id ~= s.class_world then s.class_world, s.class_attempts, s.class_retry = here_id, {}, {} end
        for name, path in pairs({movie = "Class /Script/MediaAssets.MediaPlayer", story = STORY, plot = s.plot and PLOT or nil,
                picture = s.picture and PICTURE or nil, showroom = s.showroom and SHOWROOM or nil,
                camera = s.camera and CAMERA or nil}) do
            if not valid(s.classes[name]) and (s.class_attempts[name] or 0) < 3 and now >= (s.class_retry[name] or 0) then
                s.class_attempts[name], s.class_retry[name] = (s.class_attempts[name] or 0) + 1, now + 5
                s.classes[name] = api:find_uobject(path)
            end
        end
        -- The bounded lookups above (about 25 ms for a TypeScript class) are not part
        -- of the recurring detection the guard below watches.
        local started = tonumber(env.get("WuWaControls_Clock"))
        if not finite(started) then started = now end
        local sample = collect(now)
        local finished = tonumber(env.get("WuWaControls_Clock"))
        if finite(finished) then
            s.last_detection_ms = math.max(0, (finished - started) * 1000)
            -- Back off rather than turn an unexpectedly expensive class index
            -- or reflection path into recurring loading stalls. Native expiry
            -- restores the base view; re-enable explicitly after inspection.
            if s.last_detection_ms > 50 then
                s:reset("Detector suspended: exceeded 50 ms"); s.faulted = true
                report("Automatic cinema suspended: detection exceeded 50 ms", finished)
                return
            end
        end
        sample.version, sample.generation = 1, s.token
        sample.elapsed_ms = s.last_detection_ms or 0
        env.set("WuWaControls_AutoCinemaSample", env.encode(sample))
        report(env.get("WuWaControls_AutoCinemaStatus") .. "; detector: " .. sample.detail, now)
    end
    function s:tick()
        local ok = pcall(tick)
        if not ok then
            self:reset("Detector reflection/bridge unavailable"); self.faulted = true
            self.status = "Automatic cinema reflection/bridge unavailable; previous view restored"
            if env.log then pcall(env.log, "WuWaCinema: " .. self.status) end
        end
        local read_ok, enabled = pcall(wanted)
        if read_ok and not enabled then self.superseded, self.faulted = nil, nil end
    end
    return s
end
return M
