# Culling {#doc_culling}

*Bounds, frustum rejection, spatial cullers, and the occlusion passes behind one seam*

Status: note - Frustum culling and bounds live in `Lib/Elvavena/Util/Math/ElvBounds.hpp`,
`ElvFrustum.hpp` and `ElvSpatialHash.hpp` (`UnitTests '[elvavena][bounds]'`,
`'[elvavena][frustum]'`, `'[elvavena][spatial]'`). Higher layers build on them:
`Lib/Lotte/Scene/` provides `SceneGraph`, `SceneCullVisitor` / `cullScene` and
`SceneRenderAdapter` (`[scene]`, used by `Sandbox/GltfSceneView`); `Plugins/Bsp` (`BspCuller`,
BSP + PVS), `Plugins/Build` (`BuildCuller`, 2.5D sector-portal), `Plugins/Jkl` (`JklCuller`,
3D sector-portal) and `Plugins/Daggerfall` (`DaggerfallGrid`, streaming 2D cell-grid) provide
format-specific spatial cullers; `Lib/Lotte/GFX/LteGpuCulling.hpp` (`GpuCullPass`) handles
GPU compute frustum/distance culling; and `Lib/Lotte/GFX/LtePortalConsumer.hpp` culls
mirror/teleport portal child views. On the occlusion side, the CPU pyramid, gate seam, software
occluder rasteriser and Kaldi query recording/resolution live in
`Lib/Lotte/GFX/LteOcclusion.hpp` (`[lotte][occlusion]`, `[occlusion][query]`,
`[occlusion][query][occluder]`); the GPU occluder depth pass lives in
`Lib/Lotte/GFX/LteOccluderPass.hpp` (`[occlusion][occluder][pass]`); the GPU two-channel Hi-Z
chain lives in `Lib/Lotte/GFX/LteDepthHierarchy.hpp` (running live in `HdrChain` /
`GltfSceneView` for SSR and transmission); and the GPU Hi-Z box test plus readback consumer
live in `Lib/Lotte/GFX/LteHiZTrace.hpp` (`[occlusion][hiztrace]`). **Remaining integration
gap:** all occlusion building blocks exist and are unit-tested, but no live Sandbox scene view
or `SceneCullVisitor` wires occluder-based occlusion culling (`rasterizeOccluderDepth`,
`OccluderDepthPass`, `HiZOcclusionConsumer` or `QueryOcclusionGate`) into its per-frame draw
loop yet.

## 1. Start from the question

| If you are about to… | Read |
|---|---|
| write a frustum test, or wonder why it lives in Elvavena | §2, §3 |
| debug "half the level pops at the near plane" | §3 (the depth convention) |
| cull something that is not an `Aabb` or a `Sphere` | §3 (the ADL extension point) |
| see how `SceneGraph`, the level plugins, GPU culling and portal views build on Elvavena | §3 (spatial structures built on the culler) |
| compare the software occluder rasteriser, GPU occluder pass, Hi-Z trace and query pool | §4 |
| compose frustum rejection with an occlusion gate or readback verdicts | §5 |
| know what is still unwired or deliberately missing | §6 |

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

### Spatial structures built on the culler

Elvavena (`ElvBounds`, `ElvFrustum`, `ElvSpatialHash`) stays agnostic about world
representation so that higher layers share one math vocabulary instead of duplicating plane
extraction or box tests:

- **Runtime scene graph (`Lotte::Scene`).** `Lib/Lotte/Scene/LteSceneNode.hpp`,
  `LteSceneTraversal.hpp` and `LteSceneRender.hpp` provide `SceneGraph`, `SceneCullVisitor` /
  `cullScene` (frustum culling, distance limit, LOD selection, traversal masks, and queue /
  distance sorting) and `SceneRenderAdapter`. `Sandbox/GltfSceneView` populates `SceneGraph`.
- **Format-specific level cullers (`Plugins/`).** Four level plugins implement their own
  spatial cullers on top of `Elv::Util::Frustum`, `Aabb` and `Plane`:
  - `Plugins/Bsp` (`BspCuller`): IBSP tree traversal with a PVS visibility matrix and
    `(texture, lightmap)` batch sorting;
  - `Plugins/Build` (`BuildCuller`): 2.5D sector-portal recursive frustum clipping emitting
    `picnum`-sorted batches;
  - `Plugins/Jkl` (`JklCuller`): 3D convex sector-portal recursive frustum clipping emitting
    material-sorted batches;
  - `Plugins/Daggerfall` (`DaggerfallGrid`): streaming 2D cell-grid manager with per-cell
    frustum culling.
  Currently, `Sandbox/BspScene`, `BuildScene`, `JklScene` and `DaggerfallScene` implement
  `Sandbox::SceneSurface` directly and drive their plugin cullers straight into
  `ForwardPass`, `ShadowPass` and `HdrChain` rather than populating `SceneGraph`.
- **GPU compute culling (`Lotte::Gfx::GpuCullPass`).** `Lib/Lotte/GFX/LteGpuCulling.hpp` and
  `Lib/Lotte/Shaders/gpu_cull.comp.hlsl` (with the CPU twin `cullInstances`) perform clip-space
  box culling with an optional NDC margin (`CullOptions::ndcMargin`) and distance limit,
  writing `DrawIndexedIndirectCommand` records (used by `LteGrass`).
- **Mirror and teleport portal child views (`Lotte::Gfx::cullPortalScene`).**
  `Lib/Lotte/GFX/LtePortalConsumer.hpp` and `recordPortalChildViews` cull scene boxes against
  recursive portal/mirror child frustums and oblique clip planes (see [`MIRRORS.md`](MIRRORS.md)).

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

### Depth producers, pyramids and query recording

Neither occlusion source invents its image: both test against **an ultra-low-poly rendition of
the level**. A separate occluder set - floors, walls, ceilings and large props, decimated to a
few thousand triangles - is rendered depth-only into a small depth target, and that image is
what the pyramid is built from and what the queries are issued against. The reason is the core
rule of occlusion culling: an occlusion test must be cheaper than the draw it removes. A
complex entity is never rendered to find out whether it is hidden; a decimated proxy of the
*world* is, once, and every candidate is then tested against that single image.

That is also why the method reads as a **primitive conservative depth prepass**
([`RENDERING_ROADMAP.md`](RENDERING_ROADMAP.md) §5.11). The building blocks are all
implemented and unit-tested:

| Piece | Implementation | Current state |
|---|---|---|
| Software occluder rasteriser | `OccluderTriangle`, `rasterizeOccluderDepth`, `buildOccluderDepthImage` (`LteOcclusion.hpp`) | Implemented and tested (`[lotte][occlusion]`, `[occlusion][query][occluder]`). Clips triangles against the near plane, fills pixel centres into `[0, 1]` depth (row 0 at NDC `y = +1`), and builds `HierarchicalDepthBuffer` with no GPU readback. |
| GPU occluder depth pass | `OccluderDepthPass` (`LteOccluderPass.hpp`, `occluder.vert.hlsl` / `occluder.frag.hlsl`) | Implemented and tested (`[occlusion][occluder][pass]`). Draws up to `kMaxVertices` (3072 = 1024 triangles per call) into a caller-owned `RenderTarget` and records `OpReadImage2D` via `recordReadback`, feeding `readbackOccluderDepthImage`. |
| CPU two-channel Hi-Z pyramid | `HierarchicalDepthBuffer`, `HierarchicalOcclusionGate` (`LteOcclusion.hpp`) | Implemented and tested (`[lotte][occlusion]`). Builds both `conservativeDepth` (farthest) and `nearestDepth` (nearest) in one `build()` pass. |
| GPU two-channel Hi-Z chain | `DepthHierarchyPass` (`LteDepthHierarchy.hpp`, `depth_hierarchy.comp.hlsl`) | Implemented, tested (`[reflection][ssr][hiz]`, `[transmission][screenspace][hiz]`), and **live** inside `HdrChain` / `Sandbox/GltfSceneView` (two `R32F` mip-chained images: `nearestImageHandle()` for SSR, `farthestImageHandle()` for transmission). |
| GPU Hi-Z box test and consumer | `traceHiZ`, `HiZTracePass`, `HiZOcclusionConsumer` (`LteHiZTrace.hpp`, `hiz_trace.comp.hlsl`) | Implemented and tested (`[occlusion][hiztrace]`). Uploads level-0 depth and candidate AABBs, writes conservative verdicts, reads them back via `ReadBuffer`, and drops occluded boxes with one-frame latency. Currently scans level-0 depth texels in a `StructuredBuffer` rather than sampling a coarse mip of `DepthHierarchyPass::farthestImageHandle()`. |
| Hardware occlusion queries | `QueryOcclusionGate` (`LteOcclusion.hpp`) | Implemented and tested (`[occlusion][query]`). Implements Kaldi's query sequence (`createPool`, `resetRange`, `begin`, `end`, `readResults`) and resolves the `ReadQueryResults` callback into its result table (`applyQueryResults`, `testQuery(query)` returning `Visible`, `Occluded` or `Unknown`). `test(const Aabb&)` still returns `Unknown` because an `Aabb` carries no query slot id; callers query by slot via `testQuery(query)`. |

`Unknown` is the important third answer. It means "no result yet": an empty pyramid, an
unresolved query, a gate with no matrix bound, or a candidate past the last readback prefix.
The only safe response is to draw, so `Unknown` and `Visible` have the same effect and only
`Occluded` removes work.

None of the live Sandbox scene views or `SceneCullVisitor` wire occluder-based occlusion
culling into their per-frame draw loop yet; only `DepthHierarchyPass` runs live today (feeding
SSR and transmission in `GltfSceneView`).

### The conservative reduction is the whole trick

A mip level of the pyramid stores the **farthest** depth of its four children (the nearest under
reverse-Z) in `conservativeDepth`. Averaging them - the usual mipmap reduction - would store a
depth that no pixel actually had, and a candidate that came out "behind the average" could still
be visible in part of the tile: a hole in the picture. The same `build()` pass also computes
the **nearest** channel (`nearestDepth`) for screen-space ray marches (SSR), which need the
opposite reduction so a ray only skips tiles it passes entirely in front of.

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

Two `cullBoxes` overloads (`Lib/Lotte/GFX/LteOcclusion.hpp`) enforce the same cheap-first order:
frustum first (six comparisons), then the occlusion test:

- `cullBoxes(frustum, gate, boxes, visible)` tests against an `OcclusionGate` and skips the
  gate entirely when `gate` is null or not ready;
- `cullBoxes(frustum, verdicts, boxes, visible)` filters against a per-candidate verdict byte
  array (non-zero means occluded; missing entries are kept), which is what
  `HiZOcclusionConsumer::cull(frustum, boxes, visible)` delegates to after applying a Hi-Z
  readback.

A caller that has its own volume type uses `cullByFrustum` directly and adds the gate or
verdict check itself.

## 6. Deliberately not done — and remaining gaps

- **No live scene-renderer occlusion pass wiring yet (gap).** The software occluder rasteriser
  (`rasterizeOccluderDepth`), GPU occluder pass (`OccluderDepthPass`), GPU Hi-Z trace
  (`HiZOcclusionConsumer`) and query gate (`QueryOcclusionGate`) all exist and pass unit tests,
  but none of the Sandbox scene views (`GltfSceneView`, `BspScene`, `BuildScene`, `JklScene`,
  `DaggerfallScene`) or `SceneCullVisitor` wire occluder-based occlusion culling into their
  per-frame render loop yet. Only `DepthHierarchyPass` runs live (in `GltfSceneView`, feeding
  SSR and transmission).
- **No mip-level sampling in `HiZTracePass`, and no multi-frame ring (gap).** `HiZTracePass` /
  `hiz_trace.comp.hlsl` currently scans level-0 depth texels in a storage buffer rather than
  sampling the coarsest mip of `DepthHierarchyPass::farthestImageHandle()`. Neither
  `HiZOcclusionConsumer` nor `QueryOcclusionGate` manages a multi-frame ring of in-flight pools
  or pyramids yet.
- **Level plugins do not feed `SceneGraph` (current split).** `GltfSceneView` populates
  `Lotte::Scene::SceneGraph`, while `BspScene`, `BuildScene`, `JklScene` and `DaggerfallScene`
  implement `Sandbox::SceneSurface` directly and drive their plugin cullers straight into
  `ForwardPass`, `ShadowPass` and `HdrChain`.
- **No physics implementation.** Lotte exposes the embedder seam `ScenePhysics`
  (`Lib/Lotte/Scene/LteScenePhysics.hpp`) and `ElvBounds` stays the shared math vocabulary, but
  Lotte links no physics engine.
- **No anti-portals, no generic sector-portal graph in `Lotte::Scene`, and no software
  rasteriser of full scene geometry.** Sector-portal culling lives in `Plugins/Build` and
  `Plugins/Jkl`; mirror/teleport child-view culling lives in `LtePortalConsumer`; and
  `rasterizeOccluderDepth` rasterises only low-poly `OccluderTriangle` sets, not full scene
  meshes.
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
- [`CLUSTERED_LIGHTS.md`](CLUSTERED_LIGHTS.md) — the other consumer of a projected box, and the
  reason `ClipDepthRange` lives in Elvavena.
- [`MIRRORS.md`](MIRRORS.md) — recursive planar mirror and portal views and oblique clipping.
- [`RENDERING_ROADMAP.md`](RENDERING_ROADMAP.md) — the rendering roadmap (§5.8 geometry/scale,
  §5.11 occlusion culling).
- `Lib/Elvavena/Util/Math/ElvBounds.hpp`, `Lib/Elvavena/Util/Math/ElvFrustum.hpp`,
  `Lib/Elvavena/Util/Math/ElvSpatialHash.hpp` — bounds vocabulary, plane extraction, generic
  ADL culler and uniform-grid broad phase.
- `Lib/Lotte/GFX/LteOcclusion.hpp` — CPU two-channel pyramid, gates, software occluder
  rasteriser, query recording/resolution and both `cullBoxes` overloads.
- `Lib/Lotte/GFX/LteOccluderPass.hpp`, `Lib/Lotte/GFX/LteDepthHierarchy.hpp`,
  `Lib/Lotte/GFX/LteHiZTrace.hpp` — GPU occluder depth pass, GPU two-channel Hi-Z chain, and
  GPU Hi-Z trace plus readback consumer.
- `Lib/Lotte/GFX/LteGpuCulling.hpp`, `Lib/Lotte/GFX/LtePortalConsumer.hpp` — GPU compute
  culling and mirror/teleport portal child-view culling.
- `Lib/Lotte/Scene/LteSceneNode.hpp`, `Lib/Lotte/Scene/LteSceneTraversal.hpp`,
  `Lib/Lotte/Scene/LteScenePhysics.hpp` — runtime `SceneGraph`, `SceneCullVisitor` and the
  `ScenePhysics` embedder seam.
- `Plugins/Bsp/LteBspCull.hpp`, `Plugins/Build/LteBuildCull.hpp`,
  `Plugins/Jkl/LteJklCull.hpp`, `Plugins/Daggerfall/LteDaggerfallGrid.hpp` — format-specific
  level spatial cullers.
- `Lib/Kaldi/KldCommandBuffer.hpp` — the `QueryPool` proxy and the occlusion-query opcodes.
- `UnitTests/tests/graphics/CullingTests.cpp`, `UnitTests/tests/graphics/OcclusionTests.cpp`,
  `UnitTests/tests/graphics/SceneGraphTests.cpp`, `UnitTests/tests/RendererAdvancedTests.cpp`,
  `UnitTests/tests/EngineServicesTests.cpp` — the executable specification of these paths.
