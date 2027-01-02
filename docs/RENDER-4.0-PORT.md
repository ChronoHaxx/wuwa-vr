# 4.0 rendering routes (23 December 2026)

Reviewed on game build PE `6b203acb` (this PC's Kuro client), where every byte must match. A
hotfix or another 4.0 client uses the same tables through the 4.0 fingerprints; see "Other 4.0
clients and hotfixes" in `UI-4.0-PORT.md`. The UI port is separate (`UI-4.0-PORT.md`): a route here that does
not match switches off by itself and leaves the UI alone.

Captures, file offset = RVA, outside the repo: `data/game-3.7-6ace6377`, `data/game-3.8`,
`data/game-4.0`. Method as in `RENDER-3.8-PORT.md`: instruction-shape alignment with
capstone, then every difference that is not a moved target is reviewed.

## God rays (`WuWaGodRay40.hpp`)

3.8 `0x37abe30` is 4.0 `0x4004a90`: one match in the image, the same `0x4f0` bytes and 281
instructions. Four operands differ, none read by our hook:

| Operand | 3.8 | 4.0 |
| --- | --- | --- |
| view field tested at the start | cacc | cafc |
| view field passed on | c7d0 | c800 |
| RHI vtable slot | 618 | 610 |
| size | 100 | 128 |

The pass itself still reads renderer Views `+110`, FOV `+ca4` and the matrix `+520`. The view
constructor (3.8 `0x5274250`, 4.0 `0x5b8ae30`, 1327 instructions in both) writes every field
below `+e00` where 3.8 did, so the view matrix `+3e0` and the stereo pass `+c90` are unchanged too.

On 4.0 the hook goes to the reviewed address and needs all `0x4f0` bytes to match. The 3.7
and 3.8 pattern search is not used there.

Menu: **God ray correction** (`VR_WuWaGodRayFix`, on by default), under Optional experiments
and diagnostics. The hidden `VR_WuWaGodRayView` still picks the camera mode.

Checked offline: `python dev/qa.py unit --cpp --only god_ray40`. Not checked: how the rays look
in a headset, which needs a storm sky.

## Reflections (`WuWaRender40.hpp`, `layout_40` in `WuWaReflectionProjection.hpp`)

The correction gives each eye its own mirror: the eye's projection in the capture, its own
history, and a refresh the game only does for two or more views. It was written for 3.6/3.7 and
**refused on 3.8 too**, so this is its first port since 3.7.

**Two capture builders.** 3.8 and 4.0 added a second mirror mode, "SingleActive": one shared,
cropped mirror per scene, at most one capture a frame. A byte in the level's world settings
(`+344`) picks it, so it depends on the map, not on a setting.

| Map | Builder on 4.0 | Correction |
| --- | --- | --- |
| Ordinary | `0x431c5d0`, the successor of 3.7 `0x3d86450` | applied |
| SingleActive | `0x431e430`, new | left alone |

The dispatcher `0x4321580` shows the choice. Both builders contain the same projection and
factory calls, so matching by code alone can land in the wrong one. In a SingleActive map both
eyes share one capture, so a mirror may still differ between them. Its capture interval setting
(`r.Kuro.PlanarReflection.MinCaptureInterval`) does not apply to ordinary maps, by the game's own
help text. Which maps use the mode is not known yet: the log line counts them.

**Hook places**, all inside byte-checked functions:

| Hook | 3.7 | 4.0 | Registers on 4.0 |
| --- | --- | --- | --- |
| Capture projection written | 3d8781d | 431d978 | renderer `[rbp+28]`, view rbx, component r13, output rbp+3e0 |
| Factory return address | 3d87c23 | 431dc38 | |
| GetViewState call | 3f8a510 | 45b3b53 | component rcx = r12; caller `[rbp+538]`, count `[rsp+40]` |
| Deferred refresh, `jle` | 3d88d4d | 4321ff6 | main rdi, capture r13, proxy r15, plane r14 |
| Mobile refresh, `jle` | 3d8870f | 432187f | as 3.7: r14, rbx, r13, r12 |

**Fields that moved:**

| Field | 3.7 | 4.0 |
| --- | --- | --- |
| Renderer views / count | 108 / 110 | 110 / 118 |
| View: reflection capture / planar | fec / fed | fed / fee |
| View: instanced / multiview | ffe / 1000 | 100e / 1010 |
| Component: mirror proxy / extra FOV | 368 / 330 | 398 / 33c |
| Proxy: Kuro custom flag | 168 | 1f8 |

The capture flags moved by one byte because 4.0 put a new flag at `+fec`. The factory's planar
argument (its sixth) is written to `+fed` in 3.7 and `+fee` in 4.0, which settles it.

Menu: the existing **Reflection projection correction** (`VR_WuWaPlanarEyeParameters`). Log:
`[WuWaReflectionCapture] correction ready (reviewed 4.0 code)`, then at most every 30 seconds
`captures= corrected= eye_histories= refreshed= shared_mirror=`.

**Not seen working yet.** The only mirror a log of ours holds on 4.0 (simulator, 23 Dec 2026, 16:01:06 to 16:01:20, 1269
captures) was left alone every time, and no refresh ran. Those captures were made in mono theatre, where both eyes see one
picture and there is nothing to correct; in full VR the game hardly made any (the known frozen mirror with the 16:9 layout).
So the correction has not had a mirror to correct yet. Since Test 36 the log also says why it leaves one alone: `left_alone:`
names the check and how often (`pass`: not an eye's picture; `other_mirror`: an ordinary planar reflection, not Kuro's
own; `wider_fov`, `projection`, `size`, `views`: not the shape the correction knows), and the menu says "The mirror here is
of another kind". Read that line first when a mirror looks wrong.

Checked offline: `python dev/qa.py unit --cpp --only reflection40` (ranges, refusals, hook places,
every offset above from the game's own instructions, and the decisions in both layouts). Not
checked: that the hooks run in the game, and that both eyes' mirrors agree in a headset.

## Far lighting: one eye rebuilt alone (25 December 2026)

The detector was off on 4.0 until Test 36. The function that rebuilds a volume (3.8: around `0x3bf3f40`) is `0x4483400`; it was found through
`r.CLV.RefreshEveryFrame`, whose value it reads.

| | 3.7 | 3.8 | 4.0 |
| --- | --- | --- | --- |
| view state in the view | 1e88 | 1ec8 | 1ed8 |
| volume in the view state | 27a8 | 27b8 | 27e8 |
| size of the volume | 2c8 | 2c8 | 308 |
| textures in the volume | d0 | d0 | 110 |
| constructor | 3ea62f0 | 3be7cf0 | 4476780 |

All three constructors clear the textures with the same loop, and the 3.8 and 4.0 destructors release them in the same way:
groups of three pointers and one number. The detector used to read the numbers as pointers too. One that does not look like a
pointer made it treat the volume as unreadable, so it may have been silent on 3.8 as well. It now skips them
(`volume_fold`, `WuWaClvRefreshPolicy.hpp`).

Checked offline: `python dev/qa.py unit --cpp --only clv`. Not checked: a game refresh of one eye in the running game. The log
says `[WuWaCLV] one-eye rebuild detector: watching (volume at view state +27e8)`, and `the game rebuilt far lighting in the ...
eye only` when it acts.

## Native mono camera and cutscene framing (`WuWaRender40.hpp`)

Nine ranges, all with the same instructions as 3.8:

- GetProjectionData `0x5014d50` is `0x591e3f0`, `0xc7a` bytes, 728 instructions, 696 identical. The
  stack frame grew by 0x10, but rbp-rsp stays 0x100 and the bytes at the `+0x299` hook are the same,
  so the locals the hook reads (rbp `+0xe8` FOV, `+0xfc` aspect, `+0x100`, `+0x104`) did not move.
  One virtual slot after the hook went from `0x110` to `0x128`; we do not call it.
- The projection builder `0x54c8e70` only moved another object's `[rbx+0xa70..0xa78]` by 0x10.
- `0x5d3f290`, `0x5c9aca0` and `0x5d0b470` only moved.
- CalcSceneView's aspect piece `0x5916a38` keeps its init struct at rbp+0x990 (3.8: 0x980), with the
  same `+0x289` and `+0x28c` fields. `0x5b8b9e9`, `0x5b8be17` and `0x470c19d` only moved.

Without these, mono theatre fell back to a crop of the VR camera ("Mono authored camera refused").
The same hook feeds full VR's cutscene framing, so both came back together. Mono still renders the
scene once per eye and shows one of them.

Checked offline: `python dev/qa.py unit --cpp --only mono_camera40`.

## Still off on 4.0

- The **shared scene frame** counter: refused on 4.0, so the two eyes' images carry two frame numbers in a row
  (`BeginRenderingViewFamily` `0x459b510`: scene `+0x6a0` counts up, `+0x698` reads, store to family `+0x6c`). Not ported yet. (The far-lighting one-eye detector is back since Test 36.)
- **Kuro reflection comparison / hide** (`WuWaKuroReflection.hpp`): its addresses are from before
  3.7 and lie outside every later image, so it has been off since then. Diagnostic only.

## Distant shadows in both eyes together (`WuWaShadowFollow40.hpp`, 31 Dec 2026)

New on 4.0, no 3.7 or 3.8 reference. `0x4666260` (`0xf31` bytes) decides per light, eye and layer whether a stored sun
shadow layer is drawn again, and writes the answer to the layer's `+0x370`; the hook sits right after that, at `0x466696a`.
The store hangs off the scene at `+0x6230`; the key is `eye << 24 | marks | layer`, the eye from view `+0x2ec` (view
constructor `0x5b8b002`, from init `+0x114`, the index of the view state). What it does and why: `REFERENCE.md`,
"Distant shadows appear in one eye first".

Checked offline: `python dev/qa.py unit --cpp --only shadow_follow`; `test_shadow_follow_real.cpp` runs the game's own decision
outside the game. Seen working on the simulator on 31 Dec (`REFERENCE.md`); not yet played in the headset.
