# Credits and provenance

The independent clean-video recorder uses Valve's OpenVR public mirror API,
Microsoft Windows Media Foundation and nlohmann/json. The private package carries
OpenVR and nlohmann/json notices. Camera/controller telemetry comes from the
modified backend and is stored separately from the footage. Recording does not
grant redistribution rights over captured game assets or player identifiers.

This project brings existing community work together with local WuWa fixes and
testing. Credit does not imply endorsement, partnership or permission to
redistribute another project's files.

| Contributor / project | Contribution and scope |
| --- | --- |
| [praydog and UEVR contributors](https://github.com/praydog/UEVR) | The VR injection framework, stereo rendering, tracking, compositor/UI and plugin/Lua foundations. Local backend base: `4ee5c6b6162dee2291fc75f9dfc57667f6d45a2d`. |
| [mirudo2](https://github.com/mirudo2), also known as polar | One person under two handles, active in the Flat2VR WuWa thread since May 2024: the [Custom UEVR Injector](https://github.com/mirudo2/Custom-UEVR-Injector) (May 2024) used in the local launch flow; the original WuWa UI fix and profile for UEVR ([WuWa-UI-Fix-for-UEVR](https://github.com/mirudo2/WuWa-UI-Fix-for-UEVR), Feb–May 2025, local reference base `3ec30b7beb538254be1007ad7d5d8594dde885b4`), gamepad helpers and community distribution; the original `Freecam_by_polar.lua` and the sensible Xbox camera/mouse layout on which this project's controls are based; and the screenshot plugin `win_screenshot.dll` and the build of `gamepad_to_mouse.dll` that ship in this project's profile (the latter disabled). |
| SannpoKun | WuWa VR profile versions 1.0 to 1.2 (Nov 2025 to Jan 2026), built on mirudo2's UI fix: steadier UI attachment, the 2D/VR and native/sequential toggles, first-person mode and the volumetric-fog guidance for native stereo. The project owner started from the 1.2 package in March 2026, and the preserved UI script credits SannpoKun for modifications. mirudo2's original authorship and SannpoKun's adaptations remain distinct. |
| markmon | Wrote the gamepad-to-mouse plugin for mirudo2's WuWa UI fix (Feb 2025), which lets the left stick and A drive the mouse in menus; mirudo2's build of it ships disabled in this project's profile. Long-standing UEVR help in the WuWa thread. |
| [Indath](https://github.com/Indath/UEVR-Wuthering-Waves) | WuWa-specific UEVR work this project builds on: Native Stereo Fix running for WuWa since July 2026; the LGUI draw and pass hook points in the September 8 build, which showed where the HUD could be captured for VR (this project's HUD route began by observing those exact points); the frame-timing suggestion to turn off the one-frame thread lag, adopted in these profiles; the modified July UI script and profile, studied at the start; and the game 4.0 UI hotfix shared on 22 December 2026, which showed that the UI hooks still work on 4.0 and was studied for this project's own 4.0 port. |
| endlessfalls | Fixed the game 3.0 start-up crash in UEVR (Jan 2026): `FEnumProperty::update_offsets` now uses `FName::to_string_no_numbers()`, which made the `SkipUObjectArrayInit` workaround unnecessary ([praydog/UESDK#1](https://github.com/praydog/UESDK/pull/1)). Not a Native-vs-Synced-Stereo fix. No broader authorship claim is made. |
| [Elliott Tate: UEVR-6DOF-Window](https://github.com/elliotttate/UEVR-6DOF-Window) | Optional stereo window implementation adapted from `fb31341e860b15e116a15123820c95f044ff0a0f`, whose UEVR base differs from ours. |
| [OpenXR Simulator contributors](https://github.com/elliotttate/OpenXR-Simulator) | Headset-free development runtime. Local input/capture fixes are kept separately from the UEVR backend. |
| [LGUI](https://github.com/liufei2008/LGUI) | Public source used as reference to understand UI render paths. It is not asserted to be the exact version shipped with WuWa and is not bundled as a game asset. |
| [Kanit](https://github.com/cadsondemak/kanit) (Cadson Demak) and [SUITE](https://github.com/sun-typeface/SUITE) (Sunn) | Website heading and button typefaces, the open-licence fonts Wuthering Waves itself ships. Subset WOFF2 copies under the SIL Open Font License 1.1; see `LICENSES/fonts/`. Not covered by this project's MIT grant. |
| ChronoHaxx | Project direction, integration, game/headset testing and this workspace's controls, HUD, camera, diagnostic and packaging changes. |

## Tools and artwork

Development uses AI-assisted coding with Codex and Claude (reviews, and the
September 25 launcher package and website work), alongside human testing.
Model output and passing checks do not replace live acceptance. The Xbox-style controller illustration was generated using image
generation; button placement was visually checked and shortcut labels are
rendered by code. Xbox is a Microsoft trademark; the diagram is not an official
Microsoft product asset or endorsement.

Showcase game images are actual OpenXR Simulator scene-layer captures from
the local September 24 session. They are labeled as development captures,
not promotional renders or headset performance evidence. Wuthering Waves game
content and trademarks remain with their respective owners, including Kuro
Games. No game files or extracted meshes/textures are included in the site.
The launcher-page image is an actual render of the local launcher in a sample
state, not a game capture.

The private launcher package bundles a copy of [CPython](https://www.python.org/)
under the Python Software Foundation licence, plus a small original launcher
stub. Its `notices` folder lists every component's terms.

## Licenses are component-specific

This project's original website, guides and explicitly listed independent
work use the [MIT license](LICENSE.md). Forks and contributions to those parts
are welcome. Please keep free access and give credit; requests against paid
repacks/paywalls are community preferences, not additional MIT conditions.

The pinned [UEVR backend LICENSE](https://github.com/praydog/UEVR/blob/4ee5c6b6162dee2291fc75f9dfc57667f6d45a2d/LICENSE)
states **All rights reserved**. The `include` directory has a separate MIT
license covering that directory; it does not license the whole backend.
The WuWa UI reference checkout has no top-level license file. The local
OpenXR Simulator checkout has an MIT license, whose notice must accompany
copies covered by it. Other dependencies have their own notices.

No blanket license or redistribution permission is inferred from public GitHub
access, a Discord attachment or this credit list. The website/guide can be
reviewed separately while binary/source redistribution scope is clarified.
Original notices are retained in the private recovery kit. See
[release preparation](docs/RELEASING.md) for the remaining publication work.
