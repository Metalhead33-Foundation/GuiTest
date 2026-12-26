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
| `LteBspCull.hpp` / `.cpp` | `BspCuller`: builds the drawable surface table once (planar, triangle-soup and tessellated quadratic Bezier patch surfaces, plus brush submodels `models[1..]`, ranked by `(texture, lightmap)`), finds the leaf a point is in (`leafAt`), and per frame walks the tree against `Elv::Util::Frustum` plus the visibility matrix, writing `BspDrawList` - the index list and the `BspBatch` ranges over it |
| `LteBspShader.hpp` / `.cpp` | `BspShaderTable`: clean-room `.shader` script parser resolving diffuse map paths, `q3map_baseshader` inheritance, and non-drawable `sky`/`nodraw`/`hint`/`skip` directives |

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

**The visibility matrix comes from the eye's leaf, with three guards.** The row belongs to the
cluster the eye is in, and the reference renderer only ever views a level from a player's leaf
inside a room. A free camera breaks both halves of that:

- `setPvsProbeRadius` (default `0`, single-leaf lookup) unions the visibility rows of every
  non-solid leaf whose partition box lies within the probe radius of the eye. Thin **void cells**
  inside walls or along trench rims have a valid (`>= 0`) cluster whose row cannot see the room
  beside them; unioning nearby leaves keeps the adjacent room's visibility row so distant walls
  and terrain do not drop out.
- A leaf with **no cluster** (solid - the camera clipped deep into a wall) keeps the last cluster
  set the eye had, instead of turning the matrix off: off shows everything behind the wall and
  snaps back the frame after.
- `setPvsNearRadius` (default `0`, the matrix as compiled) keeps every leaf whose grown box is
  closer than the radius regardless of the visibility matrix.

**Shaders flagged sky, nodraw, hint or skip are not drawable.** `SURF_SKY`, `SURF_NODRAW`,
`SURF_HINT` and `SURF_SKIP` mark tool brushes and the sky shell; the reference loader refuses
such a shader and the culler leaves them out of the drawable table (and out of the grown boxes).
When a `BspShaderTable` is passed to `BspCuller::build`, `.shader` scripts declaring
`surfaceparm sky`, `skyparms`, `surfaceparm nodraw`, `hint` or `skip` are excluded the same way
even when the `.bsp` entry carries none of those flag bits.

`BspScene` (`Sandbox/BspScene.{hpp,cpp}`) hosts this plugin behind `Sandbox::SceneSurface`: it
uploads the level's vertex buffer plus `BspCuller::extraVertices()` (tessellated Bezier patches
and origin-shifted brush submodels), rewrites one dynamic index buffer per frame from
`BspDrawList`, and syncs active batches into `Lotte::Scene::SceneGraph` with
`SceneCullVisitor` and a live `Lotte::Gfx::HiZOcclusionConsumer`.

## TODOs and known gaps

- [ ] **Flares and foliage are counted, not drawn.** `BspSurfaceKind::Flare` (billboards) and
      `BspSurfaceKind::Foliage` (revision 47 grass instances) are skipped. Quadratic Bezier
      `Patch` grids are tessellated into `BspCuller::extraVertices()`.
- [ ] **Submodel motion is static.** `BspMap::models[1..]` are drawn at their entity `origin`
      (skipping `trigger_*`, `func_clip*` and `func_invisible*` volumes), but animated doors and
      movers do not animate.
- [ ] **Lightmaps are carried, not sampled.** `BspMap::lightmap` returns the 128 x 128 RGB image;
      the forward pass has no path that binds one yet.
- [ ] **Collision data is skipped.** Planes and leaf brushes are read for the tree; the brush and
      brush-side lumps are validated but not decoded (the plugin is a renderer's, not a collision
      library's).
- [ ] The tests are in `UnitTests` (`[bsp]`), not in the plugin: a plugin has no test binary of
      its own yet.
