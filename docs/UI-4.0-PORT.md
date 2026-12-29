# 4.0 UI compatibility repair (23 December 2026)

The Kuro 4.0 build has PE timestamp `6b203acb` and image size `b85f000`. On it 1.2.8 found
104/151 self-port sites but accepted only 10/30 HUD ranges (`route=hud matched=10/30`), so the
redirect refused before making any hook: no HUD or menu extraction and no 16:9 layout.

The complete read-only capture is in the workspace at `data/game-4.0/client-6b203acb-kuro.bin`
(193327104 bytes, no holes or read errors), with the 1.2.8 log of the same launch beside it.

## What changed in the game

Compared with 3.8, 55 of the 58 reviewed ranges keep the same instructions. What moved is data:

| Layout | 3.8 | 4.0 |
| --- | --- | --- |
| Renderer views / count | 110 / 118 | 110 / 118 |
| View stride | e9b0 | ed00 |
| Early count array | 21a4 | 21c4 |
| Dispatch count array | 928c | 92bc |
| Depth-bound UI flag | 25f4 | 2614 |
| Render rectangle | 1eb0 | 1ec0 |
| Render pass object before its payload | f0 | 110 |

The self-port allows moved call/jump targets and RIP displacements only. A changed structure offset
is a changed range to it, by design: our hooks read those structures.

Three functions changed their instructions:

- **Texture registration** (`4827570` -> `4ddc4c0`): same arguments and return value. Attaching the
  pooled texture moved into a helper (`4e19af0`), which writes the same graph fields.
- **Pooled texture constructor** (`4840e00` -> `4df9fe0`): one new field at +90, later fields 8 further.
- **Render pass base constructor** (`4810eb0` -> `4dc6430`): two new fields; the pass grew by 20.

The low view fields the menu route reads (2d9, 2dc, 2f8) are used at the same offsets by the 4.0
bodies. The graph texture constructor and the wrapper's reads of the RHI texture are unchanged.

## Scope

`WuWaLgui40.hpp` holds the 30 HUD, 22 menu and 6 viewport ranges with their 4.0 place, size and exact
hash, the layout above, three vtables and six sites inside checked ranges. On `6b203acb` every byte
must match. 3.7 and 3.8 builds take the same path as before. Not covered:

- world labels and stage-0 recording, refused on 3.8 too;
- the render routes (stereo camera, reflections, god rays and others), which are not part of the UI.

## Other 4.0 clients and hotfixes (25 December 2026)

The Steam client, other regions and any hotfix have another PE timestamp and moved code. They now
use the same reviewed 4.0 tables (UI, rendering routes and god rays) through a second fingerprint
table, `WuWaSelfPortTable40.hpp`, the way other 3.8 clients did from 1.2.8. At startup, on a build
that is not one of the three reviewed ones, `build40()` in `WuWaSelfPort.hpp` looks for the 78 reviewed
functions. When at least 90% are unchanged apart from moved call targets and data addresses, the build
counts as 4.0. Each function is still checked on its own: a route whose function changed switches off
by itself and the others stay on.

Tested on a copy of the capture with all code moved by `0x1000`: all 81 places and all 78 functions
are found, and a function with one changed byte is refused while its neighbours stay on. 3.7 and 3.8
do not pass for 4.0, nor 4.0 for 3.8 (`python dev/qa.py unit --cpp --only self_port`). **Not tested on a
real second 4.0 client**, because only this PC's is captured. In a player's log look for
`[WuWaSelfPort] 4.0 check: ... the same version` and `build=4.0-sibling`.

After any change to the 4.0 tables, regenerate the fingerprints (command in `GAME-UPDATE.md`).

## How the addresses were checked

- Bodies were found by their instruction bytes with displacements masked, whole function at a time.
- Lookalikes (the two pass constructors, the pass binding helper) were settled by the calls between
  functions already placed.
- `wuwa_port_offsets.py`, run separately from 3.7, agrees on 50 ranges, two vtables and all six
  sites. It has no answer for 6 ranges.
- It disagrees on 2, the same false matches as on 3.8: the first HUD execution fragment, and the menu
  thunk (`4715660` jumps to another body; `47160f0` jumps to `470c060` and sits in the menu vtable).

`python dev/qa.py unit --cpp --only lgui` checks all of this against the capture. Runtime and headset
acceptance are recorded separately.

## Credit

Indath shared a game 4.0 UI hotfix for 1.2.8 in the Flat2VR WuWa thread on 22 December 2026. It showed
that these hooks still work on 4.0, and which build to look at. It bypasses the range check; this port
reviews the ranges instead and was written from our own capture. No file or code of the hotfix is used.
