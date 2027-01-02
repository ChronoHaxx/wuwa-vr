# WuWa VR reference: symptoms, causes and settings

Started 9 October 2026, game 3.7, UEVR base `4ee5c6b`. This is the page to read
**before** building an experiment. It covers everything that can go wrong in WuWa
under UEVR, not only what has been fixed: what you see, what in Unreal or UEVR
causes that kind of problem, which existing settings control it, what the
community has found, and where this project stands.

Twice a one-line setting beat weeks of custom work: turning off the one-frame
thread lag fixed jitter, and the far-foliage bug was a plain field-of-view
mismatch. So each entry lists settings to try first, in order.

**Status words.** **Fixed** (with date and evidence), **Workaround** (avoids the
symptom, removes something), **Open** (understood or not, no fix), **Untested**
(a reasoned lead nobody has tried). An unproven idea is labelled as a guess.

**Updating it.** When you test something, add one line to the entry: date, build,
setting, result. A failed test is worth recording; it stops the next person
repeating it.

## Part 1. How the pieces fit

### 1.1 One frame in Unreal

Each frame passes through three stages:

- **Game thread:** gameplay, camera, animation and UI layout.
- **Render thread:** turns the frame into views and draw lists.
- **GPU:** draws them.

By default the game thread may run one frame ahead of the render thread
(`r.OneFrameThreadLag 1`). In VR that lets the headset pose and the game camera
come from different frames, which shows up as judder. The profile ships
`Engine_r.OneFrameThreadLag=0` in `cvars_data.txt` (Indath's suggestion,
27 Sep). The cost is less overlap between threads, so CPU-heavy scenes lose
some frame rate.

### 1.2 Views, families and view state

| Unreal type | What it is | Why it matters here |
| --- | --- | --- |
| `FSceneView` | One camera's matrices and settings for one render | Each eye is one view. |
| `FSceneViewFamily` | The views rendered together in one `BeginRenderingViewFamily` call | Code that runs "once per family" may run for only one eye. |
| `FSceneViewState` | Memory a view keeps across frames: temporal AA history, AO history, eye adaptation, occlusion history, Kuro's CLV lighting cache | Each eye has its own. Anything stored here can drift apart between the eyes. |

Indath's "a2/a3 family" remark (9 Oct) uses decompiler names: `a1`, `a2`, `a3`
are a function's unnamed arguments, and "family" is the view family. He meant:
find the function that draws the overlay and use its arguments to tell which
eye it is drawing for.

### 1.3 How UEVR makes two eyes

UEVR replaces the engine's stereo interface (`FFakeStereoRenderingHook`) so
Unreal believes a headset is attached. The rendering method decides how the two
eyes are produced.

| Setting | Shipped | What happens (from UEVR source) |
| --- | --- | --- |
| `RenderingMethod` = Native Stereo | yes | Unreal's own stereo path. One family holds two views, drawn side by side into a double-wide target (headset width x 2). Both eyes share one game tick. |
| `NativeStereoFix` | **on** | UEVR splits the family. The renderer runs twice per frame with one view each; eye one goes to the normal target and eye two to UEVR's scene-capture target. For other games UEVR decrements the scene's frame counter before the second pass so motion vectors match; for WuWa, `wuwa_scene_frame` rewinds it instead. This fixed materials that drew in only one eye. The cost: everything the renderer does per frame now happens twice, and game code that assumes one render per frame can misbehave on the second pass. |
| `NativeStereoFixSamePass` | on | Upstream marks the second view as a primary pass, so Unreal does not skip "secondary eye" work. WuWa numbers its eye passes 2 and 3, and changing them at construction crashed the game on 24 Sep, so the upstream edit is skipped. Instead `wuwa_shadow::PassScope` sets the second view's two pass fields (`+0xc90` and its copy `+0x1a0`) from 3 to 2 **only around that view's own submission**, then restores them. WuWa's primary-view test counts passes 0 and 2, so the second eye now gets its own shadow setup (missing shadows in one eye, fixed 20 Sep). `WuWaEarlyStereoViews` is a separate, experimental attempt (off). |
| `NativeStereoFixSwapEyes` | on | Renders the eyes in the opposite order. This is why a one-eye bug shows in the **right** eye in our profile and the **left** eye in Indath's build. |
| `RenderingMethod` = Synchronized Sequential | no | Each eye is a whole frame. On the second frame the game skips its tick (Skip Tick) or its draw (Skip Draw, the default), so both eyes show one game moment. That halves the frame rate per eye. **The community's default from May 2024 into 2026**, because native stereo crashed: lobotomy traced that to the game's SDK process checking the resolution (2025). UEVR's FPS overlay counts both eye frames, so it reads double in this mode (markmon, Apr 2025). Not tried in this project. |
| `RenderingMethod` = Alternating/AFR | no | Eyes alternate frames with the game ticking in between, so moving things differ between eyes. `GhostingFix` applies only here; in Jan 2025 lobotomy found it crashed WuWa at start-up. |
| `ExtremeCompatibilityMode` | off | A broad fallback. markmon and lobotomy (Dec 2025) describe what it costs: it switches off much of UEVR, renders alternate frames, and shows the game window's own image stretched to the headset. It hides some UI flicker and shadow differences, at about half the resolution. A workaround, not a fix. Several WuWa candidates require it off. |

Indath reported two more limits (1 Oct 2026):
- **Instanced stereo:** the game hard-codes Unreal's instanced stereo off. The
  `vr.InstancedStereo` setting exists in the executable, but by his account
  switching it does nothing.
- **Without the Native Stereo Fix:** the second eye is only a back-buffer copy,
  not a real second view.

So every proper per-eye fix goes through the Native Stereo Fix.

### 1.4 The six causes of "different in one eye"

Every per-eye bug so far fits one of these causes. Name the cause first; it tells
you what to measure.

| # | Cause | Where we hit it | What to check |
| --- | --- | --- | --- |
| 1 | A per-view input left at its default for the second view | 1 Oct: the second eye was built with the default 90° FOV, not 75°, so its LOD factor was 1.0, not 0.836 | Diff every field of both views ([EYE-DIFF-HANDOFF.md](EYE-DIFF-HANDOFF.md)) |
| 2 | A per-view-state cache filled for only one eye | 1 Oct: Kuro's Cascade Lighting Volume (far indirect light) | Swap the eyes' view states; force the cache to refresh |
| 3 | Temporal history kept per view state | Suspected for AO until 12 Oct 2026, then ruled out: with both eyes at one position and a symmetric FOV the AO matched exactly (see cause 6) | Turn off only the temporal part and see whether the eyes agree |
| 4 | Work done once per frame, or only for the first view | 4 Oct: cinematic letterbox framing; suspected for the dialogue bars (open) | Does the problem move when you swap eye order? |
| 5 | Game-thread data read at different moments for each eye | 28 Sep: camera base during ultimate returns (`WuWaStereoBasePose`). 15 Oct: the stereo screen, where that shared camera was switched off, so one eye shook in cinematic close-ups | Log the camera inputs for both eyes in one frame |
| 6 | Screen-space effects with asymmetric eye projections | 12 Oct 2026: ambient occlusion (SSAO) shades rocks and roofs differently per eye; measured and fixed with a symmetric horizontal projection. Community: Symmetric horizontal projection fixed UI parts drawn in one eye (polar, Nov 2024), and fixed many one-eye post-process artifacts in native stereo (SannpoKun, Dec 2025) | Projection overrides (section 1.5); the simulator at IPD 0 with an asymmetric headset profile isolates it |

**First test for any one-eye problem: toggle `NativeStereoFixSwapEyes`.** If the
problem moves to the other physical eye, it follows render order: causes 1 to 4.
If it stays with the same physical eye, it follows that eye's projection or data:
causes 5 or 6. This is an inference from how the passes work, not a test we have
run on every bug.

[QA.md](QA.md#fixing-any-different-in-one-eye-problem) has the full method. It covers
measuring, the input diff, the standard fix for each cause, and how to lock a fix in
with a log invariant and a matrix row.

### 1.5 Projection, field of view and distance

- **Eye frustums are asymmetric**, wider towards the outside. UEVR passes each
  eye's field of view from the VR runtime to Unreal.
- `HorizontalProjectionOverride` and `VerticalProjectionOverride` offer Default,
  Symmetric and Mirror. Symmetric widens each eye to a symmetric frustum and
  renders extra pixels; that can help effects that assume symmetry.
  `GrowRectangleForProjectionCropping` is the related crop option.
- **WuWa picks detail by field of view.** The help text beside
  `r.Kuro.DistanceLODBaseFOV` reads "DistanceToCamera *= (FOV / BaseFOV)". A view
  with a wider FOV therefore counts every object as further away and picks
  cheaper detail sooner. This is the formula behind the 1 Oct far-foliage bug:
  75 / 90 ≈ 0.83, against the 0.836 LOD factor we measured. Related settings:
  `r.Kuro.EnableKuroDistanceLOD`, `r.Kuro.DistanceLODFOV` and Unreal's
  `r.ViewDistanceScale.FieldOfView*`. A headset's view is wider than the game's
  75°, so far detail can drop sooner than on a monitor. These are untested knobs
  for pop-in.
- **Scale and near plane:** `WorldScale` (with `vr.WorldToMetersScale` in the
  game) and `CustomZNear` with `EnableCustomZNear`.

### 1.6 The HUD and menus

- WuWa draws its UI with **LGUI**, a third-party Unreal UI plugin that Kuro has
  modified, not UMG/Slate. UEVR's built-in UI capture therefore misses it.
  `WuWaLguiRedirect` and `WuWaLguiMenuRedirect` send LGUI's draws into UEVR's UI
  texture. The hook points were first observed in Indath's 8 Sep build.
- **Two different sizes** (from UEVR source):
  - The eye target is headset width x 2 by headset height.
  - The UI texture is the **desktop back-buffer size**, which is the game window.
  - When the window or swapchain is rebuilt (`Framework::on_reset`), UEVR
    recreates the UI texture at the new size and logs `UI size changed,
    recreating`.
- **The VR panel's shape:** `UI_Size` is the quad's **height**; its width follows
  the UI texture's aspect. If LGUI lays out for one aspect and the texture has
  another, the HUD looks squashed or stretched.
- The executable also contains Kuro's own aspect logic,
  `UUISizeControlByAspectRatio`. That is a name only; its behaviour is unknown.
- **The game sizes its own VR buffer.** In August 2024 lobotomy found this line
  in the game's log at 1080p: "Resizing VR buffer to 2040 by 2116". He also saw
  the whole image stretched vertically. The game reacts to resolution changes
  itself, so treat window and swapchain resizes as risky.
- **The UI layout resolution matters for gameplay, not just looks.** Indath
  (7 Oct 2026) saw Rebecca's ultimate target wrongly when the LGUI canvas was
  sized to one eye instead of a normal 4K screen.

How the UI has been handled over time:
- **2024:** 2D screen mode, plus a mod that hides the HUD.
- **Feb 2025 onwards:** mirudo2's Lua UI fix moved the UI into the world as an
  object. It worked visually, but the button mappings were offset and it needed a
  gamepad-to-mouse plugin.
- **Sep 2026:** Indath and this project both moved to capturing LGUI's draws into
  UEVR's UI texture.

### 1.7 Input

- **The pad's path:** Windows XInput, then this project's hooks (passthrough,
  slot filter, VR-controller mixer), then UEVR (L3+R3 opens settings; controller
  emulation), then WuWa.
- **Re-polling:** Unreal only polls a slot that reported "disconnected" again
  after a `WM_DEVICECHANGE` message. That is why the Xbox pad once had to be on
  first. VR controllers test 2 fixes it.
- **VR controllers** use OpenXR action bindings. SteamVR keeps the Index system
  button for itself, hence the stick-chord toggle.

### 1.8 Where settings live, and testing without a new build

| Place | Holds | Applied |
| --- | --- | --- |
| `config.txt` in the profile | UEVR and WuWa options (`VR_*`, `UI_*`, `WindowMode_*`, `OpenXR_*`) | On load; every change is saved within about two seconds |
| `cvars_data.txt`, `cvars_standard.txt` | Cvars UEVR holds at a value. We ship only `Engine_r.OneFrameThreadLag=0`. | Re-applied every engine tick |
| `user_script.txt` | One console command per line, e.g. `r.Kuro.Letterbox 0`; `#` and `;` start comments | Once, on the first engine tick after the profile loads |
| UEVR settings → CVars → **Spawn Native Console** | The game's own console (the `~` key) | Live |
| `launcher/dev/wuwa-test.py console <name> --value <v>` | Development harness | Live |

A cvar changing value does not prove the code you care about reads it; WuWa's
custom paths bypass some standard ones. Judge by the picture in both eyes.

UEVR's CVars panel has a fixed list. It includes `r.AmbientOcclusionLevels`,
`r.DefaultFeature.AmbientOcclusion`, `r.OneFrameThreadLag`, `r.MotionBlurQuality`,
`r.DepthOfFieldQuality` and `r.SceneColorFringeQuality`. Players change these
from there. "The AmbientOcclusion cvar, -1 to 0" in community reports is almost
certainly `r.AmbientOcclusionLevels`: it is in the panel, and -1 (automatic) is
its default. For one tester (Oct 2025), a panel change only took effect after a
UEVR update, so confirm the value actually changed.

The executable contains about 6,150 cvar names, 881 of them Kuro-specific.
`launcher/dev/wuwa_cvar_inventory.py` lists them with the strings stored beside
them; the help text is usually the one just before the name. Run it after each
game patch. Keep the output private; it is extracted from the game.

### Keeping the player's settings

Losing a setting is a top-severity bug here. A search for such bugs on 28 Dec 2026 found twelve more; their rules are in
the sections below. Two causes were found on 24 Dec 2026, both already in 1.2.8:

- **Changing version.** The launcher carried settings over only from versions the new package lists (`settingsFrom`).
  A private test lists public releases only, so every step from one test to the next, or from a test to a release,
  put camera height, HUD distance, menu tilt and more back to the supplied values. Now the version in use proves itself
  (`Get-WuWaInstalledPredecessor`): the launcher recorded which backend it applied, and no other backend sits there now.
  Deleted, unplugged or held by an antivirus program is fine; a different backend, or no record, hands over nothing. If `config.txt` is there but empty, the launcher takes its `.bak` first, then the supplied file, and never
  carries an empty one over. Test: `dev/test_profile_upgrade.ps1`.
- **Saving in the game.** UEVR emptied `config.txt` and wrote it again line by line, with only the settings that version
  knew. `WuWaSettingsFile.hpp` writes beside the old file, flushes it to the disk and swaps it in, keeps the previous
  one as `.bak`, keeps settings it does not know, and never saves over a file it could not read. A deleted file stays
  deleted: that is how players reset. Test: `dev/test_settings_file.cpp` (it kills a saving process 40 times).

Two traps in that file. `ReplaceFileW` looks right but renames twice: a process killed in between left no `config.txt`
at all, 14 times in 214. `MoveFileExW` with `MOVEFILE_REPLACE_EXISTING` swaps in one step. And a virus scanner holds a
fresh file for up to 200 ms, so the menu's saves run on a thread of their own (`save_later`); anything that reads a file
back calls `finish()` first. Saves of one file that are still waiting are added together, because every graphics
variable (`CVarManager`) saves only itself. Known and left: started without the launcher, the injector creates an empty `config.txt`
when there is none, and the game then takes the `.bak`. Reset through the launcher, which removes the spare copies.

**When a setting is saved** (`WuWaAutoSave.hpp`). UEVR saved on opening and closing a menu only, so what a shortcut or a
script changed was gone after quitting, and a crash with the menu open took everything since it opened. About ninety places
change settings, so none has to say so: once a second the plugin compares what a save would write with what it wrote last,
and a difference that is still there a second later is saved. Closing the window saves too. Three things follow:

- **A value that is only for a while must say so**, or it becomes the player's. In C++: `wuwa_auto_save::temporary().hold(...)`.
  In a script: `vr.set_mod_value("WuWaSettings_Temporary", "UI_Distance=1.4")`, after checking that
  `get_mod_value("WuWaSettings_Temporary")` is `1` (an older plugin does not know it). A save then writes the player's own
  value. An ordinary write of the same setting, from the menu for example, makes the new value theirs.
- `on_config_save` runs every second now: it may only collect values, never write a file. The camera slots moved to
  `Framework::save_config` for that reason.
- **The freecam is never the camera the next game starts with.** It is saved as the camera it was entered from; a game that
  starts in the freecam looks broken, because the character does not move.

"Reset to Default Settings" in UEVR's classic window asks first, and keeps the settings it replaces as
`config-before-reset-<date>-<time>.txt` (`WuWaSettingsReset.hpp`, the newest five). The window offers to bring them back.

Tests: `dev/test_settings_file.cpp` (when it saves, temporary values, reset copies), `dev/test_step_plan.cpp`,
`dev/test_menu_hud_restore.lua` (temporary HUD, saved layouts), `dev/test_camera_height.lua`.

**The settings folder during a version change** (`WuWaBuildProfiles.ps1`, from `Set-WuWaManagedProfile` on). The launcher
used to delete the folder's files and copy the new ones in; a file in use or a power cut in between left half a profile,
and the next start took the supplied settings. Now:

- The complete new profile is written to `.wuwa-switch\new` inside the profile and flushed, then swapped in by renames
  only, with the old files kept in `.wuwa-switch\old`. `state.json` is the decision: if it names this switch's backup, the
  switch counts; if not, everything is moved back, at once or at the next start of the launcher.
- `state.json` is flushed and has a spare, `state.json.bak`. If neither can be read, it is put together again from the
  newest backup's `state-before.json` and `transaction.json`. `manager.json` and the helper's `settings.json` have a spare
  too, and a damaged file is kept under another name before it is replaced. An older launcher keeps the fields of
  `manager.json` that it does not know.
- **Uninstalled, then a newer version:** the mod's settings from before the uninstall come back.
- **After going back a version there are two sets of settings.** The one that was not used stays on offer as
  `leftSettings` in `state.json`. Before a launch that changes the version the app asks the helper
  (`/api/settings-choice`, `wuwa-build.ps1 -Action SettingsChoice`) and then the player: the saved ones or the ones in use
  now, with the version and the date of each. The answer goes along as `settings` (`current`, `saved` or `supplied`).
  Without an answer (the web page does not ask) the suggested set is used: going back, that version's own settings; going
  forward again, the newest. The other one stays on offer.
- **Only a look at the other version, and back:** what was left first is in use again, so nothing older is offered before it
  (found by an independent reader on 29 Dec 2026, with the released scripts of 1.2.8 and 1.2.9).
- A version whose files were damaged keeps its offer: the player is asked, and an offer too many costs less than settings
  that are never seen again.
- `leftSettings` counts only while `leftSettingsAt` names the newest step (`lastBackup`). A launcher before 4.0.0 does not
  know it and leaves the record of an older step in the file; then the newest backup tells. A repair passes the mark on.
- **Uninstalled, then an older version with settings of its own:** the ones from before the uninstall stay on offer.
- **A first install that fails** takes away everything it wrote (`"there": []` in the transaction means nothing was there).
- Repairing the version in use never counts as a new version.

Test: `dev/test_profile_upgrade.ps1` (it also cuts a switch off after every single step), and in the app
`launcher/native/tests/`.

The injector's window changes only the setting that was clicked in `config.txt` (`ModSettingsFile` in
`GraphicsProfileStore.cs`); it wrote back everything it had read when it started. Test: `dev/test_injector_graphics.ps1`.

Two of the settings (the resolution scale) live in the OpenXR runtime object. Restarting the headset connection makes a new
one, so `VR::keep_openxr_settings` carries them over; its defaults would be saved as the player's within two seconds.

**A cut-off `config.txt` is not repaired from its `.bak`** (tried and taken out on 29 Dec 2026). The only sign is a last line
without a line break, and that is also how a file looks after an edit in Notepad: the repair brought back what the player had
changed or deleted. Our own saves cannot leave half a file. An empty file is still read from its `.bak`.

So: never write a settings file in place, never rebuild one from a fixed list, and give a setting whose meaning changes a
new key. The launcher keeps a copy of `config.txt` from before every run (`runs\*\config-before.txt`); comparing them is
how the first cause was found.

**What "Default" means in the VR menu.** The value the package ships (`wuwa-profile-defaults.txt`, read once with the first
config: `WuWaShippedDefaults.hpp`), or the code's default for a setting that file does not hold. The two differ in ten
places (HUD size, distance and height, menu distance, smoothing speed, first-person motion and height, plane speed, drone
thrust, lean). Before 25 Dec 2026 the menu used the code's: on an untouched install ten rows had the "you changed this" dot,
and X on HUD up / down lifted the HUD half a metre. L3 + Y + X keeps its own two heights in the camera script (9 and 30).

## Part 2. Settings index

Values are what the 1.1.2 profile ships. Defaults that are not in `config.txt`
come from the code.

| Setting | Shipped | What it does | Touch it when |
| --- | --- | --- | --- |
| `RenderingMethod` | Native Stereo | Section 1.3 | Comparing Synchronized Sequential for a per-eye bug |
| `NativeStereoFix` | on | Section 1.3 | Required by most WuWa fixes; off only to compare |
| `NativeStereoFixSamePass` | on | Section 1.3 (skipped for WuWa) | — |
| `NativeStereoFixSwapEyes` | on | Eye render order | First test for one-eye bugs |
| `SynchronizationMode` | Very Late | When UEVR samples the headset pose relative to the frame | Judder that the thread-lag cvar does not fix |
| `WuWaNativeFrameTiming` | on | Keeps OpenXR frame numbers in step when the Native Stereo Fix renders twice | Timing comparisons only |
| `UncapFramerate` | on | Removes the game's frame cap so the headset rate can be reached | — |
| `DisableHZBOcclusion` | on | Turns off Unreal's previous-frame depth culling, which culls wrongly for a second eye. The mod's **Stop objects blinking on walls** overrides it with Native Stereo Fix | Objects flicker at the edge of one eye |
| `DisableInstanceCulling` | on | Turns off GPU instance culling | Same |
| `DisableHDRCompositing` | on | Turns off Unreal's HDR UI compositing | HUD colour or brightness looks wrong |
| `DisableBlurWidgets` | on | Hides UI blur widgets | Blurred menu backgrounds |
| `GhostingFix` | off | AFR-only history fix | Only with Alternating/AFR |
| `HorizontalProjectionOverride`, `VerticalProjectionOverride` | Default | Section 1.5 | Screen-space effects wrong at eye edges |
| `OpenXR_ResolutionScale` | 1.0 | Eye resolution multiplier | Performance |
| `WorldScale` | 1.0 | Size of the world relative to you | Scale feels wrong. Third-person players in 2024 preferred 0.7–0.875 |
| `UI_Size`, `UI_Distance`, `UI_FollowView`, `UI_Y_Offset` | 1.8, 2.27, off, -0.46 | VR panel height, distance, head-follow, height offset | HUD placement |
| `CinematicFramingFix` | on | Shares the first eye's cutscene framing with the second | Unequal letterbox heights |
| `MonoTheatreMode`, `2DScreenMode` | off | Manual screen modes | Cutscene fallbacks |
| `AutoCinema` | on (1.2.3) | Automatic screen for story videos and pictures | Cutscene fallbacks |
| `WuWaStereoBasePose` | on | One game camera pose for both eyes per frame (full VR and the stereo screen) | Ultimate-return camera, one eye shaking on the stereo screen |
| `WuWaLguiRedirect`, `WuWaLguiMenuRedirect` | on, on | HUD and menus into the VR panel | HUD missing or in the eye images |
| `WuWaKuroWaterStereo`, `WuWaStereoTranslucency`, `WuWaWorldLabelsStereo` | off | Earlier candidates for Kuro materials, translucency and world labels | Only if those symptoms return; they need specific setting combinations |
| `WuWaHideKuroReflections` | off | Removes custom reflections (workaround) | Comparisons only |
| `WuWaGamepadPassthrough`, `WuWaGamepadSlot`, `WuWaForwardWindowFocus` | off, all, on | Input isolation and focus forwarding | Input conflicts |
| `Compatibility_SkipUObjectArrayInit` and other `Compatibility_*` | off | UEVR start-up compatibility switches; endlessfalls' initialization work used `find_uobject` / `SkipUObjectArrayInit` | Start-up crashes only |
| `WindowMode_*` | off; plane 12 x 8 | The 6DOF window (portal) | Portal shape |
| `r.OneFrameThreadLag` | 0 | Section 1.1 | Must stay 0 |
| `SnapturnJoystickDeadzone` | 0.200001 | A leftover from mirudo2 and markmon's UI fix (Feb 2025): their gamepad-to-mouse plugin read 0.200001 as "menu mode". Snap turn is off and that plugin ships disabled, so it does nothing in our build. | Leave it, or reset to 0.2 when cleaning the profile |

## Part 3. Symptoms

### Rendering: one eye differs

**Character materials missing in one eye (Iuno's hair, Mornye's legs, Lynae's effects).**
**Fixed**, 27 Sep: turning the Native Stereo Fix on repaired them (owner test).
The older candidates `WuWaKuroWaterStereo` and `WuWaStereoTranslucency` stay off.

**Far trees and props frozen, or at a different detail level, in one eye.**
**Fixed**, 1 Oct (cause 1). The second eye now copies the first eye's LOD factor
and FOV. Measured in the simulator; confirmed in the headset. Kuro's distance
LOD scales distance by FOV / BaseFOV (section 1.5), so a default 90° second eye
saw everything as further away. If it returns, check the eye FOVs first, then the
`r.Kuro.DistanceLOD*` values.

**Far objects darker or flatter in one eye.**
**Fixed**, 1 Oct (cause 2). Kuro's Cascade Lighting Volume keeps indirect light
per view state, and its refresh filled only the first eye. The mod now pulses
`r.CLV.RefreshEveryFrame` for one frame after starts, loading screens and
teleports. Manual control: VR menu → Fixes → Refill far lighting now (from test
21b; also WuWa Controls in the classic panel). A game refresh outside loading
(18 Oct recording: right eye darker after a ~440 m glide, no refill) rebuilds
only the first-rendered eye: its volume (ViewState+0x27a8) replaces the cascade
textures at +0xd0..+0x128 and the other eye's do not change. From test 21b
`WuWaClvMismatch.hpp` reads both volumes each stereo pair and refills when one
eye rebuilt alone (refill and loading change both; travel changes neither; off
after 4 detector refills in 60 s or 11 in half an hour, or on a game build without
the code at 0x3eaf373). It ignores the six pairs after both eyes changed, because
the render thread may still be writing one. Related
cvars: `r.CLV.TriggerRefresh`, `r.CLV.UpdateEveryFrame`.

**Shading on rocks and hills differs per eye (ambient occlusion).**
**Fixed in code** on branch `claude/ao-symmetric-projection` (12 Oct 2026); headset
check pending. Older than this project.
- **Reports:** Lelouche first reported it on 12 Oct 2025, in Septimont, using
  Synchronized Sequential. They reported it again on 9 Oct 2026 in our build, in
  Rinascita.
- **Workaround:** both times, setting AO from -1 to 0 in UEVR's CVars panel
  removed it. That is `r.AmbientOcclusionLevels` (section 1.8), which turns
  screen-space AO off entirely. It also confirms the fault is in screen-space AO.
- **Built in (1.2.0):** the mod sets `r.AmbientOcclusionLevels` to 0 unless
  **Ambient occlusion** (WuWa VR menu → Fixes, `WuWaStereo_AmbientOcclusion`)
  is on; turning it on restores the value the game had. A value frozen in
  UEVR's CVars panel wins.
- **On by default (1.2.2):** with the symmetric projection below both eyes
  shade alike, so the toggle defaults to on. Configs saved before 1.2.2 hold
  the old default; they are switched on once (`WuWaStereo_AmbientOcclusionDefault`
  records it) and a later choice to turn it off stays. Cost measured 13 Oct
  2026 on the OpenXR Simulator at 3292 px per eye, AO off/on alternated three
  times for 20 s each: 31.0 -> 33.2 ms a frame (about 2.2 ms, 7 %).
- **Cause (cause 6, measured 12 Oct 2026):** WuWa runs classic SSAO
  (`r.AmbientOcclusion.Method` 0, pixel shader, half resolution; DFAO off). It
  builds view-space positions from a centred projection, but each headset eye
  has an off-centre frustum (wider towards the outside), so each eye's AO is
  skewed the opposite way. That is also why it happened in Synchronized
  Sequential: each eye still gets its own frustum.
- **Evidence** (OpenXR Simulator, Quest Pro profile, rooftop in Rinascita,
  left/right AO difference relative to the AO itself; 0 = identical):
  - both eyes at one position with a symmetric FOV: 0.07 (noise). So no eye
    keeps its own AO history (cause 3 ruled out);
  - one position, Quest Pro's asymmetric FOV: 0.38, and 0.50 away from the frame
    edges, largest where the roof ridge has the most depth;
  - the same with `HorizontalProjectionOverride` Symmetric: 0.10;
  - AO's addition to the left/right image difference: +0.68 raw, +0.01
    symmetric.
  - GTAO (`Method` 1) also differs per eye (0.28); XeGTAO (2) draws almost no AO
    in this build.
- **Fix:** while **Ambient occlusion** is on, the OpenXR runtime renders a
  symmetric horizontal frustum for both eyes and crops each to its own field of
  view (`VR::get_effective_horizontal_projection_override`). The saved
  `HorizontalProjectionOverride` is not changed. Cost: with **Scale Render
  Target** off (default) the eye image is slightly softer (Quest Pro: about 20%
  fewer horizontal pixels in view); with it on, about 24% more pixels are
  rendered instead. The wider frustum also makes WuWa's FOV-based LOD switch a
  little sooner, the same in both eyes.

**Distant NPC rim light or specular differs.**
**Open**. NPC rim suppression is an optional workaround that also removes
intended nearby rim light.

**Reflections on the Resonators and team screens.**
**Fixed** 1 Oct (per-eye mirror projection). The weapon and Echo submenus are
**open** and deferred. The fix was off on game 3.8 (never ported). Ported to 4.0 on
23 Dec 2026 for ordinary maps, headset check pending (`RENDER-4.0-PORT.md`).

**The Resonators floor mirror stands still on some tabs (16:9 layout: on all).**
**Cause likely, not proven** (4.0 program read, 25 Dec 2026).
- **How the game does it:** each mirror on show is listed, and every frame sets up a new picture for each listed one. The one
  switch before that is `r.Kuro.EnablePlanarReflection` (a decimal number; 0 or less skips them all, 4.0 `0x459b8d2`). There
  is no test of size, distance or shape. A hidden mirror leaves the list, so a standing picture means: listed, not set up.
- **Who sets the switch** is not in the program; the game's scripts can. Its value on that screen was never logged.
- **In the mod** (`WuWaMirrorSwitch.hpp`, Test 36): while that screen is open, the switch is turned on again if it was on just
  before. A player who has mirrors off keeps them off.
- **What the log says** (`[WuWaMirror] character screen: mirrors on/off, new pictures yes/no, drawn yes/no`): off = the cause
  above; on without new pictures = the mirror is hidden, or the map uses the shared mirror; new pictures not drawn = it is
  judged out of sight.

**Camera jumps differently in each eye at the end of an ultimate.**
**Fixed** 28 Sep (cause 5, `WuWaStereoBasePose`). Owner-confirmed in the headset.

**One eye shakes on the stereo screen in cinematic shots (full VR is fine).**
**Fixed** 15 Oct, test 17j (cause 5). The shared game camera was switched off for
the stereo screen since 28 Sep, so the second eye kept its own pass-3 camera. The
stereo screen uses the game's lens (15° in close-ups), which magnifies a small
camera difference several times over full VR. Seen in the Shorekeeper quest
(Aalto, Black Shores): simulator frames showed a different zoom per eye during a
cinematic move. (verify)

**Shadows missing in one eye (walls, pillars, bridges).**
**Fixed** 20 Sep (game 3.6), ported to 3.7. WuWa treats the second view (pass 3)
as secondary, so under the Native Stereo Fix it never got the shadow setup.
`PassScope` presents it as pass 2 only around its own submission (section 1.3,
Same Pass).
- **How it was isolated:** `sg.ShadowQuality 0` hides the mismatch.
- **Community history:** players saw the same in native stereo: "shadows partly
  missing in the right eye" (Jul 2026). The common workaround was shadows on
  Low; Lelouche notes "Low means off in this game" (Aug 2026). Indath's build
  had flicker and darkness with a similar patch. On 6 Oct 2026 he traced that to
  a gamma vtable his build did not always find.
- **Other relevant settings:** `r.Shadow.CSM*`,
  `r.kuro.EnableKuroCustomShadowDepthPass`, `r.Kuro.CharacterShadow.*` and
  `r.kuro.EnableSequenceShadowFix`.

**NPC names or speech bubbles in one eye.**
**Fixed** 26 Sep in this project. Earlier, in native stereo, players saw NPC
names in only one eye from a distance (Dec 2025). `WuWaWorldLabelsStereo` is an
older candidate, for the setup without the Native Stereo Fix only.

**Whole right eye black in native stereo.**
**Not reported in our build.**
- **Community workaround:** turn off **volumetric fog** in the game's graphics
  settings (SannpoKun and Ryebread, Nov–Dec 2025).
- **Indath's builds:** the right eye also went black with the Native Stereo Fix
  on. He fixed it in Jul 2026 by reverting a scene-view/D3D12 code path. One eye
  went black again after a game patch in Aug 2026.

**Effects visible in only one eye (skill motion blur, glints, some particles).**
**Open** in part. Reports so far:
- **Skill motion blur** shows in the right eye only in native stereo (Lelouche,
  Dec 2025 and Jul 2026).
- **Lucilla's hat light effect** shows in one eye (Jun 2026).
- **Bright butterfly meshes** in Seven Hills flicker in the right eye even in
  Synchronized Sequential (SannpoKun, Dec 2025).
- **Our status:** we still see "some materials one eye only" (26 Sep).
- **Try first:** Symmetric horizontal projection (cause 6). Then check whether
  the effect moves with Swap Eyes.

### Cutscenes and letterbox

**Letterbox bars of different heights in each eye.**
**Fixed** 4 Oct (cause 4, `CinematicFramingFix`). Owner-confirmed in a simulator
replay; headset comfort is still to check. The game's letterbox is kept.

**Black bars in one eye during dialogue (Hsin scenes).**
**Open**, reported 9 Oct. A different problem from the one above: the bars stay
with the HUD hidden. They appear in our right eye (eyes swapped) and in the left
eye in Indath's build (not swapped). So they follow render order, not the
physical eye: cause 4. That is an inference from the two reports.
1. Try `r.Kuro.Letterbox 0`. The help text stored beside it in the executable
   reads "0: engine default 1: add custom postprocess letterbox". Use the console
   during the dialogue, or `user_script.txt`.
2. If that removes the bars from both eyes, decide whether to ship it.
3. Indath's alternative is to find the overlay draw and filter it by view family.

Mono theatre is the workaround.

**Wanting no letterbox bars at all.**
**Untested**: `r.Kuro.Letterbox 0` again. `r.Kuro.LetterboxMobile` is
mobile-only. Some bars may be drawn by the UI rather than by post-processing.

**Long scene or dialogue loading stalls.** **Open.**
- **Indath's build:** loads stalled at 10% with the Native Stereo Fix on. He
  switched the Fix off during loading screens and back on afterwards (Jul 2026),
  then added "suspend the Native Stereo Fix during menu loads" (Sep 2026).
- **Untested here:** whether doing the same shortens our stalls.

**Automatic cinema does not switch.** On by default from 1.2.3: story videos it
detects use mono theatre and story pictures the stereo screen; story scenes keep
your view unless you choose otherwise. Story-video detection is not yet confirmed
on game 3.7. Check its status line on the Cinema page.

**A cutscene film fills the view and moves with the head (game 4.0).** **Fix
written 30 Dec 2026, not yet seen in the game.** Reported by Indath (25 and
28 Dec). 4.0 cuts films into 3D story scenes: 3D, film, 3D again.
- **Cause:** the scene's sequence plays the film with its own player,
  `MP_SequenceV2`. Automatic cinema only knew `CommonVideoPlayer`. In the
  owner's recording of the prologue the log names `MP_SequenceV2` in the same
  second the film fills the view.
- **Fix:** automatic cinema also switches to mono theatre while `MP_SequenceV2`
  plays inside a running plot (`wuwa_auto_cinema.lua`).
- **To check:** the prologue's second film (Lucielle in the mechsuit). The log
  now writes every start and stop of a player that is not switched for.

**Distant shadows missing in one eye (game 4.0).** **Two causes, both fixed 31 Dec 2026 and
seen working on the simulator; not yet played in the headset.** Reported by Indath (28 Dec), measured in the owner's recording of
30 Dec: while flying over Buffalo Rock, distant shadows are missing in one eye for
0.2 to 0.7 s, then fill in. It happens to either eye.
- **Cause 1, place (the common one):** `r.Shadow.EnableCSMStable` 1. The light keeps **one**
  centre per shadow layer (light `+0x2c8`, keyed by layer, not by eye; `0x558f2e0`) and moves it
  only when it is off by more than 6 % of the layer's radius (`0x9dafe90`). The other eye looks a
  little to the side, so a strip at its edge lies outside the layer: large shadows are missing
  there. It shows at a standstill too and stays as long as the view does.
  - **Fix:** the mod holds `EnableCSMStable` at 0 in stereo (`WuWaViewDetail.hpp`,
    `shadow_centres`) and gives the game its value back afterwards.
  - **Seen in the game** (simulator, Buffalo Rock, circle of 30 m at 40 m/s): with 1, all 6 laps
    show it, 22 of 673 pictures; with 0, none of 6 laps, 0 of 652. Shadows missing in both eyes
    came back as well (palms on the beach). `CSM.TransitionScale` 0 only removes shadows.
  - **Cost:** none that could be measured (28.3 and 28.8 frames a second standing, 27.3 and 27.7
    flying; single pairs differ by up to 9 ms either way).
  - **Caution:** that head flew 55 m above the character. Close to the character no shadow was
    missing with 1. The setting is there against shimmering edges: watch for that in the headset.
- **Cause 2, timing (rare):** the game keeps the sun's shadow layers in a store in the scene, keyed by light,
  eye and layer, and draws a layer again only when it is due:
  - the camera moved far enough (`DirectLightCacheNeedOriginChange`: 0.5, 1.5, 5, 7, 9, then
    50 m), or its interval ran out (`CacheMode3CacheUpdateIntervals`: every frame for the
    two nearest, up to 60 and 140 frames for the distant ones);
  - at most three layers a frame (`MaxNumDirectLightCSMCacheUpdatesPerLightPerFrame`). The
    two nearest take two of the three.
  - Stock stereo draws the layers once for both eyes. We submit each eye as a family of its
    own, so **each eye decides for itself**. Fast flight makes layers wait for their turn, the
    eyes get out of step, and nothing brings them back together afterwards.
- **Fix:** the second eye takes the first eye's decision in the same picture
  (`WuWaShadowFollow40.hpp`, hook in `0x4666260`; setting `WuWaStereo_SyncEyeShadows`, on,
  not in the menu). It holds a renewal back only while both stored layers date from the
  same picture, so a layer cannot go stale by it. Where they do not (one eye's image was missing,
  or the eyes started apart), both eyes draw the layer again at once, one layer a picture.
  Other game versions are left alone.
- **How the eyes are paired:** by the family's frame number (`+0x6c`). On 4.0 every eye image
  gets its own number (`0x459b510` counts up on every call), so the second eye's is one higher:
  the shared scene frame (`WuWaSceneFrame.hpp`) is refused on 4.0. The rule takes both cases.
- **Shown and checked on a stand-in, without the game** (`dev/test_shadow_follow_real.cpp`): the
  game's own decision code, with the store it builds and its own intervals, runs from the mapped
  image outside the game, and two eyes fly past it. Without the fix 19 % of the layers are out of
  step in very fast flight, and eyes that start apart stay apart for good; a missing eye image is
  enough. With the fix 0 %, or 2 frames after a missing image, for the same number of layers
  drawn. At mechsuit speed from a clean start nothing parts, which fits how rare the fault is.
  It draws no picture, so it cannot show what the shadows look like. The first version of the fix
  left a layer apart for up to 78 frames after a missing image; the stand-in found that.
- A small Unreal scene would not show the fault: the per-eye store is this game's own addition.
- Also: the rule on made-up timers (`dev/test_shadow_follow40.cpp`) and the hook in the game's own
  code bytes (`dev/test_shadow_follow_hook.cpp`).
- **Seen in the game** (Test 44, same flight): without the fix up to 2.5 % of a layer's pictures
  date apart, with it 0.0 % in every layer, over 2,900 pairs; no refusals. One-eye images do
  occur (82 on the title screen). In the open world the intervals are 1, 4, 6, 8, 12, 58 and 138.
- **How to check:** the test status `shadow_follow` counts, per layer, how often the
  second eye would have decided otherwise (`differed`) and how often the two layers date from
  different frames (`apart`). With the setting on, `apart` must stay near 0.
- **How to see it:** fast, steady movement in direct sun, looking at the town from
  the gorge north-west of it. Standing still, head turns, head jumps of 40 m and
  switching the view do not show it. It is rare: about one lap in five to ten, so a
  setting needs ten laps or more before it counts as clean.
- **No game setting fixes it.** Tested on the simulator (31 Dec), still broken (all
  `r.Shadow.`): `MaxNumDirectLightCSMCacheUpdatesPerLightPerFrame` 64,
  `DirectLightCacheMaxKeepFrameInterval` 1 (not used in the game's mode 3),
  `DirectLightCacheNeedOriginChange` 0, alone and with the limit at 64 (then every town shadow
  was gone in one eye for 2 frames: **not explained**),
  `DirectCSMStableFrameInterval` 1 (one lap in 14). `CacheDirectLightShadow` 0 was clean in two
  laps, for 15 to 20 % of the frame rate.
- **Two of those settings are lists** (`NeedOriginChange`, `UpdateIntervals`). Writing one
  number back is not a restore: "50" means 0.5 m for every layer. Some comparison laps of that
  night ran with it.
- **Never change the cache mode while the game runs.** Setting it to 2 in mid-flight
  froze the game for good.
- **For tests:** `r.LightFunctionQuality` 0 removes the drifting cloud shadows, so
  the sun stays on. The game's clock runs about one hour a minute.
- **Idea, not built:** let the second eye use the first eye's layers instead of drawing its
  own. It would save half the sun shadow work, but the near layers are fitted to one eye's
  view, so the other eye's outer edge would need care.
- **Separate finding, open:** when the player enters another area, one eye's lighting
  can fade more slowly for 2 to 4 s (up to 18 % of the distant picture).

**Prerendered movie cutscenes are black (sound and subtitles play).**
**Untested in our build.**
- **What the community found:**
  - With mirudo2's Lua UI fix, flat movies were black in VR and in 2D mode.
    Turning the Lua script off fixed them (Lelouche and markmon, Nov 2025). The
    script was moving the movie's UI layer.
  - Separately, movies were black on DX12 but fine on DX11 with a Mar 2025 UEVR
    build (markmon).
- **What to test:** the game's opening movie, with `WuWaLguiRedirect` on and then
  off. To see the opening again, switch to another server region, as players did.
### HUD and menus

**HUD missing, or drawn into the eye images instead of the panel.**
LGUI redirect (section 1.6). Each game patch can break the hook points: 3.7 needed
a byte-matched port (29–30 Sep). Expect it after every patch.

**GUI squashed, about a third shorter than it should be.**
**Open**, reported 9 Oct. Mechanism from source (section 1.6):
- the UI texture is the size of the desktop window;
- the panel's width follows that texture's aspect;
- the texture is recreated when the window or swapchain is rebuilt;
- LGUI may keep laying out for the old size.

Indath's hint matches this: the UI is sometimes sized from one eye and sometimes
from the full render resolution, especially after a swapchain rebuild.

It is not unique to our build:
- **Native stereo:** in Jun 2025 lobotomy reported "weird UI scaling with
  vertical stretch" in native stereo.
- **Indath's capture:** his Sep 2026 LGUI capture showed "somewhat squished
  looking UI", and he found "no way to resize the UI anywhere in the code
  pipeline".

So the fix is probably the LGUI canvas size, not the panel shape.
- **What to test:** note the game window size. Check `backend.log` for
  `UI size changed, recreating` at the moment it squashes. Try ESC open and close.
- **Not verified:** whether WuWa Controls → Reset HUD aspect works. Do not suggest
  it to players until it is.

**The mouse, a controller button or the left-stick cursor misses in the taller layout or on the character screen.**
**Fixed** in test 17o (15 Oct). Needs a headset check.

Every UI input meets in one ray (game function `0xd58550` in 3.7). That ray divides
a pixel position by the view rect, so all three inputs must give pixels in that rect:
- The **mouse** gives window pixels, and our VR cursor is drawn at the same window pixels.
- A **controller press** on a button (for example Y for Journey log in the quest menu)
  gives the button's UI point, converted to pixels by sites 3 and 4.
- The **left-stick cursor** (journey log chapters, the map) is the game's script. It
  reads the canvas size once when the screen opens (`__GetViewportSize_Internal`,
  caller 6), moves LGUI's pointer in those canvas pixels and draws its ring there.

In 16:9 every reader uses the window, so all three agree. The taller layout keeps the
eye rect (2064 x 2208 and so on) for its layout:
- **Before 17l:** the mouse missed up and to the left; buttons and the stick worked.
- **Test 17l:** the ray alone took the window size, so the mouse worked, but Y missed.
- **Test 17m:** the ray and both point conversions took the window size. Y worked, but
  the stick ring is in canvas pixels, so A clicked below it (930 px at 2560 x 2560).
- **Test 17n:** everything stayed on the canvas rect, as before 17l, and the mouse was
  converted where LGUI reads it (`ProcessInput`'s three `GetMousePosition` calls). The
  stick and the mouse worked, but the game compares that position with the raw mouse
  elsewhere: controller input looked like mouse movement, the button hints switched to
  keyboard and mouse, and the d-pad wheel would not stay open in the taller layout.
- **Test 17o:** the mouse is left alone. The ray picks the rect per pointer: the mouse
  (pointer 0 in pointer mode, window pixels) gets the window size; the stick cursor
  (navigation mode) and controller presses (their own pointer) keep the canvas rect.

How it was found: the view-rect getter `0xc667c0` has exactly three callers in the 3.7
capture (pointer ray, scaler, centre-of-screen ray). The stick was measured with
`dev/ui-stick-cursor.py`, which compares the ring the game draws, the pointer and the
ray (the older smoke test only compared the ray with the pointer).

**Known:** if the screen size changes while a stick-cursor screen is open, the script's
size is stale: the ring is offset by half the size difference (560 px between
2560 x 2560 and 2560 x 1440) and part of the screen is out of reach. Reopening the screen
fixes it; entering the stereo screen does not refresh it. That happens when 16:9 is
toggled, or when the view changes in the taller layout. In 16:9, full VR, the stereo
screen and mono all use the window size, so view switches are fine (17n, simulator:
1.6 px before and after a switch).

Checking it:
- The log line `[WuWaLguiViewport] ... mouse=true mouse_rewrites=N eye=WxH` shows the
  mouse's ray on (bit 7) and given the window size N times in the taller layout.
- `VR_WuWaUiWindowSizeSites` (never saved) compares behaviours: the default 159 is
  17o; 31 turns off the mouse's ray (before 17l); 127 is 17m (bits 5 and 6 give
  every ray and the controller conversions the window size).

**The mouse slips onto another monitor while the game is in front.**
**Fixed** in test 17p (15 Oct): Comfort > "Keep the mouse in the game window", on by default.

In gameplay the game confines the cursor to its window itself (15 Oct: the system clip was
the window rect with the cursor hidden), but with the mouse in menus it could leave the
window (owner, three monitors). While the setting is on and the window is in front, the
plugin clips the cursor to the window's client area every frame, so a clip something else
reset is won back within a frame. When the window loses focus, or the setting goes off,
it releases the clip only if it is still the one it set: another program's clip, or the
game's own, is left alone. Log: `[WuWaControls] Mouse kept in the game window (...)` and
`Mouse released ...; clipped again N times so far` (N counts resets by something else).
Off restores the old free movement. If the cursor is ever stuck after a crash,
Ctrl+Alt+Del then Cancel releases it.

**A flat menu's background moves with your head.**
**Open**. Mono theatre is the workaround.

**ESC menu blurred with its buttons gone.**
Use L3+B (show game UI).

**The UEVR menu ignores the Xbox pad while VR controllers are on.**
**Fixed** in VR controllers test 2 (unreleased, 9 Oct): every controller steers
the menu at once.

### Comfort, timing and performance

**Judder or jitter.**
**Fixed**: `r.OneFrameThreadLag 0` plus `WuWaNativeFrameTiming`.
- **Who suggested it:** Indath suggested it here (27 Sep 2026). markmon had
  already turned it off in all his UEVR games for performance (Nov 2025).
- **If it returns:**
1. Confirm `cvars_data.txt` still has the line.
2. Then compare `SynchronizationMode` settings.
3. Only on the stereo screen or in the mono theatre, while the camera turns: see the next entry.

**Old pictures flashing on the stereo screen or in the mono theatre while the camera turns.**
**Fixed** (`VR_WuWaScreenWait`, on by default, DirectX 12 + OpenXR). The user confirmed it in the headset on 23 Dec 2026.
- **Seen:** game 4.0 with SteamVR 2.19.7 (23 Dec 2026): 19 of 478 moving frames on the stereo screen
  repeat the picture from two frames before. Full VR 0 of 372. Two 3.8 recordings (26 Nov 2026, an older
  SteamVR): 0 of 1292 on the stereo screen. Mono was reported by the user, not recorded.
- **Likely cause, not proven:** the panel image is shown before our copy into it has run on the GPU, so
  its previous content appears. The game, the SteamVR version and the frame rate all changed between the
  recordings, so none of them is singled out.
- **The switch** waits for that copy before the image is released. The wait can cost frame rate: the log
  has `[WuWaScreenWait]` with its average and longest time every 300 panels.
- **Measure:** `python launcher/dev/wuwa_stale_frames.py <recording folder>`, turning the camera while recording.
- **What it costs:** 10 to 14% of the frame rate on the simulator, 5 to 10 ms a picture. The copy is the last thing the
  game frame asks of the graphics card, so waiting for it leaves the card with nothing to do until the game sends the
  next frame.
- **Ways to get it back.** Only A is measured; the other costs are estimates.

  | Design | Expected cost | What it gives up |
  | --- | --- | --- |
  | A. Wait in the same frame (`VR_WuWaScreenWait`, today) | 10 to 14% | Frame rate |
  | B. Hand the finished picture over at the start of the next frame (`VR_WuWaScreenNextFrame`) | 0 to 2% | The panel is one picture later. Head movement is not |
  | C. A thread of its own waits | 0 to 3% | The order of frames is harder to keep right |
  | D. Draw the panel into the eye pictures | A little graphics time | A big change; less sharp, no curved screen |

- **B is written and off by default** (24 Dec 2026, `WuWaPanelRelease.hpp`). Not yet run in the game or a headset. It
  falls back to A when the held picture would be older than 250 ms, right after a switch of view, or when the runtime
  makes fewer than three images a panel.
- **An image that fails to hand over** is given back at the next frame (`give_back`), or the swapchains are made again
  after ten such frames, at most every ten seconds (`make_again`). Before 24 Dec 2026 it was never given back, and the
  screen stayed black until a switch of view.
- **Swapchains that cannot be made** (the runtime or the memory fails for a moment) are tried again after a second when
  the world has none, after ten when only a panel has none (`retry_after_ms`). Nothing else would do it: without them
  no frame is sent, so no later step runs into the fault.
- **The wait for a free image has no limit** (`xrWaitSwapchainImage`, as in UEVR): a runtime that hangs, hangs the game.
  Giving up after a second would mean making the swapchains again while SteamVR is only busy, for example loading.

**Broken pictures for a moment when switching between full VR and a screen.**
**Written, not tested in a headset** (`WuWaViewCurtain.hpp`, 24 Dec 2026, DirectX 12 + OpenXR).
- **Seen:** 2 to 4 broken game frames at each of 10 switches in a 4.0 recording (23 Dec 2026).
- **Cause:** the game needs a few frames to follow a switch: a black 16:9 corner from the flat camera, one eye still
  without effects, or the old screen picture where the HUD belongs.
- **What it does:** keeps the view black until both eyes have caught up, about 0.1 s and never more than 0.4 s.

**Other faults in the 23 Dec 2026 recordings of game 4.0, not fixed.** All were recorded before Test 33.
- Anna's ultimate art card floats as a small rectangle in full VR. Finding the object needs the game open.
- Anna's red frame sits at each eye's outer edge instead of around the view.
- A hit flash shows in one eye for one or two video frames. It may be the recorder; unproven.
- Strong blur and dark flashes in some skills are the game's own effect, the same in both eyes.
- The black box on "Leave now?" while recording was ours, for the player ID. Gone since 4.0.0, see the next entry.

**A black bar over a pop-up while recording, or the player ID in a recording.**
**Fixed** in 4.0.0 (28 Dec 2026); before it, the bar was our own.
- **Seen:** the owner's recording of 28 Dec 2026 (Test 36, an old quest replayed) has the bar on the story "Summary" at 2:26,
  4:13 and 4:22, over the start of its text. It was the box for the ESC menu's ID row: it followed every pop-up on that
  drawing path, for up to 2 s, until the script had found and hidden the row, and on a pop-up without an ID it never did.
- **Where the game has the ID** (text names in the UI files of 4.0): the HUD (`UiView_UID_Prefab`, `UID`), the ESC menu and the
  profile page (`BtnUID/TxtUID`), photo mode, the shop and one event's share card (`TxtUID`, `TxtUid`), the friends list
  (`TxtUid`) and the character showcase (`UiD`). No text on the login or loading screens has such a name. "Replay Mode" in the
  corner is a text of its own (`TxtPlotReview`) and stays.
- **What it does:** `utility/WuWaPrivacy.hpp` sees every text the game makes (one line in UObjectHook), knows these by name, and
  any other text by the ID's own digits; `wuwa_uid_hide.lua` sets their alpha to 0 before the game has written the ID into
  them. No box is left. If the HUD's ID cannot be hidden for 5 s of play during a recording, a note in the headset says so.
- **Not covered:** photos saved earlier with the ID in the picture, names, chat, and web pages the game opens.

**Recording costs frame rate.**
**Part of it fixed** for 4.0.1 (30 Dec 2026), checked beside the game in the simulator, not in a headset yet.
- **Seen:** the owner's recordings of 30 Dec 2026 lose 24 to 34 % the moment a recording starts, at 2048 px per eye.
- **Our part:** each picture went from the graphics card to main memory (33 MB), was converted there and went back to the
  encoder. Beside the game this took 12 to 20 % of its frame rate and 30 % of the card's drawing time.
- **What it does now:** the picture stays on the card (`card_picture.hpp`): no loss the test could measure, 4 % of the
  card's drawing time. Colours, size, sharpness and bitrate are the same. A trial with known pictures runs in a process of
  its own before a recording; if it fails, crashes or hangs, the older way is used and recording.json says why (`picture`).
- **Encoders let go of a texture before they have read it.** Used again at once, it puts a later picture in an earlier
  place of the video. `CardPicture` waits until the sink writer has counted the picture as encoded; `--self-test-order`
  finds it otherwise.
- **Not covered:** what SteamVR itself needs to hand out its mirror picture. AMD and Intel cards are untested.

**Full VR falls to a few frames a second after view switches.**
**Cause likely, not proven** (read from old recordings and code, 25 Dec 2026).
- **Seen:** four recordings of October 2026 drop to about 3 fps, from at once to 110 s after a switch from a screen, with
  eyes of 3292 and 3560 pixels. Never at 2688: 146 switches in 203 minutes on 3.8 kept their frame rate, and screen memory
  grew by less than 0.1 MB a switch.
- **Likely cause:** the graphics card is full. Coming back to full VR adds 1.1 to 1.7 GB for a moment; on 4.0 the card
  reached 9.3 of 10.1 GB at 2688 pixels. Windows then moves textures to the PC's memory.
- **Done in Test 36:** the OpenXR depth picture is made only while `VR_PassDepthToRuntime` is on (off by default). Until
  then three unused images took about 330 MB at 2688 pixels an eye, 500 MB at 3292 (`make_depth`, `WuWaPanelRelease.hpp`).
- **To prove it:** `[WuWaMemory]` in the log, five seconds after each switch and while the card is full
  (`WuWaMemoryWatch.hpp`). A slow game with 1 GB or more free means another cause.
- **Help for players:** a lower `OpenXR_ResolutionScale` or SteamVR resolution.
- **Left alone:** the HUD texture (about 14 MB) is replaced at a switch without giving the old one back by our code; the
  long session shows no growth from it.

**Periodic SteamVR stutter.**
Needs the Native Stereo Fix on in 3.7; the 1 Oct SteamVR test was smooth.

**Low frame rate.**
- First try `OpenXR_ResolutionScale` and the game's quality settings.
- **DX11 or DX12:**
  - DX12 has better lighting and effects (November, polar). DX11 runs faster
    (markmon, Feb 2025).
  - Some old maps crashed on loading under DX12 (SannpoKun, Dec 2025).
  - Players turned ray tracing off for stability. SannpoKun's native launcher set
    `r.RayTracing.LoadConfig=1` in `Engine.ini` and forced DX11.
- **The game caps by hardware name:** it limits settings and frame rate by
  matching CPU and GPU names against a list (lobotomy, Apr 2025). UEVR uncaps the
  frame rate anyway.
- Temporal upscalers (`r.NGX.DLSS.*`, `r.XeSS.*`, FSR) keep history per view
  (cause 3). **Untested in VR**; compare both eyes before trusting them.
- Frame generation (`r.Streamline.DLSSG.Enable`) and Reflex predictive rendering
  are flat-screen features. **Untested**; we expect problems, so keep them off.

**Motion blur, depth of field, colour fringing or vignette feel uncomfortable.**
**Untested for WuWa.** Candidate settings:
- `r.MotionBlurQuality 0` (and `vr.AllowMotionBlurInVR`);
- `r.DepthOfFieldQuality 0`;
- `r.SceneColorFringeQuality 0`;
- `r.Tonemapper.Quality` (its levels include the vignette).

UEVR's CVars panel exposes most of these. The game's own settings may override
them.

**Lit windows in the 4.0 desert town blink on and off from a distance.**
**Fixed (Test 33; the owner saw it work in the headset on 23 Dec 2026)** (**Stop objects blinking on walls**, `WuWaStereo_SteadyObjects`, on by default, `WuWaViewDetail.hpp`).
- **Seen:** Anna's trial map (`1_2_InstanceTree_Activity_Role_trials`, 23 Dec 2026), full VR and mono,
  different windows in each eye, also with the camera still, worse almost side-on.
- **Cause (tested in the running game):** hidden-object skipping, not overlapping surfaces as we first wrote. The
  lit windows (`SM_Cbi_Win_*`) are separate models flush with the wall. The game runs with `r.HZBOcclusion` 0 (read at
  start, before UEVR forces the same value), which tests each model's box against the full depth buffer; when the wall uses a simplified model it covers that box, so the
  window counts as hidden in some frames and is not drawn. The flat game uses the same check, so it may blink there
  too; not compared.
- **Measured, camera 80 and 95 m away moving 9 cm steps** (window pixels that vanish in some step):
  the game as it was 239 of 3397 (80, 95 and 120 m); `r.AllowOcclusionQueries 0` 19 of 2683; `r.HZBOcclusion 1` 19 of 2684. The
  remaining 19 are the picture moving. Moving the windows 5 cm out did not help.
- **The fix** holds `r.HZBOcclusion` at 1 with Native Stereo Fix, where each eye is its own view with its own
  history, and gives the old value back otherwise. UEVR's reason for 0 was one eye using the other's history.
- **Test 33 in the trial, hotel at 80, 95 and 110 m straight on:** with both fixes on, windows and signs stay in both
  eyes, the same as never skipping. Off, a window and the HOTEL sign vanish in some frames, and from the start area
  one window blinks in the right eye only. Changes left at 25 degrees are near scenery passing the moving camera: none with the camera still.
  No object was missing at the edge of an eye after a 5 m sideways jump. In mono theatre the setting is held;
  the windows there were not viewed.
- **What did not help:** Native Stereo Fix off, near clip, instancing, GPU scene, anti-aliasing and
  `r.StaticMeshLODDistanceScale` down to 0.1. Enlarging every test box (`r.ExpandAllOcclusionTestedBBoxesAmount`)
  needed 20 cm on one building and over 60 cm on another. Test 32's patch, one model held at full detail, missed the rest.

**Freecam stands still and double R3 does nothing, but walking and the VR menu work.**
**Fixed from Test 34** (`WuWaPadFocus.hpp`).
- **Cause:** another Windows window was in front. The game keeps taking the pad then (measured on the simulator: the
  camera kept turning for as long as the stick was held), but the controls script stopped, so a freecam switched on in the
  menu had no input.
- **The fix:** the pad shortcuts follow the game: they run while its window is in front, or while the headset shows
  the game (OpenXR session focused). Keys, mouse clicks and the screenshot shortcut still need the window in front.
  Shortcuts of a directly read PlayStation pad also still need it.
- **Checked on the simulator (Test 34):** with the headset focused and another window in front, double R3 enters and leaves
  the freecam and both sticks fly it; also when the menu setting switches it on. Not focused: the shortcuts stay off.
  Not checked on a real headset yet.
- **When testing with uevr-mcp:** its pad presses fake the foreground window for the game only, so before this fix the
  script ignored them unless the game was really in front.

**Buildings, rocks and props turn simpler close to you.**
**Works on the simulator (Test 33), headset check pending** (**Same detail distance as the flat game**, `WuWaStereo_FlatDetailDistance`, on by default, full VR only).
- **Cause:** a model's detail level follows its size on the screen, `max(P00, P11) / 2 * radius / distance`. The flat
  game shows 75 degrees across 16:9 (P11 2.32); the simulator's eye has 1.00. Everything counts as 2.3 times
  smaller, so it switches 2.3 times closer.
- **The fix** multiplies the game's own `r.StaticMeshLODDistanceScale` by that ratio (0.70 becomes 0.30 on the
  simulator), follows the headset's real view and the game's quality setting, and restores the value on the screens.
  The ground has its own fix (**Full ground detail**). Foliage and characters are not changed.
- **Keep both on together:** with this one alone the windows blinked more (95 m: 9 of 9 frames, against 0 to 3 of 11 with both off).
- **Cost of both fixes (Test 33, open world, simulator, 4 interleaved rounds):** 50.5 fps off, 48.5 on.

**Far detail pops in too soon.**
**Untested**, and every option costs performance:
- `r.ViewDistanceScale`;
- `r.StaticMeshLODDistanceScale`;
- `r.SkeletalMeshLODBias`;
- the `r.Kuro.DistanceLOD*` settings (section 1.5).

**Objects flicker at the edge of one eye.**
UEVR already disables HZB occlusion. The game also has `vr.RoundRobinOcclusion`
("round-robin occlusion queries for stereo rendering", off by default). It
saves work by updating each eye's occlusion on alternate frames, so we would
expect it to make edge flicker worse, not better. **Untested.**

### Start-up and crashes

**Steam crashes at start-up.** **Fixed** in 1.1.2: the Steam overlay was sending
the first frames back into our DirectX hook in a loop.

**The game crashes as soon as UEVR injects, after a game patch.**
This has happened after several patches.
- **Game 3.0 (Dec 2025):**
  - The first workaround was `Compatibility_SkipUObjectArrayInit`, sometimes with
    `ExtremeCompatibilityMode` (drav, Jan 2026). It breaks `find_uobject`, and
    with it every Lua UI fix.
  - The real fix was endlessfalls' UEVR change (Jan 2026):
    `FEnumProperty::update_offsets` uses `FName::to_string_no_numbers()` instead
    of `to_string()`. The no-numbers version checks memory safely before reading,
    which avoids a hard crash. Submitted upstream as
    [praydog/UESDK#1](https://github.com/praydog/UESDK/pull/1).
- **Game 3.7 (Sep 2026):** Indath hit a crash at the same function and fixed it
  by validating UEnum candidates before use; the bad offset was `0x80`. The 1.1.x
  backend of this project also validates enum objects before reading their class
  metadata.

Copy diagnostics first. If `log.txt` ends in `FEnumProperty::update_offsets`, it
is this family of crash.

**"Out of video memory" when entering newer areas (game 3.3).**
**Community report, May–Jun 2026.**
- **Lelouche:** turning on `Compatibility_SceneView` gave a picture briefly, then
  this crash. Without it the screen stayed black.
- **zelesf:** the error went away for them after a later Kuro patch.

Not seen in our 3.7 build.

**Crash when leaving menus or submenus.**
- **markmon:** crashed about every 15 minutes when leaving menus (2025).
- **Indath:** fixed a submenu crash in his build (14 Sep 2026).
- **Photo mode:** taking a screenshot crashed with mirudo2's profile (2025).
- **Our build:** report it with the build name if it appears.

**After a game patch, the HUD, menus or camera fixes stop working.** The native
hooks match bytes in the game, and those bytes move. Re-port them; see 29–30 Sep
in [UNDERSTANDING-WUWA-VR.md](UNDERSTANDING-WUWA-VR.md).

### Input

**The pad does nothing until it is reconnected.** **Fixed** in VR controllers
test 2 (section 1.7).

**Index controllers have no Menu button.** Hold both stick clicks for one second
(test 2).

**LB+Y fails after Alt-Tab.** Players found a simple fix: **press Alt once**
after returning to the game (SannpoKun and Ryebread, Dec 2025). The game probably
still thinks Alt is held from the Alt-Tab, so LB+Y reads as a different combo.
That is a guess. Forwarding Windows focus events also helped; a universal fix is
not confirmed.

**A treadmill pad and an Xbox pad fight.** Use the slot filter or the VR
controllers' sharing style.

### Requests, not bugs

- **A closer diorama distance.** Test 15: a Diorama scale setting (2-10×, Quick page);
  a gentler scale keeps a close game camera from crossing the eyes.
- **A thinner portal.** The "vignette" a tester mentioned is the L3 + LT portal.
  Planned: a Cinema shape preset; today, use `WindowMode_PlaneWidth`,
  `WindowMode_PlaneHeight` and `WindowMode_LockAspect`.

## Part 4. Community history

**Source:** the full Flat2VR Modding "Wuthering Waves" thread: 1,761 messages
from 23 May 2024 to 9 Oct 2026, exported on 9 Oct 2026 and kept privately by the
project owner. This is a summary, not a copy. Names are the display names used in
the thread; mirudo2 posts as polar.

| When | Who | What they found or made | Here |
| --- | --- | --- | --- |
| May 2024 | Sky Yuki, Drinking Herta | First reports. UEVR only injects very early because of the anticheat (Anti-Cheat Expert). Native stereo crashes; Synchronized Sequential works. The HUD is unusable. World scale about 0.7 feels right. | — |
| May 2024 | polar (mirudo2) | Custom UEVR Injector for early injection. praydog asked that UEVR not be bundled into other downloads, and that sources be public. | Our launch flow uses the Custom UEVR Injector; our backend source is public |
| Aug–Sep 2024 | lobotomy | The UI is LGUI (not UMG/Slate), and game logic runs on Tencent's Puerts (TypeScript). The game logs its own VR buffer size. LOD and shadows behave "as if you're a 100 m tall giant". | LGUI capture since Sep 2026; FOV/LOD mismatch fixed 1 Oct 2026 |
| Nov 2024 | polar | Profile that switches to 2D screen mode for UI. Symmetric projection fixes UI drawn in one eye. | Cause 6 |
| Feb–May 2025 | polar, markmon | WuWa UI Fix for UEVR (Lua): UI placed in the world, a closer camera, L3 combos (L3+A recentres the UI). markmon wrote the gamepad-to-mouse plugin for menus. Release 1.2 (May 2025) added freecam and a screenshot plugin. | Our control layout descends from this. `win_screenshot.dll` and a disabled `gamepad_to_mouse.dll`, both built by polar, ship in our profile. |
| Apr 2025 | jumpomaster | Native stereo with the Stereo Fix worked in Feb 2025 UEVR nightlies (shadows fixed in the 10 Feb build). Later nightlies blacked out the right eye. | — |
| Jun–Jul 2025 | lobotomy | Native stereo runs once the anticheat's SDK process is not scanning the resolution. First person works with a near-clip mask of about 20. | — |
| Oct 2025 | Lelouche | AO differs per eye on rocks (Septimont, Synchronized Sequential). Turning AO off fixes it. | Open |
| Nov 2025–Jan 2026 | SannpoKun | Profile 1.0 to 1.2, built on polar's: smoother UI attachment, a 2D/VR toggle (Back+RB), first-person mode, a native/sequential switch, volumetric fog off for native. | The project owner started from SannpoKun's 1.2 package in Mar 2026 |
| Dec 2025 | SannpoKun, Ryebread, kousakayou | Alt fixes LB+Y after Alt-Tab. Symmetric projection fixes post-process artifacts. NPC names in one eye at a distance. | Above |
| Dec 2025–Jan 2026 | drav, Lelouche, endlessfalls | Start-up crash after game 3.0. Workaround: `SkipUObjectArrayInit`. Fix: the `FEnumProperty` change, [praydog/UESDK#1](https://github.com/praydog/UESDK/pull/1). | Credited (endlessfalls) |
| Jan 2026 | markmon | Set the game's Flat2VR listing to "Works Poorly", because the UI was unworkable. | Lelouche suggested "Works Well" once the one-eye bars are fixed (9 Oct 2026) |
| Jul–Oct 2026 | Indath | Native Stereo Fix build (26 Jul), GitHub fork (1 Sep), LGUI hook (8 Sep), the one-frame thread lag suggestion (27 Sep), UEnum crash fix (30 Sep). Ported this project's LGUI capture (7 Oct). | Credited |
| Sep–Oct 2026 | ChronoHax (this project) | Native stereo with the Fix; LGUI capture; fixes for NPC names, ultimate camera, far LOD, far lighting and one-eye shadows, shared in the thread. | — |
| 9 Oct 2026 | Lelouche | AO again (Rinascita), GUI squashed, one-eye dialogue bars, closer diorama, thinner portal | Open, above |

## Part 5. Before writing code

1. Find the symptom here and name its cause (section 1.4).
2. Toggle `NativeStereoFixSwapEyes` and see whether the problem moves.
3. Try the listed settings live: console, UEVR CVars panel or `user_script.txt`.
4. For an eye mismatch, diff the two views field by field before any pipeline
   experiment ([EYE-DIFF-HANDOFF.md](EYE-DIFF-HANDOFF.md)).
5. Search the Discord archive and Part 4 for anyone who has seen it.
6. Only then write a hook, and record the result back here.
