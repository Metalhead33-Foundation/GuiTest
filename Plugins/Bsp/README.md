\page mod_bsp Bsp

# Bsp

*The IBSP level plugin: a clean-room reader for revisions 46 and 47, and the culler that writes a frame's index list*

**Status: Implemented.**

`Plugins/Bsp` is the fourth plugin ([`docs/PLUGINS.md`](../../docs/PLUGINS.md)). It reads the
IBSP level container in its two revisions this tree has map files for, and it answers the two
questions a renderer asks of a static level: *which surfaces can the camera see this frame* and
*what is the index list for them*.

The tree does not intend BSP as its map format - the format is a baked, static world with no
streaming and no editable source - which is exactly why it is a plugin and not part of Lotte.
A game that wants it links it; the engine does not.

## What it reads

| Fact | Revision 46 | Revision 47 |
|---|---|---|
| header | 144 bytes: `IBSP`, the revision, 17 lump ranges | the same |
| lumps | entities, textures, planes, nodes, leafs, leaf surfaces, leaf brushes, models, brushes, brush sides, vertices, indices, fogs, surfaces, lightmaps, light grid, visibility | the same |
| draw vertex / surface / texture entry | 44 / 104 / 72 bytes | the same |
| lightmap | 128 x 128 tightly packed RGB | the same |
| surface kinds | planar, patch, triangle soup, flare | the same **plus foliage** |
| flag words | 32 bits each | 32 bits each, game-specific - kept opaque |

The layouts are identical between the two revisions; what revision 47 adds is the fifth surface
kind (foliage) and its own flag vocabulary. Anything that declares another revision is refused
with the number in the message.

**Clean room.** The format facts were written from the published description of the container
and from the files themselves, in this tree's own terms. No code from any engine that reads the
format was copied, and none is needed to build or run the plugin - the usual implementations
are copyleft and a copy would drag that licence onto this plugin and on anything linking it.
That is why this page names the format and its revisions and nothing else.

## Build and consumption

| Fact | Value |
|---|---|
| qmake target | `LotteBsp` - `Plugins/Bsp/Bsp.pro`, shared library `libLotteBsp` |
| Export macro | `MH_BSP_API` (`BspLib.hpp`), defined by `MH_BSP_EXPORT` in `Bsp.pro` |
| Links | Lotte (and through it Elvavena, Euphemy); no third-party dependency at all |
| Consumer hook | `include(Plugins/Bsp/Bsp.pri)` - puts `Plugins/` on the include path so `<Bsp/...>` resolves, adds `-lLotteBsp`, pulls `Lotte.pri` |
| `Project.pro` subdir | `Bsp`, `.subdir = Plugins/Bsp`, `depends = Lotte` |

## Implemented

| File | What it holds |
|---|---|
| `BspLib.hpp` | The export macro (`MH_BSP_API`) |
| `LteBspMap.hpp` / `.cpp` | The container: `BspMap::parse` (header and directory validation, every lump, entity text, the lightmaps and the visibility matrix), `BspVersion`, `BspLump`, `BspSurfaceKind`, and the decoded arrays (`BspPlane`, `BspNode`, `BspLeaf`, `BspSurface`, `BspVertex`, `BspModel`, `BspTexture`, `BspVisibility`, `BspEntity`). The reader is `Elv::Io::DataStream` over `Euph::Io::ConstBufferDevice`; the geometry types are `Elv::Util::Plane` and `Elv::Util::Aabb` |
| `LteBspCull.hpp` / `.cpp` | `BspCuller`: builds the drawable surface table once (planar and triangle-soup surfaces with triangles, ranked by `(texture, lightmap)`), finds the leaf a point is in (`leafAt`), and per frame walks the tree against `Elv::Util::Frustum` plus the visibility matrix, writing `BspDrawList` - the index list and the `BspBatch` ranges over it |

**Why one index list and not one draw per node.** A level of this size is a few megabytes of
small triangles sharing a handful of textures. The vertex array is uploaded once and the index
buffer is rewritten each frame from the visible surfaces, grouped by `(texture, lightmap)`: one
draw per batch, no per-node draw calls and no single static mesh that throws the tree away. The
per-frame output is `BspDrawList::indices` (what a dynamic index buffer uploads) and
`BspDrawList::batches` (which range belongs to which batch key).

**The file's index values are surface-relative.** A surface's index list names vertices of its
own range, not of the level's array: the reference loader points at `vertices[firstVert]` and
copies the values unchanged. `BspMap::indices` keeps them as the file holds them, and
`BspCuller` adds `firstVertex` back, so `BspDrawList::indices` indexes the vertex array a
consumer uploads as it stands. A surface whose relative indices leave the vertex array is
skipped rather than clamped.

**The frustum test uses surface-inclusive boxes.** A leaf's box in the file is the spatial
partition's cell, while a surface the leaf lists can be a wall that reaches far past it - and the
reference renderer never frustum-culls a leaf's surfaces by the leaf's own box either. Culling on
that box dropped walls that were still in view, which reads as geometry popping in and out as the
camera moves: on `mp_trenchtoast`, 10% of the leaves rejected by their own box had a listed
surface inside the frustum. `build` therefore grows every leaf's box with the boxes of the
surfaces it lists, and every node's box with its children's, so a frustum verdict can only drop a
leaf whose *surfaces* are all out of view.

**The visibility matrix comes from the eye's leaf, with two guards.** The row belongs to the
cluster the eye is in, and the reference renderer only ever views a level from a player's leaf
inside a room. A free camera breaks both halves of that:

- A leaf with **no cluster** (solid - the camera clipped into a wall) keeps the last cluster the
  eye had, instead of turning the matrix off: off shows everything behind the wall and snaps
  back the frame after.
- `setPvsNearRadius` (default `0`, the matrix as compiled) keeps every leaf whose grown box is
  closer than the radius. The format leaves thin **void cells** inside walls whose cluster's row
  is not the room's; from one of those the matrix hid the floor a few dozen units ahead. Over 36
  sampled poses on `mp_trenchtoast`, a 192-unit radius took the pixels where a nearer surface
  was hidden from 1 148 of 7 089 to 58.

**Shaders flagged sky, nodraw, hint or skip are not drawable.** `SURF_SKY`, `SURF_NODRAW`,
`SURF_HINT` and `SURF_SKIP` mark tool brushes and the sky shell; the reference loader refuses
such a shader and the culler leaves them out of the drawable table (and out of the grown boxes).
`mp_trenchtoast` carries none of them - its tool brushes are dropped by the compiler, and its
sky, light panels and terrain shaders are *shader names* whose images live in `.shader` scripts
this plugin does not read, so those draw with the caller's fallback texture.

## TODOs and known gaps

- [ ] **Patches and flares are counted, not drawn.** `BspSurfaceKind::Patch` is a Bezier control
      grid; tessellating it is a renderer feature, and `Flare` is a billboard. Both are skipped
      (and never enter the drawable table).
- [ ] **Submodels are not drawn.** `BspMap::models` is parsed (the world model and its
      submodels) but the culler walks the world model's tree only: a door or a platform a
      submodel describes needs its own transform and draw.
- [ ] **Lightmaps are carried, not sampled.** `BspMap::lightmap` returns the 128 x 128 RGB image;
      the forward pass has no path that binds one yet.
- [ ] **Collision data is skipped.** Planes and leaf brushes are read for the tree; the brush and
      brush-side lumps are validated but not decoded (the plugin is a renderer's, not a collision
      library's).
- [ ] The tests are in `UnitTests` (`[bsp]`), not in the plugin: a plugin has no test binary of
      its own yet.
