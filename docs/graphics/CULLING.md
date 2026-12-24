# Culling {#doc_culling}

*Bounds, frustum rejection, and the two ways to prove something is already hidden*

Status: revision 2 — 2026-12-02. Frustum culling is implemented in
`Lib/Elvavena/Util/Math/ElvBounds.hpp` and `Lib/Elvavena/Util/Math/ElvFrustum.hpp` and covered by
`UnitTests '[elvavena][frustum]'`. The hierarchical depth buffer and the gate seam are
implemented in `Lib/Lotte/GFX/LteOcclusion.hpp` and covered by `UnitTests '[lotte][occlusion]'`.
The query-based source is a documented stub: Kaldi exposes the whole query vocabulary, but
no renderer records or resolves queries yet. The depth image both sources test against comes
from an ultra-low-poly occluder pass (§4), which is documented and not yet rendered - the plan
is in [`RENDERING_ROADMAP.md`](RENDERING_ROADMAP.md) §5.11. The glTF view has a runtime node
tree for world transforms, per-node bounds and primitive leaves; a BSP/sector structure is
still **not** part of this tree.

## 1. Start from the question

| If you are about to… | Read |
|---|---|
| write a frustum test, or wonder why it lives in Elvavena | §2, §3 |
| debug "half the level pops at the near plane" | §3 (the depth convention) |
| cull something that is not an `Aabb` or a `Sphere` | §3 (the ADL extension point) |
| add occlusion culling, or choose between a prepass and a depth pyramid | §4 |
| wonder why the stub answers `Unknown` and not `Visible` | §4, §5 |
| know what is deliberately missing | §6 |

## 2. Bounds are not a rendering concept

`ElvBounds.hpp` owns `Aabb`, `Sphere`, `Plane` and the three-state `Visibility` answer. It is
in Elvavena because "does this box touch that sphere" is asked by frustum culling, by a
spatial hash, by a future physics island builder and by a netcode interest query alike. A copy
of that math in Lotte would be the third implementation in the tree, and the two that do not
get updated are the ones that break.

The conventions are the whole content of the header, so they are worth repeating:

- an `Aabb` is two corners and **may be empty** (`minimum > maximum`); an empty box
  intersects nothing, contains nothing, and contributes nothing to a union, which makes
  `Aabb{}` a correct accumulator start;
- a `Sphere` is a centre plus a radius; a zero radius is a point, a negative one is empty;
- a `Plane` stores a **unit** normal and a signed offset, so `signedDistance` is a distance in
  world units and a sphere test is one comparison per plane;
- `Visibility` is `Outside`, `Partial` or `Inside`. A boolean would throw away the third
  answer, and "fully inside" is exactly the answer that lets a renderer skip per-primitive
  tests for the subtree behind it.

The box/sphere pair uses the **closest point** of the box, not the box expanded by the radius:
the expanded-box test is cheaper and wrong in the corner region, which is where a large sphere
grazing a wall lives.

## 3. Frustum culling

`ElvFrustum.hpp` extracts six inward planes from a view-projection matrix (Gribb-Hartmann:
add and subtract the matrix rows) and classifies a box against them with the classic
positive-vertex/negative-vertex test. It is exact for spheres and conservative for boxes: a box
is rejected only when one plane has its whole positive vertex outside. For a culler the safe
direction is always "keep it" - a false positive costs a draw, a false negative is a hole in
the picture.

`GltfSceneView` logs `Cull: only N visible primitive(s), camera x y z` once when a frame keeps
two or fewer primitives. That is the first thing to read when a picture shows a couple of
triangles: if N is one or two, the frame is a surviving primitive (often a two-triangle
ornament or material-sample quad) filling the near plane, not a wholesale cull; if N is zero,
the camera is outside every node's bounds.

**State belongs to the render pass, not the scene.** Material state includes `cullMode`; the
host's `restoreInterfaceState()` resets rasterization to `NoCulling` before the GUI presents
the scene image. Otherwise the last scene material can cull one triangle of the two-triangle
root presentation quad, leaving the window clear colour visible in a diagonal wedge.

### The depth convention is the one thing that changes the matrix

| Convention | `ClipDepthRange` | Near plane | Far plane |
|---|---|---|---|
| OpenGL, `z` in `[-1, 1]` | `MinusOneToOne` | `row3 + row2` | `row3 - row2` |
| Direct3D/Vulkan-style `[0, 1]` | `ZeroToOne` | `row2` | `row3 - row2` |

In the `[0, 1]` case clip `z = 0` is the near plane, so the `z` row alone carries it. `row3`
is the `w = 0` plane **through the eye**: using it as the near plane leaves the frustum open
behind the camera and keeps geometry the projection clips away. That mistake was in this tree
until the camera's near-plane test caught it (see `UnitTests/tests/graphics/CameraTests.cpp`), and it
is the same class of bug as the `[-1, 1]` confusion the enum exists to prevent.

Lotte's canonical 3D space is right-handed, y-up, `[0, 1]` depth (`LteClipSpaceConventions`), so
a Lotte camera passes `ZeroToOne` - `Camera::depthRange()` is the default, and it is the only form
to *draw* with. `MinusOneToOne` exists for a consumer that documents the OpenGL convention itself
(`ClusterGrid::depthRange`, `HierarchicalDepthBuffer`), which is why the camera can be switched
without rebuilding anything. Passing the wrong one does not crash: it produces a frustum
whose near plane sits at the wrong distance, which reads as "half the level pops at the near
plane". The enum itself lives in Elvavena so the frustum extraction and the light-cluster
projection cannot disagree about what depth means.

### The culler does not know what it is culling

`cullByFrustum` is a template over the candidate type and finds `classify(frustum, volume)` by
argument-dependent lookup. `Aabb` and `Sphere` overloads ship with the header; a project type
opts in by declaring its own overload next to itself:

```cpp
namespace my_game {
struct Sector { Elv::Util::Aabb box; };
Visibility classify(const Elv::Util::Frustum& frustum, const Sector& sector)
{
    return frustum.classify(sector.box);
}
} // namespace my_game

std::vector<std::uint32_t> visible(sectors.size());
const std::size_t count = Elv::Util::cullByFrustum(frustum, sectors, visible);
```

No adapter class, no virtual call, no interface to implement. The output is a list of **indices
into the caller's storage**, so the culler never allocates and never copies a volume; when the
output span is shorter than the input the surplus is dropped, which is how a caller expresses a
draw budget.

For a large world, `Elv::Util::SpatialHash` (`Lib/Elvavena/Util/Math/ElvSpatialHash.hpp`) is the
uniform-grid broad phase: insert boxes with `insert` or `build`, query the cells overlapping the
camera bounds with `query`, then feed the returned ascending, unique indices to `cullByFrustum`
and an occlusion gate. It stores only integer indices and owns no scene-graph type.

### Relationship to the clustered-light pass

The clustered-light pass (`docs/graphics/CLUSTERED_LIGHTS.md`) projects the same kind
of box and clamps it to a grid, but it asks a different question: "which cells does this light
overlap", not "is this box on screen". It keeps its own `LightBounds` because that struct is
also the shader's storage layout, and it pre-dates `ElvBounds`; both use the same
`ClipDepthRange`, and a future cleanup can collapse the two box types without changing either
algorithm.

## 4. Occlusion culling: two sources, one seam

Frustum culling rejects what is off-screen. Occlusion culling rejects what is on-screen but
already hidden, and the tree has two ways to know:

| Source | How it knows | Cost | Latency |
|---|---|---|---|
| Depth prepass + occlusion queries | the GPU rasterises the candidate's bounds into the depth buffer and counts passing samples | one query per candidate, one proxy draw | the frames in flight (the answer for frame N arrives with frame N+1 or later) |
| Hierarchical depth buffer | a previous frame's depth, reduced into conservative tiles, is tested against the candidate's projected box on the CPU | one projection and a handful of texel reads | one frame (the image's own age) |

`OcclusionGate` is the seam: `isReady()` and `test(bounds)` returning `Visible`, `Occluded` or
`Unknown`. A renderer culls against the gate and never asks which one it holds, so the two can
be swapped per frame - the hierarchy while the depth is still warming up, the query pool once
the frame is stable - without touching the culling loop.

### Where the depth comes from

Neither source invents its image: both test against **an ultra-low-poly rendition of the level**.
A separate occluder set - floors, walls, ceilings and large props, decimated to a few thousand
triangles - is rendered depth-only (by the GPU, or by a small software rasteriser that produces
the same image) into a small depth target, and that image is what the pyramid is built from and
what the queries are issued against.

The reason is what this whole section is about: an occlusion test must be cheaper than the draw it
removes. A complex entity is never rendered to find out whether it is hidden; a decimated proxy of
the *world* is, once, and every candidate is then tested against that single image.

That is also why the method reads as a **primitive conservative depth prepass**: one depth-only
pass over occluders rather than over the scene, a reduction that only errs towards drawing, and a
per-candidate test. The roadmap states the plan and what is still missing
([`RENDERING_ROADMAP.md`](RENDERING_ROADMAP.md) §5.11); the pyramid and the gate are the parts that
exist here.

`Unknown` is the important third answer. It means "no result yet": an empty pyramid, an
unresolved query, a gate with no matrix bound. The only safe response is to draw, so `Unknown`
and `Visible` have the same effect and only `Occluded` removes work.

### The conservative reduction is the whole trick

A mip level of the pyramid stores the **farthest** depth of its four children (the nearest under
reverse-Z). Averaging them - the usual mipmap reduction - would store a depth that no pixel
actually had, and a candidate that came out "behind the average" could still be visible in part
of the tile: a hole in the picture.

With a maximum, a tile's value is a real depth of the far geometry in it, so "the candidate's
nearest depth is farther than *every* tile it covers" is a proof of occlusion. The test walks
the tiles of the coarsest level that still fits inside the candidate's screen rectangle; a
coarser tile that sticks out can only include depths from geometry the candidate does not
cover, which makes the test more permissive - never less - so it is safe to take as much
coarseness as the rectangle allows.

Two cases are deliberately conservative rather than clever:

- **A box crossing the eye plane** has no projected extent (`w` changes sign inside it), so the
  test answers `Visible` instead of clamping a NaN;
- **A box fully off-screen** has no tiles to compare against, so it answers `Visible` too. The
  frustum test is what rejects it, and it runs first.

### The image contract

The pyramid takes a window-space depth image: `[0, 1]`, one float per pixel, **row 0 at NDC
`y = +1`**. A readback whose first row is the bottom of the screen has to be flipped before it
is fed in, or the pyramid is mirrored and the culler starts hiding visible things. That is the
one mistake this class cannot detect for the caller, which is why it is stated in the header and
here.

## 5. Composition

`cullBoxes(frustum, gate, boxes, visible)` is the intended order: frustum first (six
comparisons), then the gate (a projection plus texel reads), and the gate is skipped entirely
when it is not ready. A caller that has its own volume type uses `cullByFrustum` directly and
adds the gate itself; the helper exists because the box case is the common one and getting the
order wrong is an easy, invisible waste.

## 6. Deliberately not done

- **No scene graph, no BSP, no sectors.** This tree stays agnostic about world representation;
  the culler takes a span of volumes and returns indices. A future spatial structure indexes
  that span; it does not replace the culler.
- **No physics integration.** AABB/sphere overlap is here because culling needed it first; a
  physics engine is deferred, and these types are the vocabulary it will use when it arrives.
- **No query recording or resolution.** `QueryOcclusionGate` is the contract for the
  `Kld::QueryPool` path (`ResetQueryPool`, `BeginQuery`, proxy draw, `EndQuery`,
  `ReadQueryResults`) and answers `Unknown` until a renderer wires it.
- **No async resolve, no multi-frame history.** A production renderer keeps the last two or
  three pyramids and the last few query results; the seam supports it (`isReady` is per frame)
  but the storage policy is not written yet.
- **No portal/anti-portal, and no software rasteriser of the *scene*.** A portal system and a
  per-pixel software occlusion test of full geometry are real techniques with a real maintenance
  cost, and neither is needed until there is a renderer to measure. A software rasteriser of the
  *low-poly occluder set* (§4) is a different thing - a depth source of a few thousand triangles
  feeding the pyramid - and is planned with the rest of the occlusion pass.
- **No "one draw call for the whole level".** Merging a level into a single mesh is not a goal
  (owner ruling, 2026-12-24): it would cost frustum and occlusion culling, front-to-back early-Z
  order, per-material state and chunk streaming, and the per-draw CPU cost it used to buy is gone
  with indirect draws and compute culling. What is wanted is the shape this note's culler
  generalises to - a culled, compacted index list over static vertex buffers: `GpuCullPass`
  (`GFX/LteGpuCulling.hpp`) already votes per instance and writes one indirect command, the grass
  field compacts into one index list per LOD, and the general multi-mesh compaction is the
  `RENDERING_ROADMAP.md` §5.8 follow-up.

## References

- [`index.md`](index.md) — the graphics node of the note tree this page belongs to.
- `Lib/Elvavena/Util/Math/ElvBounds.hpp`, `Lib/Elvavena/Util/Math/ElvFrustum.hpp` — the bounds vocabulary, the
  plane extraction and the generic culler.
- `Lib/Lotte/GFX/LteOcclusion.hpp` — the pyramid and the two gates, documented declaration by
  declaration.
- `UnitTests/tests/graphics/CullingTests.cpp`, `UnitTests/tests/graphics/OcclusionTests.cpp` — the executable
  specification of both halves.
- [`CLUSTERED_LIGHTS.md`](CLUSTERED_LIGHTS.md) — the other consumer of a projected box, and the
  reason `ClipDepthRange` lives in Elvavena.
- `Lib/Kaldi/KldCommandBuffer.hpp` — the `QueryPool` proxy and the occlusion-query opcodes the stub
  documents.
