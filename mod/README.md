# Mod source — 4.0.0 beta

The release target is
[beta-4-0-0](https://github.com/ChronoHaxx/wuwa-vr/releases/tag/beta-4-0-0),
launcher **4.0.0**, backend/package build **game-4-0-0**, for game
**4.0**. Source reconstruction, launcher checks, isolated package installation, updater packaging and website checks passed. Headset results and open checks are below.
The matching `checkpoint.json` and release receipt must identify the final
artifacts before publication.

The owner played the test builds behind 4.0.0 on game 4.0 in the headset (SteamVR, Kuro launcher copy, UHD download): the HUD and menus, turning the camera on the stereo screen and in mono theatre, and windows and signs on walls. An earlier test build of 4.0.0 was checked in the headset on 28 Dec 2026 (SteamVR, Kuro launcher copy): switching between full VR and the screens, freecam, the floor mirror on the Resonators screen and a few minutes of ordinary play. The exact build in this release was then checked on 29 Dec 2026: it starts and plays, the player ID stays hidden in a recording, a replayed quest shows its whole text, and the VR menu shows its pictures. Moved shortcuts were tried in a simulator only. Saving a camera height you set with a shortcut was only checked by automatic tests. The 4.0 story quest and the new area have not been played in VR yet; if something looks wrong there, please report it without spoilers. Not seen working on 4.0 in the headset yet: god rays. The Steam copy of 4.0 and the smaller HD and SD downloads have not been run yet. Version 1.2.6 and earlier were also played on a Meta Quest Pro with Virtual Desktop. Many dialogue close-ups still sit wider than the 2D shot. See [the 4.0.0 release notes](../docs/launch-kit/GAME-4.0.0.md).

Update the app, then explicitly install the new VR package in step 02: the app
update preserves the existing selection. Keep the previous package for rollback.
Graphics follow game preferences instead of inherited low/medium startup overrides.
The candidate retains the existing rendering
changes and includes portal, diorama and 2D-screen shortcuts, HUD recovery, and
optional walking, optical-hand and menu-comfort features. See the
[controller reference](../docs/CONTROLS.md) for controls and their limits.
Optional experimental features still need physical-headset acceptance; public
availability does not establish acceptance for every scene or device.

Cinematic framing now defaults on: the user confirmed matching letterboxing
in an immersive simulator quest replay. Headset comfort and other scenes remain
unverified. Mono theatre is available with LT + RT, then R3. Automatic cinematic
switching stays off and unverified; its delayed Lua module-loading failure is
repaired, but neither story recognition nor prerecorded playback is accepted.
Long dialogue loading, unsupported HUD refresh and selective flat-menu handling
remain open. The source includes transition-copy guards and bounded diagnostics.

`uevr/` and `uesdk/` are changed-file overlays for the pinned upstreams.
Historical evidence: the 3 October reconstruction refresh passed forward
application to the clean upstream index and comparison of its 103 native overlay
files, including lighting code missing from the older patch. That dated receipt
describes the earlier checkpoint; `checkpoint.json` identifies this release.
Follow [BUILD.md](BUILD.md); `lua/` contains the matching scripts.
Localization, component licences and attribution remain included.

Start with [the beginner code map, timeline and next experiments](../docs/UNDERSTANDING-WUWA-VR.md).
Published packages remain available at their release tags. Do not identify this
working tree as the old 28 September experiment. `checkpoint.json` records the
current release identity, build evidence and acceptance limits.

Earlier headset results for the ultimate camera, 2D brightness and far-object
fixes apply to the tested cases. Optional NPC rim suppression starts **off** and
also removes intended nearby character rim lighting. Stationary simulator
comparisons support the workaround; its headset acceptance is pending and the
underlying stereo-lighting fault remains unresolved. Weapon/Echo reflection
submenus and full-animation first-person aiming remain separate open issues.
Native changes retain upstream license terms; the combined mod is not blanket MIT.
